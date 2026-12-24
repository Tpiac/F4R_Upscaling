#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/D3DResources.hpp"

#include "Hooks.hpp"

namespace
{
	using namespace F4R_Upscaling;
	using HBAO_RenderFunc = void(void*);
	HBAO_RenderFunc* g_originalHBAO_Render = nullptr;

	void Hook_HBAO_Render(void* a_this)
	{
		auto& up = Upscaling::GetSingleton();
		const bool entered = up.HBAO.Enter(up);
		g_originalHBAO_Render(a_this);
		if (entered) {
			up.HBAO.Exit(up);
		}
	}

	void CaptureSlot(F4R_Upscaling::Upscaling::HBAOScope::HBAOSlot& a_backup, RE::BSGraphics::RenderTarget& a_live)
	{
		a_backup.texture = reinterpret_cast<ID3D11Texture2D*>(a_live.texture);
		a_backup.copyTexture = reinterpret_cast<ID3D11Texture2D*>(a_live.copyTexture);
		a_backup.rtView = reinterpret_cast<ID3D11RenderTargetView*>(a_live.rtView);
		a_backup.srView = reinterpret_cast<ID3D11ShaderResourceView*>(a_live.srView);
		a_backup.copySRView = reinterpret_cast<ID3D11ShaderResourceView*>(a_live.copySRView);
		a_backup.uaView = reinterpret_cast<ID3D11UnorderedAccessView*>(a_live.uaView);
	}

	void ApplySlot(const F4R_Upscaling::Upscaling::HBAOScope::HBAOSlot& a_backup, RE::BSGraphics::RenderTarget& a_live)
	{
		a_live.texture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(a_backup.texture);
		a_live.copyTexture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(a_backup.copyTexture);
		a_live.rtView = reinterpret_cast<REX::W32::ID3D11RenderTargetView*>(a_backup.rtView);
		a_live.srView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(a_backup.srView);
		a_live.copySRView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(a_backup.copySRView);
		a_live.uaView = reinterpret_cast<REX::W32::ID3D11UnorderedAccessView*>(a_backup.uaView);
	}

	[[nodiscard]] bool ResolveHBAOProxySlots(Upscaling::HBAOScope::HBAOProxySlots& a_out)
	{
		auto* manager = RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (!manager || !rendererData) {
			return false;
		}
		std::array<std::uint32_t, Upscaling::HBAOScope::kHBAOProxyTargetCount> slots{};
		for (std::size_t i = 0; i < slots.size(); i++) {
			slots[i] = manager->GetRenderTargetPlatformID(Upscaling::HBAOScope::kHBAOProxyTargets[i]);
			if (slots[i] >= rendererData->renderTargets.size()) {
				return false;
			}
		}
		if (slots[0] == slots[1]) {
			return false;
		}
		a_out.GBufferNormal = slots[0];
		a_out.SSAOFinal = slots[1];
		return true;
	}

	using SSLR_SetCurrentRenderTargetFunc = void(RE::BSGraphics::RenderTargetManager*, std::int32_t, std::int32_t, RE::BSGraphics::SetRenderTargetMode);
	SSLR_SetCurrentRenderTargetFunc* g_originalSSLR_SetCurrentRenderTarget = nullptr;

	void Hook_SSLR_SetRayStart(RE::BSGraphics::RenderTargetManager* a_this, std::int32_t a_slot, std::int32_t a_logicalID, RE::BSGraphics::SetRenderTargetMode a_mode)
	{
		if (a_slot == 0 && a_logicalID == static_cast<std::int32_t>(RE::BSGraphics::RenderTargetID::kSSRPrepass)) {
			Upscaling::GetSingleton().BeginSSLRPass();
		}
		g_originalSSLR_SetCurrentRenderTarget(a_this, a_slot, a_logicalID, a_mode);
	}

	using SSLR_AcquireRenderTargetFunc = void(RE::BSGraphics::RenderTargetManager*, std::int32_t);
	SSLR_AcquireRenderTargetFunc* g_originalSSLR_AcquireRenderTarget = nullptr;

	void Hook_SSLR_AcquireBlurH(RE::BSGraphics::RenderTargetManager* a_this, std::int32_t a_logicalID)
	{
		g_originalSSLR_AcquireRenderTarget(a_this, a_logicalID);
		if (a_logicalID == static_cast<std::int32_t>(RE::BSGraphics::RenderTargetID::kSSRBlurred0)) {
			auto& up = Upscaling::GetSingleton();
			up.SSLR.Acquire(up);
		}
	}

	using SSLR_ReleaseRenderTargetFunc = void(RE::BSGraphics::RenderTargetManager*, std::int32_t);
	SSLR_ReleaseRenderTargetFunc* g_originalSSLR_ReleaseRenderTarget = nullptr;

	void Hook_SSLR_ReleaseBlurH(RE::BSGraphics::RenderTargetManager* a_this, std::int32_t a_logicalID)
	{
		auto& up = Upscaling::GetSingleton();
		if (a_logicalID == static_cast<std::int32_t>(RE::BSGraphics::RenderTargetID::kSSRBlurred0)) {
			up.SSLR.Release();
			up.EndSSLRPass();
		}
		g_originalSSLR_ReleaseRenderTarget(a_this, a_logicalID);
	}
}

namespace F4R_Upscaling
{
	bool Upscaling::HBAOScope::Enter(Upscaling& a_owner)
	{
		if (!a_owner.upsclEnabled || IsFullExtentScale(a_owner.currentScale)) {
			return false;
		}
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		if (IsFullExtentScale(GetDynamicWidthRatio(rtMgr)) && IsFullExtentScale(GetDynamicHeightRatio(rtMgr))) {
			return false;
		}
		if (active) {
			return false;
		}
		if (a_owner.extent.IsOverridden()) {
			return false;
		}
		Refresh(a_owner);
		if (!cacheValid) {
			return false;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (!rendererData || !ctx) {
			return false;
		}
		for (std::uint32_t idx : cachedSlots.Targets()) {
			if (idx >= rendererData->renderTargets.size()) {
				continue;
			}
			auto* liveTex = reinterpret_cast<ID3D11Texture2D*>(rendererData->renderTargets[idx].texture);
			if (!liveTex) {
				continue;
			}
			D3D11_TEXTURE2D_DESC liveDesc{};
			liveTex->GetDesc(&liveDesc);
			const auto& fullTextureDesc = fullDesc[idx];
			if (liveDesc.Width != fullTextureDesc.Width || liveDesc.Height != fullTextureDesc.Height || liveDesc.Format != fullTextureDesc.Format || liveDesc.SampleDesc.Count != fullTextureDesc.SampleDesc.Count || liveDesc.SampleDesc.Quality != fullTextureDesc.SampleDesc.Quality) {
				Release(a_owner);
				Refresh(a_owner);
				if (!cacheValid) {
					return false;
				}
				break;
			}
		}
		boundSlots = cachedSlots;
		for (std::uint32_t idx : boundSlots.Targets()) {
			if (idx >= rendererData->renderTargets.size()) {
				continue;
			}
			if (!targets[idx] || !targets[idx]->resource) {
				continue;
			}
			auto& live = rendererData->renderTargets[idx];
			CaptureSlot(backedUp[idx], live);
			live.texture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(targets[idx]->resource);
			live.copyTexture = nullptr;
			live.rtView = reinterpret_cast<REX::W32::ID3D11RenderTargetView*>(targets[idx]->rtv);
			live.srView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(targets[idx]->srv);
			live.copySRView = nullptr;
			live.uaView = reinterpret_cast<REX::W32::ID3D11UnorderedAccessView*>(targets[idx]->uav);
			mapped[idx] = true;
			if (idx == boundSlots.GBufferNormal && backedUp[idx].texture) {
				D3D11_TEXTURE2D_DESC lowDesc{};
				targets[idx]->resource->GetDesc(&lowDesc);
				detail::CopyExtentRegion(ctx, targets[idx]->resource, backedUp[idx].texture, lowDesc.Width, lowDesc.Height);
			}
		}
		a_owner.extent.SwapBoundPSResources(ctx, [&](ID3D11ShaderResourceView* a_bound) -> ID3D11ShaderResourceView* {
			for (std::uint32_t idx : boundSlots.Targets()) {
				if (idx >= rendererData->renderTargets.size()) {
					continue;
				}
				auto* lowSRV = targets[idx] ? targets[idx]->srv : nullptr;
				auto* fullSRV = mapped[idx] ? backedUp[idx].srView : nullptr;
				if (fullSRV && lowSRV && a_bound == fullSRV) {
					return lowSRV;
				}
			}
			return nullptr;
		});
		savedResolution = UnscaledPassState::Capture(&rtMgr, nullptr);
		a_owner.extent.ApplyScaledTargetMetadata(savedResolution, true);
		DropDynamicResolutionToFullExtent(rtMgr);
		SetDynamicViewportDefault(rtMgr, false);
		a_owner.depthStaging.Stage(a_owner.extent.WidthRatio(), a_owner.extent.HeightRatio());
		active = true;
		return true;
	}

	void Upscaling::HBAOScope::Restore(Upscaling& a_owner)
	{
		if (!active) {
			return;
		}
		active = false;
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (ctx && rendererData) {
			a_owner.extent.SwapBoundPSResources(ctx, [&](ID3D11ShaderResourceView* a_bound) -> ID3D11ShaderResourceView* {
				for (std::uint32_t idx = 0; idx < kTargetSpan; idx++) {
					if (!mapped[idx]) {
						continue;
					}
					if (idx >= rendererData->renderTargets.size()) {
						continue;
					}
					auto* lowSRV = targets[idx] ? targets[idx]->srv : nullptr;
					auto* fullSRV = backedUp[idx].srView;
					if (lowSRV && fullSRV && a_bound == lowSRV) {
						return fullSRV;
					}
				}
				return nullptr;
			});
		}
		if (rendererData) {
			for (std::uint32_t idx = 0; idx < kTargetSpan; idx++) {
				if (!mapped[idx]) {
					continue;
				}
				if (idx < rendererData->renderTargets.size()) {
					auto& live = rendererData->renderTargets[idx];
					ApplySlot(backedUp[idx], live);
				}
				mapped[idx] = false;
				backedUp[idx] = HBAOSlot{};
			}
		}
		a_owner.extent.RestoreFullRenderTargetMetadata();
		a_owner.depthStaging.Unstage();
		rtMgr.SetDynamicResolutionState(savedResolution.widthScale, savedResolution.heightScale, savedResolution.active);
		SetDynamicViewportDefault(rtMgr, savedResolution.viewportDefault);
		boundSlots = HBAOProxySlots{};
	}

	void Upscaling::HBAOScope::Exit(Upscaling& a_owner)
	{
		if (!active) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (rendererData && ctx) {
			std::uint32_t idx = boundSlots.SSAOFinal;
			if (idx < kTargetSpan && mapped[idx] && targets[idx] && targets[idx]->resource && backedUp[idx].texture) {
				D3D11_TEXTURE2D_DESC lowDesc{};
				targets[idx]->resource->GetDesc(&lowDesc);
				detail::CopyExtentRegion(ctx, backedUp[idx].texture, targets[idx]->resource, lowDesc.Width, lowDesc.Height);
			}
		}
		Restore(a_owner);
	}

	void Upscaling::HBAOScope::Refresh(Upscaling& a_owner)
	{
		if (!a_owner.upsclEnabled || IsFullExtentScale(a_owner.currentScale)) {
			Release(a_owner);
			return;
		}
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		float widthRatio = GetDynamicWidthRatio(rtMgr);
		float heightRatio = GetDynamicHeightRatio(rtMgr);
		if (!rendererData || IsFullExtentScale(widthRatio) || IsFullExtentScale(heightRatio) || widthRatio <= kMinValidScale || heightRatio <= kMinValidScale) {
			Release(a_owner);
			return;
		}
		HBAOProxySlots slots{};
		if (!ResolveHBAOProxySlots(slots)) {
			if (ShouldLogOnce("HBAO-slots-unresolved")) {
				F4R_Upscaling::g_logger->LogWarning("HBAO render targets unresolved: scaled HBAO proxy disabled");
			}
			Release(a_owner);
			return;
		}
		if (cacheValid && widthRatio == cachedWidthRatio && heightRatio == cachedHeightRatio && slots.GBufferNormal == cachedSlots.GBufferNormal && slots.SSAOFinal == cachedSlots.SSAOFinal) {
			return;
		}
		Release(a_owner);
		auto* device = GetRenderer();
		if (!device) {
			return;
		}
		for (std::uint32_t idx : slots.Targets()) {
			if (idx >= rendererData->renderTargets.size()) {
				continue;
			}
			auto* liveTex = reinterpret_cast<ID3D11Texture2D*>(rendererData->renderTargets[idx].texture);
			if (!liveTex) {
				continue;
			}
			D3D11_TEXTURE2D_DESC liveDesc{};
			liveTex->GetDesc(&liveDesc);
			std::uint32_t lowWidth = ScaledExtent(liveDesc.Width, widthRatio);
			std::uint32_t lowHeight = ScaledExtent(liveDesc.Height, heightRatio);
			if (lowWidth < 1) {
				lowWidth = 1;
			}
			if (lowHeight < 1) {
				lowHeight = 1;
			}
			if (lowWidth >= liveDesc.Width && lowHeight >= liveDesc.Height) {
				continue;
			}
			auto slot = std::make_unique<Texture2D>();
			D3D11_TEXTURE2D_DESC lowDesc = liveDesc;
			lowDesc.Width = lowWidth;
			lowDesc.Height = lowHeight;
			auto& live = rendererData->renderTargets[idx];
			const std::string tag = std::format("HBAO target {}", idx);
			if (!detail::CreateScaledProxyTexture(device, lowDesc,
					reinterpret_cast<ID3D11RenderTargetView*>(live.rtView),
					reinterpret_cast<ID3D11ShaderResourceView*>(live.srView),
					reinterpret_cast<ID3D11UnorderedAccessView*>(live.uaView),
					slot->resource,
					slot->rtv,
					slot->srv,
					slot->uav,
					tag.c_str(),
					true)) {
				Release(a_owner);
				return;
			}
			fullDesc[idx] = liveDesc;
			targets[idx] = std::move(slot);
		}
		cachedWidthRatio = widthRatio;
		cachedHeightRatio = heightRatio;
		cachedSlots = slots;
		cacheValid = true;
	}

	void Upscaling::HBAOScope::Release(Upscaling& a_owner)
	{
		Restore(a_owner);
		for (std::uint32_t i = 0; i < kTargetSpan; i++) {
			targets[i].reset();
			backedUp[i] = HBAOSlot{};
			mapped[i] = false;
			fullDesc[i] = D3D11_TEXTURE2D_DESC{};
		}
		cacheValid = false;
		cachedWidthRatio = 0.0f;
		cachedHeightRatio = 0.0f;
	}

	void InstallHBAORenderHook()
	{
		auto addr = ResolveAddr(REL::Id<>{ 984743 }, 0x1BA, REL::Id<>{ 0x235FF1 }, 0x397);
		auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_HBAO_Render), "NVHBAO", true);
		g_originalHBAO_Render = reinterpret_cast<HBAO_RenderFunc*>(result);
	}

	void Upscaling::SSLRPool::Acquire(Upscaling& a_owner)
	{
		if (!passOpen || pooledActive) {
			return;
		}

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* device = GetRenderer();
		if (!rendererData || !device) {
			return;
		}

		const std::uint32_t slot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kSSRBlurred0);
		if (slot >= rendererData->renderTargets.size()) {
			return;
		}
		auto& live = rendererData->renderTargets[slot];
		if (!live.texture) {
			return;
		}

		D3D11_TEXTURE2D_DESC texDesc{};
		reinterpret_cast<ID3D11Texture2D*>(live.texture)->GetDesc(&texDesc);
		texDesc.Width = ScaledExtent(texDesc.Width, a_owner.extent.WidthRatio());
		texDesc.Height = ScaledExtent(texDesc.Height, a_owner.extent.HeightRatio());
		if (texDesc.Width < 1 || texDesc.Height < 1) {
			return;
		}

		if (!pooledTexture || !pooledTexture->resource || pooledWidth != texDesc.Width || pooledHeight != texDesc.Height || pooledFormat != texDesc.Format) {
			ReleaseTexture();
			auto texture = std::make_unique<Texture2D>();
			if (!detail::CreateScaledProxyTexture(device, texDesc,
					reinterpret_cast<ID3D11RenderTargetView*>(live.rtView),
					reinterpret_cast<ID3D11ShaderResourceView*>(live.srView),
					reinterpret_cast<ID3D11UnorderedAccessView*>(live.uaView),
					texture->resource,
					texture->rtv,
					texture->srv,
					texture->uav,
					nullptr,
					false)) {
				return;
			}
			pooledTexture = std::move(texture);
			pooledWidth = texDesc.Width;
			pooledHeight = texDesc.Height;
			pooledFormat = texDesc.Format;
		}

		pooledSaved = live;
		live = {};
		live.texture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(pooledTexture->resource);
		live.rtView = reinterpret_cast<REX::W32::ID3D11RenderTargetView*>(pooledTexture->rtv);
		live.srView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(pooledTexture->srv);
		live.uaView = reinterpret_cast<REX::W32::ID3D11UnorderedAccessView*>(pooledTexture->uav);
		live.copyTexture = pooledSaved.copyTexture;
		live.copySRView = pooledSaved.copySRView;
		pooledSlot = slot;
		pooledActive = true;
	}

	void Upscaling::SSLRPool::Release()
	{
		if (!pooledActive) {
			return;
		}
		pooledActive = false;

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		const std::uint32_t SSLRBlurHSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kSSRBlurred0);

		const bool slotReused = rendererData && SSLRBlurHSlot != pooledSlot;
		if (slotReused) {
			F4R_Upscaling::g_logger->LogWarning("SSLR pooled slot moved while it was held: slot={}, now={}",
				pooledSlot, SSLRBlurHSlot);
		}

		if (rendererData && pooledSlot < rendererData->renderTargets.size() && rendererData->renderTargets[pooledSlot].texture == reinterpret_cast<REX::W32::ID3D11Texture2D*>(pooledTexture->resource)) {
			rendererData->renderTargets[pooledSlot] = pooledSaved;
		}
		pooledSaved = {};
	}

	void Upscaling::SSLRPool::ReleaseTexture()
	{
		pooledTexture.reset();
		pooledWidth = 0;
		pooledHeight = 0;
		pooledFormat = DXGI_FORMAT_UNKNOWN;
	}

	void Upscaling::BeginSSLRPass()
	{
		if (SSLR.passOpen) {
			return;
		}
		if (!extent.Open(*this, ExtentOverride::ExtentPhase::SSLR, ExtentOverride::kProxySSLRCopyIn, false)) {
			return;
		}
		SSLR.passOpen = true;
		triangle.PushUnitScreenTriangle();
	}

	void Upscaling::EndSSLRPass()
	{
		if (!SSLR.passOpen) {
			return;
		}
		SSLR.passOpen = false;
		triangle.PopUnitScreenTriangle();
		extent.Close(*this, ExtentOverride::kProxySSLRCopyOut);
	}

	void InstallSSLRSetRayStartHook()
	{
		auto addr = ResolveAddr(REL::Id<>{ 728427 }, 0x3D9, REL::Id<>{ 0x235FF2 }, -0x1F60 + 0x3EE);
		auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_SSLR_SetRayStart), "SSLR_SetCurrentRenderTarget", true);
		g_originalSSLR_SetCurrentRenderTarget = reinterpret_cast<SSLR_SetCurrentRenderTargetFunc*>(result);
	}

	void InstallSSRLAcquireBlurHHook()
	{
		auto addr = ResolveAddr(REL::Id<>{ 728427 }, 0x5FB, REL::Id<>{ 0x235FF2 }, -0x1F60 + 0x60E);
		auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_SSLR_AcquireBlurH), "SSLR_AcquireRenderTarget", true);
		g_originalSSLR_AcquireRenderTarget = reinterpret_cast<SSLR_AcquireRenderTargetFunc*>(result);
	}

	void InstallSSRLReleaseBlurHHook()
	{
		auto addr = ResolveAddr(REL::Id<>{ 728427 }, 0x6BA, REL::Id<>{ 0x235FF2 }, -0x1F60 + 0x6C3);
		auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_SSLR_ReleaseBlurH), "SSLR_ReleaseRenderTarget", true);
		g_originalSSLR_ReleaseRenderTarget = reinterpret_cast<SSLR_ReleaseRenderTargetFunc*>(result);
	}
}

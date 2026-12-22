#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/Device.hpp"

#include "Hooks.hpp"

namespace
{
	using namespace F4R_Upscaling;
	using HBAO_RenderFunc = void(void*);
	HBAO_RenderFunc* g_originalHBAO_Render = nullptr;

	void Hook_HBAO_Render(void* a_this)
	{
		auto& up = Upscaling::GetSingleton();
		const bool entered = up.EnterHBAO();
		g_originalHBAO_Render(a_this);
		if (entered) {
			up.ExitHBAO();
		}
	}

	void CaptureSlot(F4R_Upscaling::Upscaling::HBAOSlot& a_backup, RE::BSGraphics::RenderTarget& a_live)
	{
		a_backup.texture = reinterpret_cast<ID3D11Texture2D*>(a_live.texture);
		a_backup.copyTexture = reinterpret_cast<ID3D11Texture2D*>(a_live.copyTexture);
		a_backup.rtView = reinterpret_cast<ID3D11RenderTargetView*>(a_live.rtView);
		a_backup.srView = reinterpret_cast<ID3D11ShaderResourceView*>(a_live.srView);
		a_backup.copySRView = reinterpret_cast<ID3D11ShaderResourceView*>(a_live.copySRView);
		a_backup.uaView = reinterpret_cast<ID3D11UnorderedAccessView*>(a_live.uaView);
	}

	void ApplySlot(const F4R_Upscaling::Upscaling::HBAOSlot& a_backup, RE::BSGraphics::RenderTarget& a_live)
	{
		a_live.texture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(a_backup.texture);
		a_live.copyTexture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(a_backup.copyTexture);
		a_live.rtView = reinterpret_cast<REX::W32::ID3D11RenderTargetView*>(a_backup.rtView);
		a_live.srView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(a_backup.srView);
		a_live.copySRView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(a_backup.copySRView);
		a_live.uaView = reinterpret_cast<REX::W32::ID3D11UnorderedAccessView*>(a_backup.uaView);
	}

	[[nodiscard]] bool ResolveHBAOProxySlots(Upscaling::HBAOProxySlots& a_out)
	{
		auto* manager = RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (!manager || !rendererData) {
			return false;
		}
		std::array<std::uint32_t, Upscaling::kHBAOProxyTargetCount> slots{};
		for (std::size_t i = 0; i < slots.size(); i++) {
			slots[i] = manager->GetRenderTargetPlatformID(Upscaling::kHBAOProxyTargets[i]);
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
			Upscaling::GetSingleton().AcquirePooledSSLRProxy();
		}
	}

	using SSLR_ReleaseRenderTargetFunc = void(RE::BSGraphics::RenderTargetManager*, std::int32_t);
	SSLR_ReleaseRenderTargetFunc* g_originalSSLR_ReleaseRenderTarget = nullptr;

	void Hook_SSLR_ReleaseBlurH(RE::BSGraphics::RenderTargetManager* a_this, std::int32_t a_logicalID)
	{
		auto& up = Upscaling::GetSingleton();
		if (a_logicalID == static_cast<std::int32_t>(RE::BSGraphics::RenderTargetID::kSSRBlurred0)) {
			up.ReleasePooledSSLRProxy();
			up.EndSSLRPass();
		}
		g_originalSSLR_ReleaseRenderTarget(a_this, a_logicalID);
	}
}

namespace F4R_Upscaling
{
	bool Upscaling::EnterHBAO()
	{
		if (!upsclEnabled || IsFullExtentScale(currentScale)) {
			return false;
		}
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		if (IsFullExtentScale(GetDynamicWidthRatio(rtMgr)) && IsFullExtentScale(GetDynamicHeightRatio(rtMgr))) {
			return false;
		}
		if (HBAOActive) {
			return false;
		}
		if (scaledTargetsOverridden) {
			return false;
		}
		RefreshHBAOCache();
		if (!HBAOCacheValid) {
			return false;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (!rendererData || !ctx) {
			return false;
		}
		for (std::uint32_t idx : HBAOCachedSlots.Targets()) {
			if (idx >= rendererData->renderTargets.size()) {
				continue;
			}
			auto* liveTex = reinterpret_cast<ID3D11Texture2D*>(rendererData->renderTargets[idx].texture);
			if (!liveTex) {
				continue;
			}
			D3D11_TEXTURE2D_DESC liveDesc{};
			liveTex->GetDesc(&liveDesc);
			const auto& fullDesc = HBAOFullDesc[idx];
			if (liveDesc.Width != fullDesc.Width || liveDesc.Height != fullDesc.Height || liveDesc.Format != fullDesc.Format || liveDesc.SampleDesc.Count != fullDesc.SampleDesc.Count || liveDesc.SampleDesc.Quality != fullDesc.SampleDesc.Quality) {
				ReleaseHBAOCache();
				RefreshHBAOCache();
				if (!HBAOCacheValid) {
					return false;
				}
				break;
			}
		}
		HBAOBoundSlots = HBAOCachedSlots;
		for (std::uint32_t idx : HBAOBoundSlots.Targets()) {
			if (idx >= rendererData->renderTargets.size()) {
				continue;
			}
			if (!HBAOTargets[idx] || !HBAOTargets[idx]->resource) {
				continue;
			}
			auto& live = rendererData->renderTargets[idx];
			CaptureSlot(HBAOBackedUp[idx], live);
			live.texture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(HBAOTargets[idx]->resource);
			live.copyTexture = nullptr;
			live.rtView = reinterpret_cast<REX::W32::ID3D11RenderTargetView*>(HBAOTargets[idx]->rtv);
			live.srView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(HBAOTargets[idx]->srv);
			live.copySRView = nullptr;
			live.uaView = reinterpret_cast<REX::W32::ID3D11UnorderedAccessView*>(HBAOTargets[idx]->uav);
			HBAOMapped[idx] = true;
			if (idx == HBAOBoundSlots.GBufferNormal && HBAOBackedUp[idx].texture) {
				D3D11_TEXTURE2D_DESC lowDesc{};
				HBAOTargets[idx]->resource->GetDesc(&lowDesc);
				detail::CopyExtentRegion(ctx, HBAOTargets[idx]->resource, HBAOBackedUp[idx].texture, lowDesc.Width, lowDesc.Height);
			}
		}
		SwapBoundPSResources(ctx, [&](ID3D11ShaderResourceView* a_bound) -> ID3D11ShaderResourceView* {
			for (std::uint32_t idx : HBAOBoundSlots.Targets()) {
				if (idx >= rendererData->renderTargets.size()) {
					continue;
				}
				auto* lowSRV = HBAOTargets[idx] ? HBAOTargets[idx]->srv : nullptr;
				auto* fullSRV = HBAOMapped[idx] ? HBAOBackedUp[idx].srView : nullptr;
				if (fullSRV && lowSRV && a_bound == fullSRV) {
					return lowSRV;
				}
			}
			return nullptr;
		});
		HBAOSavedResolution = UnscaledPassState::Capture(&rtMgr, nullptr);
		ApplyScaledTargetMetadata(HBAOSavedResolution, true);
		DropDynamicResolutionToFullExtent(rtMgr);
		SetDynamicViewportDefault(rtMgr, false);
		StageExtentDepth();
		HBAOActive = true;
		return true;
	}

	void Upscaling::RestoreHBAOState()
	{
		if (!HBAOActive) {
			return;
		}
		HBAOActive = false;
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (ctx && rendererData) {
			SwapBoundPSResources(ctx, [&](ID3D11ShaderResourceView* a_bound) -> ID3D11ShaderResourceView* {
				for (std::uint32_t idx = 0; idx < kScaledTargetSpan; idx++) {
					if (!HBAOMapped[idx]) {
						continue;
					}
					if (idx >= rendererData->renderTargets.size()) {
						continue;
					}
					auto* lowSRV = HBAOTargets[idx] ? HBAOTargets[idx]->srv : nullptr;
					auto* fullSRV = HBAOBackedUp[idx].srView;
					if (lowSRV && fullSRV && a_bound == lowSRV) {
						return fullSRV;
					}
				}
				return nullptr;
			});
		}
		if (rendererData) {
			for (std::uint32_t idx = 0; idx < kScaledTargetSpan; idx++) {
				if (!HBAOMapped[idx]) {
					continue;
				}
				if (idx < rendererData->renderTargets.size()) {
					auto& live = rendererData->renderTargets[idx];
					ApplySlot(HBAOBackedUp[idx], live);
				}
				HBAOMapped[idx] = false;
				HBAOBackedUp[idx] = HBAOSlot{};
			}
		}
		RestoreFullRenderTargetMetadata();
		UnstageExtentDepth();
		rtMgr.SetDynamicResolutionState(HBAOSavedResolution.widthScale, HBAOSavedResolution.heightScale, HBAOSavedResolution.active);
		SetDynamicViewportDefault(rtMgr, HBAOSavedResolution.viewportDefault);
		HBAOBoundSlots = HBAOProxySlots{};
	}

	void Upscaling::ExitHBAO()
	{
		if (!HBAOActive) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (rendererData && ctx) {
			std::uint32_t idx = HBAOBoundSlots.SSAOFinal;
			if (idx < kScaledTargetSpan && HBAOMapped[idx] && HBAOTargets[idx] && HBAOTargets[idx]->resource && HBAOBackedUp[idx].texture) {
				D3D11_TEXTURE2D_DESC lowDesc{};
				HBAOTargets[idx]->resource->GetDesc(&lowDesc);
				detail::CopyExtentRegion(ctx, HBAOBackedUp[idx].texture, HBAOTargets[idx]->resource, lowDesc.Width, lowDesc.Height);
			}
		}
		RestoreHBAOState();
	}

	void Upscaling::RefreshHBAOCache()
	{
		if (!upsclEnabled || IsFullExtentScale(currentScale)) {
			ReleaseHBAOCache();
			return;
		}
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		float widthRatio = GetDynamicWidthRatio(rtMgr);
		float heightRatio = GetDynamicHeightRatio(rtMgr);
		if (!rendererData || IsFullExtentScale(widthRatio) || IsFullExtentScale(heightRatio) || widthRatio <= kMinValidScale || heightRatio <= kMinValidScale) {
			ReleaseHBAOCache();
			return;
		}
		HBAOProxySlots slots{};
		if (!ResolveHBAOProxySlots(slots)) {
			if (ShouldLogOnce("HBAO-slots-unresolved")) {
				F4R_Upscaling::g_logger->LogWarning("HBAO render targets unresolved: scaled HBAO proxy disabled");
			}
			ReleaseHBAOCache();
			return;
		}
		if (HBAOCacheValid && widthRatio == HBAOCachedWidthRatio && heightRatio == HBAOCachedHeightRatio && slots.GBufferNormal == HBAOCachedSlots.GBufferNormal && slots.SSAOFinal == HBAOCachedSlots.SSAOFinal) {
			return;
		}
		ReleaseHBAOCache();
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
				ReleaseHBAOCache();
				return;
			}
			HBAOFullDesc[idx] = liveDesc;
			HBAOTargets[idx] = std::move(slot);
		}
		HBAOCachedWidthRatio = widthRatio;
		HBAOCachedHeightRatio = heightRatio;
		HBAOCachedSlots = slots;
		HBAOCacheValid = true;
	}

	void Upscaling::ReleaseHBAOCache()
	{
		RestoreHBAOState();
		for (std::uint32_t i = 0; i < kScaledTargetSpan; i++) {
			HBAOTargets[i].reset();
			HBAOBackedUp[i] = HBAOSlot{};
			HBAOMapped[i] = false;
			HBAOFullDesc[i] = D3D11_TEXTURE2D_DESC{};
		}
		HBAOCacheValid = false;
		HBAOCachedWidthRatio = 0.0f;
		HBAOCachedHeightRatio = 0.0f;
	}

	void InstallHBAORenderHook()
	{
		auto addr = ResolveAddr(REL::Id<>{ 984743 }, 0x1BA, REL::Id<>{ 0x235FF1 }, 0x397);
		auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_HBAO_Render), "NVHBAO", true);
		g_originalHBAO_Render = reinterpret_cast<HBAO_RenderFunc*>(result);
	}

	void Upscaling::AcquirePooledSSLRProxy()
	{
		if (!SSLRPassOpen || pooledProxyActive) {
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
		texDesc.Width = ScaledExtent(texDesc.Width, scaledTargetWidthRatio);
		texDesc.Height = ScaledExtent(texDesc.Height, scaledTargetHeightRatio);
		if (texDesc.Width < 1 || texDesc.Height < 1) {
			return;
		}

		if (!pooledProxyTexture || !pooledProxyTexture->resource || pooledProxyWidth != texDesc.Width || pooledProxyHeight != texDesc.Height || pooledProxyFormat != texDesc.Format) {
			ReleasePooledSSLRTexture();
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
			pooledProxyTexture = std::move(texture);
			pooledProxyWidth = texDesc.Width;
			pooledProxyHeight = texDesc.Height;
			pooledProxyFormat = texDesc.Format;
		}

		pooledProxySaved = live;
		live = {};
		live.texture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(pooledProxyTexture->resource);
		live.rtView = reinterpret_cast<REX::W32::ID3D11RenderTargetView*>(pooledProxyTexture->rtv);
		live.srView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(pooledProxyTexture->srv);
		live.uaView = reinterpret_cast<REX::W32::ID3D11UnorderedAccessView*>(pooledProxyTexture->uav);
		live.copyTexture = pooledProxySaved.copyTexture;
		live.copySRView = pooledProxySaved.copySRView;
		pooledProxySlot = slot;
		pooledProxyActive = true;
	}

	void Upscaling::ReleasePooledSSLRProxy()
	{
		if (!pooledProxyActive) {
			return;
		}
		pooledProxyActive = false;

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		const std::uint32_t SSLRBlurHSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kSSRBlurred0);

		const bool slotReused = rendererData && SSLRBlurHSlot != pooledProxySlot;
		if (slotReused) {
			F4R_Upscaling::g_logger->LogWarning("SSLR pooled slot moved while it was held: slot={} now={}",
				pooledProxySlot, SSLRBlurHSlot);
		}

		if (rendererData && pooledProxySlot < rendererData->renderTargets.size() && rendererData->renderTargets[pooledProxySlot].texture == reinterpret_cast<REX::W32::ID3D11Texture2D*>(pooledProxyTexture->resource)) {
			rendererData->renderTargets[pooledProxySlot] = pooledProxySaved;
		}
		pooledProxySaved = {};
	}

	void Upscaling::ReleasePooledSSLRTexture()
	{
		pooledProxyTexture.reset();
		pooledProxyWidth = 0;
		pooledProxyHeight = 0;
		pooledProxyFormat = DXGI_FORMAT_UNKNOWN;
	}

	void Upscaling::BeginSSLRPass()
	{
		if (SSLRPassOpen) {
			return;
		}
		if (!OpenExtentPhase(ExtentPhase::SSLR, kProxySSLRCopyIn, false)) {
			return;
		}
		SSLRPassOpen = true;
		PushUnitScreenTriangle();
	}

	void Upscaling::EndSSLRPass()
	{
		if (!SSLRPassOpen) {
			return;
		}
		SSLRPassOpen = false;
		PopUnitScreenTriangle();
		CloseExtentPhase(kProxySSLRCopyOut);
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

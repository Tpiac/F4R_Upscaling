#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/D3DResources.hpp"

#include "Shaders/DepthMirrorCS.hpp"
#include "Shaders/ViewDepthLinearizeCS.hpp"

namespace
{
	ID3D11ShaderResourceView* ResolveSwappedSRV(
		ID3D11ShaderResourceView* a_bound,
		const std::array<RE::BSGraphics::RenderTarget, F4R_Upscaling::Upscaling::ExtentOverride::kProxyTargetCount>& a_from,
		const std::array<RE::BSGraphics::RenderTarget, F4R_Upscaling::Upscaling::ExtentOverride::kProxyTargetCount>& a_to)
	{
		for (std::uint32_t i = 0; i < F4R_Upscaling::Upscaling::ExtentOverride::kProxyTargetCount; ++i) {
			auto* fromSRV = reinterpret_cast<ID3D11ShaderResourceView*>(a_from[i].srView);
			auto* toSRV = reinterpret_cast<ID3D11ShaderResourceView*>(a_to[i].srView);
			if (fromSRV && toSRV && a_bound == fromSRV) {
				return toSRV;
			}
		}
		return nullptr;
	}
}

namespace F4R_Upscaling
{
	bool Upscaling::DepthStaging::Stage(float a_widthRatio, float a_heightRatio)
	{
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		auto* device = GetRenderer();
		if (!rendererData || !ctx || !device) {
			return false;
		}

		auto& state = *RE::BSGraphics::State::GetSingleton();
		const std::uint32_t screenW = state.screenWidth;
		const std::uint32_t screenH = state.screenHeight;
		if (screenW < 1 || screenH < 1) {
			return false;
		}

		const std::uint32_t renderW = ScaledExtent(screenW, a_widthRatio);
		const std::uint32_t renderH = ScaledExtent(screenH, a_heightRatio);
		if (renderW < 1 || renderH < 1) {
			return false;
		}

		bool recreateDepth = !texture || !texture->resource;
		if (!recreateDepth) {
			D3D11_TEXTURE2D_DESC liveDesc{};
			texture->resource->GetDesc(&liveDesc);
			recreateDepth = (liveDesc.Width != renderW || liveDesc.Height != renderH);
		}
		if (recreateDepth) {
			auto createdTexture = detail::CreateR32Texture(device, renderW, renderH, "StageExtentDepth");
			if (!createdTexture) {
				return false;
			}
			texture = std::move(createdTexture);
			frameStamp = 0;
		}

		if (!mirrorShader) {
			mirrorShader = detail::CreateComputeShaderFromBytecode(kDepthMirror, kDepthMirrorSize, device);
		}
		if (!mirrorShader) {
			return false;
		}

		auto* depthSRV = reinterpret_cast<ID3D11ShaderResourceView*>(
			rendererData->depthStencilTargets[ResolveDepthStencilID(RE::BSGraphics::DepthStencilTargetID::kMain)].srViewDepth);
		if (!depthSRV) {
			return false;
		}

		ID3D11UnorderedAccessView* linearDepthUAV = nullptr;
		std::uint32_t linearScreenW = screenW;
		std::uint32_t linearScreenH = screenH;
		{
			const std::uint32_t linearSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kSAOCameraZ);
			if (linearSlot < rendererData->renderTargets.size()) {
				linearDepthUAV = reinterpret_cast<ID3D11UnorderedAccessView*>(
					rendererData->renderTargets[linearSlot].uaView);
				if (linearDepthUAV) {
					auto* linearTexture = reinterpret_cast<ID3D11Texture2D*>(
						rendererData->renderTargets[linearSlot].texture);
					if (linearTexture) {
						D3D11_TEXTURE2D_DESC linearDesc{};
						linearTexture->GetDesc(&linearDesc);
						if (linearDesc.Width >= 1 && linearDesc.Height >= 1) {
							linearScreenW = linearDesc.Width;
							linearScreenH = linearDesc.Height;
						}
					}
				}
			}
		}

		if (linearDepthUAV && !linearizeShader) {
			linearizeShader = detail::CreateComputeShaderFromBytecode(kViewDepthLinearize, kViewDepthLinearizeSize, device);
		}
		if (linearDepthUAV && !linearizeCB) {
			linearizeCB = detail::CreateConstantBuffer(device, "linearDepthCB", sizeof(detail::DepthLinearizeConstants));
		}
		const bool canLinearize = linearDepthUAV && linearizeShader && linearizeCB;

		const bool needCopy = frameStamp != state.frameCount || frameStamp == 0;
		if (needCopy) {
			ID3D11RenderTargetView* prevRTV = nullptr;
			ID3D11DepthStencilView* prevDSV = nullptr;
			ctx->OMGetRenderTargets(1, &prevRTV, &prevDSV);
			ctx->OMSetRenderTargets(0, nullptr, nullptr);

			ID3D11ShaderResourceView* nullSRVs[Upscaling::ExtentOverride::kProxySRVSlotCount] = {};
			ctx->CSSetShaderResources(0, Upscaling::ExtentOverride::kProxySRVSlotCount, nullSRVs);
			ID3D11UnorderedAccessView* nullUAVs[8] = {};
			ctx->CSSetUnorderedAccessViews(0, 8, nullUAVs, nullptr);

			ID3D11ShaderResourceView* srvs[1] = { depthSRV };
			if (canLinearize) {
				const auto [cameraNear, cameraFar] = GetCameraNearFar();
				detail::DepthLinearizeConstants constants{};
				constants.screenExtentX = linearScreenW;
				constants.screenExtentY = linearScreenH;
				constants.renderExtentX = renderW;
				constants.renderExtentY = renderH;
				constants.depthPlanesX = cameraFar;
				constants.depthPlanesY = cameraNear;
				constants.depthPlanesZ = cameraFar - cameraNear;
				constants.depthPlanesW = cameraFar * cameraNear;
				ctx->UpdateSubresource(linearizeCB, 0, nullptr, &constants, 0, 0);
				detail::RunComputePass(ctx, linearizeShader, linearizeCB, srvs, 1, linearDepthUAV,
					(linearScreenW + kDispatchGroupSize - 1) / kDispatchGroupSize, (linearScreenH + kDispatchGroupSize - 1) / kDispatchGroupSize);
			}

			detail::RunComputePass(ctx, mirrorShader, nullptr, srvs, 1, texture->uav,
				(renderW + kDispatchGroupSize - 1) / kDispatchGroupSize, (renderH + kDispatchGroupSize - 1) / kDispatchGroupSize);

			ID3D11RenderTargetView* prevTargets[1] = { prevRTV };
			ctx->OMSetRenderTargets(1, prevTargets, prevDSV);
			if (prevRTV) {
				prevRTV->Release();
			}
			if (prevDSV) {
				prevDSV->Release();
			}
			frameStamp = state.frameCount;
		}

		if (backupView) {
			Unstage();
		}
		backupView = depthSRV;
		backupView->AddRef();
		rendererData->depthStencilTargets[ResolveDepthStencilID(RE::BSGraphics::DepthStencilTargetID::kMain)].srViewDepth =
			reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(texture->srv);
		return true;
	}

	void Upscaling::DepthStaging::Unstage()
	{
		if (!backupView) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (rendererData) {
			rendererData->depthStencilTargets[ResolveDepthStencilID(RE::BSGraphics::DepthStencilTargetID::kMain)].srViewDepth =
				reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(backupView);
		}
		backupView->Release();
		backupView = nullptr;
	}

	void Upscaling::DepthStaging::ReleaseShaders()
	{
		SafeRelease(mirrorShader);
		SafeRelease(linearizeShader);
		SafeRelease(linearizeCB);
	}

	void Upscaling::DepthStaging::ReleaseTexture()
	{
		texture.reset();
	}

	bool Upscaling::ExtentOverride::Open(Upscaling& a_owner, ExtentPhase a_pass, std::span<const std::uint32_t> a_copyIn,
		bool a_clearProxies)
	{
		if (a_pass >= ExtentOverride::ExtentPhase::Count) {
			return false;
		}
		if (!valid || overridden) {
			return false;
		}
		if (a_owner.HBAO.IsActive()) {
			return false;
		}

		auto& a_rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (!rendererData || !ctx) {
			return false;
		}
		if (IsFullExtentScale(GetDynamicWidthRatio(a_rtMgr)) && IsFullExtentScale(GetDynamicHeightRatio(a_rtMgr))) {
			return false;
		}

		swappedMask = 0;
		for (std::uint32_t i = 0; i < ExtentOverride::kProxyTargetCount; ++i) {
			const std::uint32_t slot = ResolveRenderTargetID(ExtentOverride::kProxyTargets[i]);
			if (slot >= rendererData->renderTargets.size()) {
				fullTargets[i] = {};
				continue;
			}
			auto& liveTarget = rendererData->renderTargets[slot];
			if (!liveTarget.texture || !proxies[i].texture) {
				fullTargets[i] = {};
				continue;
			}
			fullTargets[i] = liveTarget;
			swappedMask |= (1u << i);
		}

		std::uint32_t copyMask = 0;
		for (const auto target : a_copyIn) {
			for (std::uint32_t i = 0; i < ExtentOverride::kProxyTargetCount; ++i) {
				if (ExtentOverride::kProxyTargets[i] == target) {
					copyMask |= (1u << i);
					break;
				}
			}
		}

		if (a_clearProxies) {
			for (std::uint32_t i = 0; i < ExtentOverride::kProxyTargetCount; ++i) {
				auto* rtv = reinterpret_cast<ID3D11RenderTargetView*>(proxies[i].rtView);
				if (rtv) {
					ctx->ClearRenderTargetView(rtv, kClearZero.data());
				}
			}
		}

		for (std::uint32_t i = 0; i < ExtentOverride::kProxyTargetCount; ++i) {
			if ((copyMask & (1u << i)) == 0 || (swappedMask & (1u << i)) == 0) {
				continue;
			}
			auto* proxyTexture = reinterpret_cast<ID3D11Texture2D*>(proxies[i].texture);
			D3D11_TEXTURE2D_DESC proxyDesc{};
			proxyTexture->GetDesc(&proxyDesc);
			detail::CopyExtentRegion(ctx, proxyTexture,
				reinterpret_cast<ID3D11Texture2D*>(fullTargets[i].texture), proxyDesc.Width, proxyDesc.Height);
		}

		ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedRTVs, &savedDSV);

		savedResolution = UnscaledPassState::Capture(&a_rtMgr, nullptr);
		ApplyExtentOverride(true);
		overridden = true;

		a_owner.depthStaging.Stage(widthRatio, heightRatio);
		return true;
	}

	void Upscaling::ExtentOverride::ApplyScaledTargetMetadata(const UnscaledPassState& a_snapshot, bool a_takeSnapshot)
	{
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		for (std::uint32_t i = 0; i < ExtentOverride::kProxyTargetMetaCount; ++i) {
			if (a_takeSnapshot) {
				fullMeta[i] = rtMgr.renderTargetDataArray[i];
			}
			rtMgr.renderTargetDataArray[i].width = static_cast<std::uint32_t>(
				static_cast<float>(fullMeta[i].width) * a_snapshot.widthScale);
			rtMgr.renderTargetDataArray[i].height = static_cast<std::uint32_t>(
				static_cast<float>(fullMeta[i].height) * a_snapshot.heightScale);
		}
	}

	void Upscaling::ExtentOverride::RestoreFullRenderTargetMetadata()
	{
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		for (std::uint32_t i = 0; i < ExtentOverride::kProxyTargetMetaCount; ++i) {
			rtMgr.renderTargetDataArray[i] = fullMeta[i];
		}
	}

	void Upscaling::ExtentOverride::SwapBoundPSResources(ID3D11DeviceContext* a_ctx, const std::function<ID3D11ShaderResourceView*(ID3D11ShaderResourceView*)>& a_resolve)
	{
		if (!a_ctx) {
			return;
		}
		ID3D11ShaderResourceView* boundSRVs[ExtentOverride::kProxySRVSlotCount] = {};
		a_ctx->PSGetShaderResources(0, ExtentOverride::kProxySRVSlotCount, boundSRVs);
		for (std::uint32_t slot = 0; slot < ExtentOverride::kProxySRVSlotCount; ++slot) {
			if (!boundSRVs[slot]) {
				continue;
			}
			if (auto* replacement = a_resolve(boundSRVs[slot])) {
				a_ctx->PSSetShaderResources(slot, 1, &replacement);
			}
			boundSRVs[slot]->Release();
		}
	}

	void Upscaling::ExtentOverride::ApplyExtentOverride(bool a_takeMetadataSnapshot)
	{
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (!rendererData) {
			return;
		}

		for (std::uint32_t i = 0; i < ExtentOverride::kProxyTargetCount; ++i) {
			if ((swappedMask & (1u << i)) == 0) {
				continue;
			}
			const std::uint32_t slot = ResolveRenderTargetID(ExtentOverride::kProxyTargets[i]);
			if (slot >= rendererData->renderTargets.size()) {
				continue;
			}
			rendererData->renderTargets[slot] = proxies[i];
		}

		ApplyScaledTargetMetadata(savedResolution, a_takeMetadataSnapshot);

		SwapBoundPSResources(ctx, [&](ID3D11ShaderResourceView* a_bound) -> ID3D11ShaderResourceView* {
			return ResolveSwappedSRV(a_bound, fullTargets, proxies);
		});

		DropDynamicResolutionToFullExtent(rtMgr);
		SetDynamicViewportDefault(rtMgr, false);
	}

	void Upscaling::ExtentOverride::Reassert()
	{
		if (!overridden) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (!rendererData || !ctx) {
			return;
		}
		ApplyExtentOverride(false);
	}

	bool Upscaling::ExtentOverride::WillDeferredScatterRun() const
	{
		if (!IsOG()) {
			return false;
		}

		constexpr std::uintptr_t kDeferredScatterManagerOffset = 0x6723350;
		constexpr std::uintptr_t kDeferredScatterCountOffset = 0x420;
		constexpr std::uintptr_t kDeferredScatterArrayStride = 0xA * sizeof(void*);
		constexpr std::uintptr_t kDeferredScatterPendingOffset = 0x1C;

		const auto baseAddress = REL::Module::GetSingleton().GetBaseAddress();
		if (baseAddress == 0) {
			return false;
		}
		const auto* base = reinterpret_cast<const std::uint8_t*>(baseAddress);
		auto* managerSlot = reinterpret_cast<void**>(const_cast<std::uint8_t*>(base) + kDeferredScatterManagerOffset);
		if (!*managerSlot) {
			return false;
		}
		auto* countSlot = *reinterpret_cast<void**>(
			reinterpret_cast<std::uint8_t*>(*managerSlot) + kDeferredScatterCountOffset + kDeferredScatterArrayStride);
		if (!countSlot) {
			return false;
		}
		const bool result = *reinterpret_cast<const int*>(
								reinterpret_cast<std::uint8_t*>(countSlot) + kDeferredScatterPendingOffset) > 0;
		return result;
	}

	void Upscaling::ExtentOverride::Close(Upscaling& a_owner, std::span<const std::uint32_t> a_copyOut)
	{
		if (!overridden) {
			return;
		}
		auto& a_rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* ctx = GetImmediateContext();

		a_owner.depthStaging.Unstage();

		RestoreFullRenderTargetMetadata();

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (rendererData) {
			for (std::uint32_t i = 0; i < ExtentOverride::kProxyTargetCount; ++i) {
				if ((swappedMask & (1u << i)) == 0) {
					continue;
				}
				const std::uint32_t slot = ResolveRenderTargetID(ExtentOverride::kProxyTargets[i]);
				if (slot >= rendererData->renderTargets.size()) {
					continue;
				}
				if (ctx && std::ranges::find(a_copyOut, ExtentOverride::kProxyTargets[i]) != a_copyOut.end()) {
					auto* proxyTexture = reinterpret_cast<ID3D11Texture2D*>(proxies[i].texture);
					auto* originalTexture = reinterpret_cast<ID3D11Texture2D*>(fullTargets[i].texture);
					if (proxyTexture && originalTexture) {
						D3D11_TEXTURE2D_DESC proxyDesc{};
						proxyTexture->GetDesc(&proxyDesc);
						detail::CopyExtentRegion(ctx, originalTexture, proxyTexture, proxyDesc.Width, proxyDesc.Height);
					}
				}
				rendererData->renderTargets[slot] = fullTargets[i];
			}
		}

		if (ctx) {
			SwapBoundPSResources(ctx, [&](ID3D11ShaderResourceView* a_bound) -> ID3D11ShaderResourceView* {
				return ResolveSwappedSRV(a_bound, proxies, fullTargets);
			});
		}

		a_rtMgr.SetDynamicResolutionState(savedResolution.widthScale, savedResolution.heightScale, savedResolution.active);
		SetDynamicViewportDefault(a_rtMgr, savedResolution.viewportDefault);

		if (ctx) {
			ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedRTVs, savedDSV);
		}
		for (std::uint32_t i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
			SafeRelease(savedRTVs[i]);
			savedRTVs[i] = nullptr;
		}
		SafeRelease(savedDSV);
		savedDSV = nullptr;

		overridden = false;
		swappedMask = 0;
	}

	void Upscaling::CancelExtentPhase()
	{
		if (!extent.overridden) {
			return;
		}
		SSLR.passOpen = false;
		compositePassOpen = false;
		extent.Close(*this, {});
		triangle.PopUnitScreenTriangle();
	}
}

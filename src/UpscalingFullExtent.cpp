#include "PCH.hpp"
#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"

#include "Shaders/DepthMirrorCS.hpp"
#include "Shaders/ViewDepthLinearizeCS.hpp"

namespace F4R_Upscaling
{
	bool Upscaling::StageExtentDepth()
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

		const std::uint32_t renderW = static_cast<std::uint32_t>(static_cast<float>(screenW) * scaledTargetWidthRatio);
		const std::uint32_t renderH = static_cast<std::uint32_t>(static_cast<float>(screenH) * scaledTargetHeightRatio);
		if (renderW < 1 || renderH < 1) {
			return false;
		}

		bool recreateDepth = !fullExtentDepthTexture || !fullExtentDepthTexture->resource;
		if (!recreateDepth) {
			D3D11_TEXTURE2D_DESC liveDesc{};
			fullExtentDepthTexture->resource->GetDesc(&liveDesc);
			recreateDepth = (liveDesc.Width != renderW || liveDesc.Height != renderH);
		}
		if (recreateDepth) {
			auto texture = detail::CreateR32Texture(device, renderW, renderH, "StageExtentDepth");
			if (!texture) {
				return false;
			}
			fullExtentDepthTexture = std::move(texture);
			fullExtentDepthFrame = 0;
		}

		if (!fullExtentDepthShader) {
			fullExtentDepthShader = detail::CreateComputeShaderFromBytecode(kDepthMirror, kDepthMirrorSize, device);
		}
		if (!fullExtentDepthShader) {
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

		if (linearDepthUAV && !linearDepthShader) {
			linearDepthShader = detail::CreateComputeShaderFromBytecode(kViewDepthLinearize, kViewDepthLinearizeSize, device);
		}
		if (linearDepthUAV && !linearDepthCB) {
			linearDepthCB = detail::CreateConstantBuffer(device, "linearDepthCB", sizeof(detail::DepthLinearizeConstants));
		}
		const bool canLinearize = linearDepthUAV && linearDepthShader && linearDepthCB;

		const bool needCopy = fullExtentDepthFrame != state.frameCount || fullExtentDepthFrame == 0;
		if (needCopy) {
			ID3D11RenderTargetView* prevRTV = nullptr;
			ID3D11DepthStencilView* prevDSV = nullptr;
			ctx->OMGetRenderTargets(1, &prevRTV, &prevDSV);
			ctx->OMSetRenderTargets(0, nullptr, nullptr);

			ID3D11ShaderResourceView* nullSRVs[kProxySRVSlotCount] = {};
			ctx->CSSetShaderResources(0, kProxySRVSlotCount, nullSRVs);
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
				ctx->UpdateSubresource(linearDepthCB, 0, nullptr, &constants, 0, 0);
				detail::RunComputePass(ctx, linearDepthShader, linearDepthCB, srvs, 1, linearDepthUAV,
					(linearScreenW + kDispatchGroupSize - 1) / kDispatchGroupSize, (linearScreenH + kDispatchGroupSize - 1) / kDispatchGroupSize);
			}

			detail::RunComputePass(ctx, fullExtentDepthShader, nullptr, srvs, 1, fullExtentDepthTexture->uav,
				(renderW + kDispatchGroupSize - 1) / kDispatchGroupSize, (renderH + kDispatchGroupSize - 1) / kDispatchGroupSize);

			ID3D11RenderTargetView* prevTargets[1] = { prevRTV };
			ctx->OMSetRenderTargets(1, prevTargets, prevDSV);
			if (prevRTV) {
				prevRTV->Release();
			}
			if (prevDSV) {
				prevDSV->Release();
			}
			fullExtentDepthFrame = state.frameCount;
		}

		if (fullExtentDepthBackup) {
			UnstageExtentDepth();
		}
		fullExtentDepthBackup = depthSRV;
		fullExtentDepthBackup->AddRef();
		rendererData->depthStencilTargets[ResolveDepthStencilID(RE::BSGraphics::DepthStencilTargetID::kMain)].srViewDepth =
			reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(fullExtentDepthTexture->srv);
		return true;
	}

	void Upscaling::UnstageExtentDepth()
	{
		if (!fullExtentDepthBackup) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (rendererData) {
			rendererData->depthStencilTargets[ResolveDepthStencilID(RE::BSGraphics::DepthStencilTargetID::kMain)].srViewDepth =
				reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(fullExtentDepthBackup);
		}
		fullExtentDepthBackup->Release();
		fullExtentDepthBackup = nullptr;
	}

	bool Upscaling::OpenExtentPhase(ExtentPhase a_pass, std::span<const std::uint32_t> a_copyIn,
		bool a_clearProxies)
	{
		if (a_pass >= ExtentPhase::Count) {
			return false;
		}
		if (!scaledTargetsValid || scaledTargetsOverridden) {
			return false;
		}
		if (hbaoActive) {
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

		for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
			const std::uint32_t slot = ResolveRenderTargetID(kProxyTargets[i]);
			if (slot >= rendererData->renderTargets.size()) {
				return false;
			}
			if (!fullScaledTargets[i].texture || !scaledProxies[i].texture) {
				return false;
			}
			if (rendererData->renderTargets[slot].texture !=
				reinterpret_cast<REX::W32::ID3D11Texture2D*>(fullScaledTargets[i].texture)) {
				ReleaseScaledTargets();
				return false;
			}
		}

		std::uint32_t copyMask = 0;
		for (const auto target : a_copyIn) {
			for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
				if (kProxyTargets[i] == target) {
					copyMask |= (1u << i);
					break;
				}
			}
		}

		if (a_clearProxies) {
			for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
				auto* rtv = reinterpret_cast<ID3D11RenderTargetView*>(scaledProxies[i].rtView);
				if (rtv) {
					ctx->ClearRenderTargetView(rtv, kClearZero.data());
				}
			}
		}

		for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
			if ((copyMask & (1u << i)) == 0) {
				continue;
			}
			auto* proxyTexture = reinterpret_cast<ID3D11Texture2D*>(scaledProxies[i].texture);
			D3D11_TEXTURE2D_DESC proxyDesc{};
			proxyTexture->GetDesc(&proxyDesc);
			D3D11_BOX box{};
			box.right = static_cast<LONG>(proxyDesc.Width);
			box.bottom = static_cast<LONG>(proxyDesc.Height);
			box.back = 1;
			ctx->CopySubresourceRegion(proxyTexture, 0, 0, 0, 0,
				reinterpret_cast<ID3D11Texture2D*>(fullScaledTargets[i].texture), 0, &box);
		}

		ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedPassRTVs, &savedPassDSV);

		savedPassResolution.widthScale = GetDynamicWidthRatio(a_rtMgr);
		savedPassResolution.heightScale = GetDynamicHeightRatio(a_rtMgr);
		savedPassResolution.active = IsDynamicResolutionActivated(a_rtMgr);
		savedPassResolution.viewportDefault = IsDynamicViewportDefault(a_rtMgr);
		ApplyExtentOverride(true);
		scaledTargetsOverridden = true;

		StageExtentDepth();
		return true;
	}

	void Upscaling::ApplyScaledTargetMetadata(bool a_takeSnapshot)
	{
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		for (std::uint32_t i = 0; i < kProxyTargetMetaCount; ++i) {
			if (a_takeSnapshot) {
				fullRenderTargetMeta[i] = rtMgr.renderTargetDataArray[i];
			}
			rtMgr.renderTargetDataArray[i].width = static_cast<std::uint32_t>(
				static_cast<float>(fullRenderTargetMeta[i].width) * savedPassResolution.widthScale);
			rtMgr.renderTargetDataArray[i].height = static_cast<std::uint32_t>(
				static_cast<float>(fullRenderTargetMeta[i].height) * savedPassResolution.heightScale);
		}
	}

	void Upscaling::RestoreFullRenderTargetMetadata()
	{
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		for (std::uint32_t i = 0; i < kProxyTargetMetaCount; ++i) {
			rtMgr.renderTargetDataArray[i] = fullRenderTargetMeta[i];
		}
	}

	void Upscaling::SwapBoundSRVsToProxy(ID3D11DeviceContext* a_ctx)
	{
		if (!a_ctx) {
			return;
		}
		ID3D11ShaderResourceView* boundSRVs[kProxySRVSlotCount] = {};
		a_ctx->PSGetShaderResources(0, kProxySRVSlotCount, boundSRVs);
		for (std::uint32_t slot = 0; slot < kProxySRVSlotCount; ++slot) {
			if (!boundSRVs[slot]) {
				continue;
			}
			for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
				auto* originalSRV = reinterpret_cast<ID3D11ShaderResourceView*>(fullScaledTargets[i].srView);
				auto* proxySRV = reinterpret_cast<ID3D11ShaderResourceView*>(scaledProxies[i].srView);
				if (originalSRV && proxySRV && boundSRVs[slot] == originalSRV) {
					a_ctx->PSSetShaderResources(slot, 1, &proxySRV);
					break;
				}
			}
			boundSRVs[slot]->Release();
		}
	}

	void Upscaling::ApplyExtentOverride(bool a_takeMetadataSnapshot)
	{
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (!rendererData) {
			return;
		}

		for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
			const std::uint32_t slot = ResolveRenderTargetID(kProxyTargets[i]);
			if (slot >= rendererData->renderTargets.size()) {
				continue;
			}
			rendererData->renderTargets[slot] = scaledProxies[i];
		}

		ApplyScaledTargetMetadata(a_takeMetadataSnapshot);

		SwapBoundSRVsToProxy(ctx);

		DropDynamicResolutionToFullExtent(rtMgr);
		SetDynamicViewportDefault(rtMgr, false);
	}

	void Upscaling::ReassertFullExtentOverride()
	{
		if (!scaledTargetsOverridden) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (!rendererData || !ctx) {
			return;
		}
		ApplyExtentOverride(false);
	}

	bool Upscaling::WillDeferredScatterRun() const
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
			reinterpret_cast<std::uint8_t*>(*managerSlot) + kDeferredScatterCountOffset +
			kDeferredScatterArrayStride);
		if (!countSlot) {
			return false;
		}
		const bool result = *reinterpret_cast<const int*>(
			reinterpret_cast<std::uint8_t*>(countSlot) + kDeferredScatterPendingOffset) > 0;
		return result;
	}

	void Upscaling::CloseExtentPhase(std::span<const std::uint32_t> a_copyOut)
	{
		if (!scaledTargetsOverridden) {
			return;
		}
		auto& a_rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* ctx = GetImmediateContext();

		UnstageExtentDepth();

		RestoreFullRenderTargetMetadata();

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (rendererData) {
			for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
				const std::uint32_t slot = ResolveRenderTargetID(kProxyTargets[i]);
				if (slot >= rendererData->renderTargets.size()) {
					continue;
				}
				if (ctx && std::ranges::find(a_copyOut, kProxyTargets[i]) != a_copyOut.end()) {
					auto* proxyTexture = reinterpret_cast<ID3D11Texture2D*>(scaledProxies[i].texture);
					auto* originalTexture = reinterpret_cast<ID3D11Texture2D*>(fullScaledTargets[i].texture);
					if (proxyTexture && originalTexture) {
						D3D11_TEXTURE2D_DESC proxyDesc{};
						proxyTexture->GetDesc(&proxyDesc);
						D3D11_BOX box{};
						box.right = static_cast<LONG>(proxyDesc.Width);
						box.bottom = static_cast<LONG>(proxyDesc.Height);
						box.back = 1;
						ctx->CopySubresourceRegion(originalTexture, 0, 0, 0, 0, proxyTexture, 0, &box);
					}
				}
				rendererData->renderTargets[slot] = fullScaledTargets[i];
			}
		}

		if (ctx) {
			ID3D11ShaderResourceView* boundSRVs[kProxySRVSlotCount] = {};
			ctx->PSGetShaderResources(0, kProxySRVSlotCount, boundSRVs);
			for (std::uint32_t slot = 0; slot < kProxySRVSlotCount; ++slot) {
				if (!boundSRVs[slot]) {
					continue;
				}
				for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
					auto* originalSRV = reinterpret_cast<ID3D11ShaderResourceView*>(fullScaledTargets[i].srView);
					auto* proxySRV = reinterpret_cast<ID3D11ShaderResourceView*>(scaledProxies[i].srView);
					if (originalSRV && proxySRV && boundSRVs[slot] == proxySRV) {
						ctx->PSSetShaderResources(slot, 1, &originalSRV);
						break;
					}
				}
				boundSRVs[slot]->Release();
			}
		}

		a_rtMgr.SetDynamicResolutionState(savedPassResolution.widthScale, savedPassResolution.heightScale, savedPassResolution.active);
		SetDynamicViewportDefault(a_rtMgr, savedPassResolution.viewportDefault);

		if (ctx) {
			ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedPassRTVs, savedPassDSV);
		}
		for (std::uint32_t i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
			SafeRelease(savedPassRTVs[i]);
			savedPassRTVs[i] = nullptr;
		}
		SafeRelease(savedPassDSV);
		savedPassDSV = nullptr;

		scaledTargetsOverridden = false;
	}

	void Upscaling::CancelExtentPhase()
	{
		if (!scaledTargetsOverridden) {
			return;
		}
		sslrPassOpen = false;
		compositePassOpen = false;
		CloseExtentPhase(std::span<const std::uint32_t>{});
		PopUnitScreenTriangle();
	}
}

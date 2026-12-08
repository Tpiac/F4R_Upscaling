#include "PCH.hpp"
#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"

#include "Shaders/DepthCopy.hpp"
#include "Shaders/LinearizeDepth.hpp"

namespace F4R_Upscaling
{
	bool Upscaling::PushFullExtentDepth()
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

		bool recreateDepth = !depthOverrideTexture || !depthOverrideTexture->resource;
		if (!recreateDepth) {
			D3D11_TEXTURE2D_DESC liveDesc{};
			depthOverrideTexture->resource->GetDesc(&liveDesc);
			recreateDepth = (liveDesc.Width != renderW || liveDesc.Height != renderH);
		}
		if (recreateDepth) {
			auto texture = detail::CreateR32Texture(device, renderW, renderH, "PushFullExtentDepth");
			if (!texture) {
				return false;
			}
			depthOverrideTexture = std::move(texture);
			depthOverrideFrame = 0;
		}

		if (!depthOverrideShader) {
			depthOverrideShader = detail::CreateComputeShaderFromBytecode(kDepthCopy, kDepthCopySize, device);
		}
		if (!depthOverrideShader) {
			return false;
		}

		auto* depthSRV = reinterpret_cast<ID3D11ShaderResourceView*>(
			rendererData->depthStencilTargets[DepthStencil::kMain].srViewDepth);
		if (!depthSRV) {
			return false;
		}

		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		const auto* targetIDs = GetRenderTargetIDs(rtMgr);
		ID3D11UnorderedAccessView* linearDepthUAV = nullptr;
		std::uint32_t linearScreenW = screenW;
		std::uint32_t linearScreenH = screenH;
		if (targetIDs) {
			const std::uint32_t linearSlot = targetIDs[LogicalRenderTarget::kSAOCameraZ];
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
			linearDepthShader = detail::CreateComputeShaderFromBytecode(kLinearizeDepth, kLinearizeDepthSize, device);
		}
		if (linearDepthUAV && !linearDepthCB) {
			linearDepthCB = detail::CreateConstantBuffer(device, "linearDepthCB", sizeof(detail::MotionVectorConstants));
		}
		const bool canLinearize = linearDepthUAV && linearDepthShader && linearDepthCB;

		const bool needCopy = depthOverrideFrame != state.frameCount || depthOverrideFrame == 0;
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
				float cameraNear = 0.0f;
				float cameraFar = 1.0f;
				GetCameraNearFar(cameraNear, cameraFar);
				detail::MotionVectorConstants constants{};
				constants.screenWidth = linearScreenW;
				constants.screenHeight = linearScreenH;
				constants.renderWidth = renderW;
				constants.renderHeight = renderH;
				constants.cameraFar = cameraFar;
				constants.cameraNear = cameraNear;
				constants.cameraFarMinusNear = cameraFar - cameraNear;
				constants.cameraFarTimesNear = cameraFar * cameraNear;
				ctx->UpdateSubresource(linearDepthCB, 0, nullptr, &constants, 0, 0);
				detail::RunComputePass(ctx, linearDepthShader, linearDepthCB, srvs, 1, linearDepthUAV,
					(linearScreenW + 7) / 8, (linearScreenH + 7) / 8);
			}

			detail::RunComputePass(ctx, depthOverrideShader, nullptr, srvs, 1, depthOverrideTexture->uav,
				(renderW + 7) / 8, (renderH + 7) / 8);

			ID3D11RenderTargetView* prevTargets[1] = { prevRTV };
			ctx->OMSetRenderTargets(1, prevTargets, prevDSV);
			if (prevRTV) {
				prevRTV->Release();
			}
			if (prevDSV) {
				prevDSV->Release();
			}
			depthOverrideFrame = state.frameCount;
		}

		if (depthOverrideBackup) {
			PopFullExtentDepth();
		}
		depthOverrideBackup = depthSRV;
		depthOverrideBackup->AddRef();
		rendererData->depthStencilTargets[DepthStencil::kMain].srViewDepth =
			reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(depthOverrideTexture->srv);
		return true;
	}

	void Upscaling::PopFullExtentDepth()
	{
		if (!depthOverrideBackup) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (rendererData) {
			rendererData->depthStencilTargets[DepthStencil::kMain].srViewDepth =
				reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(depthOverrideBackup);
		}
		depthOverrideBackup->Release();
		depthOverrideBackup = nullptr;
	}

	bool Upscaling::EnterFullExtentPass(ProxyPass a_pass, std::span<const std::uint32_t> a_copyIn,
		bool a_clearProxies)
	{
		if (a_pass >= ProxyPass::Count) {
			return false;
		}
		if (!scaledTargetsValid || scaledTargetsOverridden) {
			return false;
		}

		auto& a_rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		const auto* targetIDs = GetRenderTargetIDs(a_rtMgr);
		if (!rendererData || !ctx || !targetIDs) {
			return false;
		}

		for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
			const std::uint32_t slot = targetIDs[kProxyTargets[i]];
			if (slot >= rendererData->renderTargets.size()) {
				return false;
			}
			if (!savedScaledTargets[i].texture || !proxyScaledTargets[i].texture) {
				return false;
			}
			if (rendererData->renderTargets[slot].texture !=
				reinterpret_cast<REX::W32::ID3D11Texture2D*>(savedScaledTargets[i].texture)) {
				pendingReleaseScaledTargets = true;
				return false;
			}
		}

		auto& profile = proxyPassProfiles[static_cast<std::size_t>(a_pass)];

		std::uint32_t staticMask = 0;
		for (const auto target : a_copyIn) {
			for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
				if (kProxyTargets[i] == target) {
					staticMask |= (1u << i);
					break;
				}
			}
		}
		profile.staticMask = staticMask;

		const bool narrowed = false;
		std::uint32_t copyMask = staticMask;
		if (narrowed) {
			copyMask = profile.copyInMask & staticMask;
		}
		profile.fallback = false;

		static const std::array<float, 4> kClearZero = { 0.0f, 0.0f, 0.0f, 0.0f };
		if (a_clearProxies) {
			for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
				auto* rtv = reinterpret_cast<ID3D11RenderTargetView*>(proxyScaledTargets[i].rtView);
				if (rtv) {
					ctx->ClearRenderTargetView(rtv, kClearZero.data());
				}
			}
		}

		for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
			if ((copyMask & (1u << i)) == 0) {
				continue;
			}
			auto* proxyTexture = reinterpret_cast<ID3D11Texture2D*>(proxyScaledTargets[i].texture);
			D3D11_TEXTURE2D_DESC proxyDesc{};
			proxyTexture->GetDesc(&proxyDesc);
			D3D11_BOX box{};
			box.right = static_cast<LONG>(proxyDesc.Width);
			box.bottom = static_cast<LONG>(proxyDesc.Height);
			box.back = 1;
			ctx->CopySubresourceRegion(proxyTexture, 0, 0, 0, 0,
				reinterpret_cast<ID3D11Texture2D*>(savedScaledTargets[i].texture), 0, &box);
		}

		for (std::uint32_t i = 0; i < kProxyTargetMetaCount; ++i) {
			savedRenderTargetMeta[i] = a_rtMgr.renderTargetDataArray[i];
		}

		ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedPassRTVs, &savedPassDSV);

		ID3D11ShaderResourceView* boundSRVs[kProxySRVSlotCount] = {};
		ctx->PSGetShaderResources(0, kProxySRVSlotCount, boundSRVs);
		for (std::uint32_t slot = 0; slot < kProxySRVSlotCount; ++slot) {
			if (!boundSRVs[slot]) {
				continue;
			}
			for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
				auto* originalSRV = reinterpret_cast<ID3D11ShaderResourceView*>(savedScaledTargets[i].srView);
				auto* proxySRV = reinterpret_cast<ID3D11ShaderResourceView*>(proxyScaledTargets[i].srView);
				if (originalSRV && proxySRV && boundSRVs[slot] == originalSRV) {
					ctx->PSSetShaderResources(slot, 1, &proxySRV);
					break;
				}
			}
			boundSRVs[slot]->Release();
		}

		savedUseDynViewportAsDefault = GetUseDynViewportAsDefault(a_rtMgr);
		ApplyFullExtentOverride();
		scaledTargetsOverridden = true;
		activeProxyPass = a_pass;
		activeCopyInMask = copyMask;

		PushFullExtentDepth();
		return true;
	}

	void Upscaling::ReapplyFullExtentOverride()
	{
		if (!scaledTargetsOverridden) {
			return;
		}
		ApplyFullExtentOverride();
	}

	void Upscaling::ApplyFullExtentOverride()
	{
		auto& a_rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		const auto* targetIDs = GetRenderTargetIDs(a_rtMgr);
		if (!rendererData || !targetIDs) {
			return;
		}

		for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
			const std::uint32_t slot = targetIDs[kProxyTargets[i]];
			if (slot >= rendererData->renderTargets.size()) {
				continue;
			}
			rendererData->renderTargets[slot] = proxyScaledTargets[i];
		}

		for (std::uint32_t i = 0; i < kProxyTargetMetaCount; ++i) {
			a_rtMgr.renderTargetDataArray[i] = savedRenderTargetMeta[i];
			a_rtMgr.renderTargetDataArray[i].width = static_cast<std::uint32_t>(
				static_cast<float>(savedRenderTargetMeta[i].width) * scaledTargetWidthRatio);
			a_rtMgr.renderTargetDataArray[i].height = static_cast<std::uint32_t>(
				static_cast<float>(savedRenderTargetMeta[i].height) * scaledTargetHeightRatio);
		}

		SetGlobalDynamicRatio(a_rtMgr, 1.0f, 1.0f);
		GetSetUseDynViewportAsDefault()(&a_rtMgr, false);
		GetSetCurrentViewportDefault()(&a_rtMgr);
	}

	void Upscaling::ResetProxyPassProfiles()
	{
		for (auto& profile : proxyPassProfiles) {
			profile = ProxyPassProfile{};
		}
		proxyPassProfiles[static_cast<std::size_t>(ProxyPass::CompositeA)].narrowable = true;
		proxyPassProfiles[static_cast<std::size_t>(ProxyPass::CompositeB)].narrowable = true;
		activeCopyInMask = 0;
		pendingObservedMask = 0;
		activeProxyPass = ProxyPass::Count;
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

	std::uint32_t Upscaling::ObserveBoundProxySRVs(bool a_rebind)
	{
		auto* ctx = GetImmediateContext();
		std::uint32_t observedMask = 0;
		if (!ctx) {
			return observedMask;
		}

		ID3D11ShaderResourceView* boundSRVs[kProxySRVSlotCount] = {};
		ctx->PSGetShaderResources(0, kProxySRVSlotCount, boundSRVs);
		for (std::uint32_t slot = 0; slot < kProxySRVSlotCount; ++slot) {
			if (!boundSRVs[slot]) {
				continue;
			}
			for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
				auto* originalSRV = reinterpret_cast<ID3D11ShaderResourceView*>(savedScaledTargets[i].srView);
				auto* proxySRV = reinterpret_cast<ID3D11ShaderResourceView*>(proxyScaledTargets[i].srView);
				if (originalSRV && proxySRV && boundSRVs[slot] == proxySRV) {
					observedMask |= (1u << i);
					if (a_rebind) {
						ctx->PSSetShaderResources(slot, 1, &originalSRV);
					}
					break;
				}
			}
			boundSRVs[slot]->Release();
		}
		return observedMask;
	}

	void Upscaling::ExitFullExtentPass(ProxyPass a_pass, std::span<const std::uint32_t> a_copyOut)
	{
		if (!scaledTargetsOverridden) {
			return;
		}
		auto& a_rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* ctx = GetImmediateContext();
		const auto* targetIDs = GetRenderTargetIDs(a_rtMgr);

		PopFullExtentDepth();

		std::uint32_t observedMask = ObserveBoundProxySRVs(true);
		observedMask |= pendingObservedMask;
		pendingObservedMask = 0;

		const bool validPass = a_pass < ProxyPass::Count;
		if (validPass) {
			auto& profile = proxyPassProfiles[static_cast<std::size_t>(a_pass)];
			if (profile.narrowable) {
				const std::uint32_t missing = observedMask & profile.staticMask & ~activeCopyInMask;
				if (missing) {
					profile.observedMask |= missing;
					profile.stableFrames = 0;
					profile.fallback = true;
				}
				else {
					const std::uint32_t merged = profile.observedMask | observedMask;
					if (merged != profile.observedMask) {
						profile.observedMask = merged;
						profile.stableFrames = 0;
					}
					else if (profile.stableFrames < kProxyLearnFrames) {
						profile.stableFrames++;
					}
					if (!profile.learned && profile.stableFrames >= kProxyLearnFrames && profile.observedMask != 0) {
						profile.learned = true;
					}
				}

				if (profile.learned) {
					profile.copyInMask = profile.observedMask & profile.staticMask;
				}
			}
		}

		for (std::uint32_t i = 0; i < kProxyTargetMetaCount; ++i) {
			a_rtMgr.renderTargetDataArray[i] = savedRenderTargetMeta[i];
		}

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (rendererData && targetIDs) {
			for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
				const std::uint32_t slot = targetIDs[kProxyTargets[i]];
				if (slot >= rendererData->renderTargets.size()) {
					continue;
				}
				if (ctx && std::ranges::find(a_copyOut, kProxyTargets[i]) != a_copyOut.end()) {
					auto* proxyTexture = reinterpret_cast<ID3D11Texture2D*>(proxyScaledTargets[i].texture);
					auto* originalTexture = reinterpret_cast<ID3D11Texture2D*>(savedScaledTargets[i].texture);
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
				rendererData->renderTargets[slot] = savedScaledTargets[i];
			}
		}

		SetGlobalDynamicRatio(a_rtMgr, scaledTargetWidthRatio, scaledTargetHeightRatio);
		GetSetUseDynViewportAsDefault()(&a_rtMgr, savedUseDynViewportAsDefault);
		GetSetCurrentViewportDefault()(&a_rtMgr);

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
		activeProxyPass = ProxyPass::Count;
		activeCopyInMask = 0;
	}

	void Upscaling::AbortFullExtentPass()
	{
		if (!scaledTargetsOverridden) {
			return;
		}
		sslrPassOpen = false;
		compositePassOpen = false;
		ExitFullExtentPass(activeProxyPass, std::span<const std::uint32_t>{});
		PopUnitScreenTriangle();
	}
}

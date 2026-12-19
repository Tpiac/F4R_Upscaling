#include "PCH.hpp"
#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"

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
		if (hbaoActive) {
			return false;
		}
		if (scaledTargetsOverridden) {
			return false;
		}
		RefreshHBAOCache();
		if (!hbaoCacheValid) {
			return false;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (!rendererData || !ctx) {
			return false;
		}
		for (std::uint32_t k = 0; k < detail::kScaledTargetCount; k++) {
			std::uint32_t idx = detail::kScaledTargets[k];
			if (idx >= rendererData->renderTargets.size()) {
				continue;
			}
			auto* liveTex = reinterpret_cast<ID3D11Texture2D*>(rendererData->renderTargets[idx].texture);
			if (!liveTex) {
				continue;
			}
			D3D11_TEXTURE2D_DESC liveDesc{};
			liveTex->GetDesc(&liveDesc);
			const auto& fullDesc = hbaoFullDesc[idx];
			if (liveDesc.Width != fullDesc.Width || liveDesc.Height != fullDesc.Height || liveDesc.Format != fullDesc.Format || liveDesc.SampleDesc.Count != fullDesc.SampleDesc.Count || liveDesc.SampleDesc.Quality != fullDesc.SampleDesc.Quality) {
				ReleaseHBAOCache();
				RefreshHBAOCache();
				if (!hbaoCacheValid) {
					return false;
				}
				break;
			}
		}
		for (std::uint32_t k = 0; k < detail::kScaledTargetCount; k++) {
			std::uint32_t idx = detail::kScaledTargets[k];
			if (idx >= rendererData->renderTargets.size()) {
				continue;
			}
			if (!hbaoTargets[idx] || !hbaoTargets[idx]->resource) {
				continue;
			}
			auto& live = rendererData->renderTargets[idx];
			hbaoBackedUp[idx].texture = reinterpret_cast<ID3D11Texture2D*>(live.texture);
			hbaoBackedUp[idx].copyTexture = reinterpret_cast<ID3D11Texture2D*>(live.copyTexture);
			hbaoBackedUp[idx].rtView = reinterpret_cast<ID3D11RenderTargetView*>(live.rtView);
			hbaoBackedUp[idx].srView = reinterpret_cast<ID3D11ShaderResourceView*>(live.srView);
			hbaoBackedUp[idx].copySRView = reinterpret_cast<ID3D11ShaderResourceView*>(live.copySRView);
			hbaoBackedUp[idx].uaView = reinterpret_cast<ID3D11UnorderedAccessView*>(live.uaView);
			live.texture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(hbaoTargets[idx]->resource);
			live.copyTexture = nullptr;
			live.rtView = reinterpret_cast<REX::W32::ID3D11RenderTargetView*>(hbaoTargets[idx]->rtv);
			live.srView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(hbaoTargets[idx]->srv);
			live.copySRView = nullptr;
			live.uaView = reinterpret_cast<REX::W32::ID3D11UnorderedAccessView*>(hbaoTargets[idx]->uav);
			hbaoMapped[idx] = true;
			if (idx == HBAOPlatformSlot::kGbufferNormal && hbaoBackedUp[idx].texture) {
				D3D11_TEXTURE2D_DESC lowDesc{};
				hbaoTargets[idx]->resource->GetDesc(&lowDesc);
				D3D11_BOX seedBox{};
				seedBox.left = 0;
				seedBox.top = 0;
				seedBox.front = 0;
				seedBox.right = lowDesc.Width;
				seedBox.bottom = lowDesc.Height;
				seedBox.back = 1;
				ctx->CopySubresourceRegion(hbaoTargets[idx]->resource, 0, 0, 0, 0, hbaoBackedUp[idx].texture, 0, &seedBox);
			}
		}
		ID3D11ShaderResourceView* boundPS[kProxySRVSlotCount]{};
		ctx->PSGetShaderResources(0, kProxySRVSlotCount, boundPS);
		for (std::uint32_t slot = 0; slot < kProxySRVSlotCount; slot++) {
			auto* current = boundPS[slot];
			if (!current) {
				continue;
			}
			for (std::uint32_t k = 0; k < detail::kScaledTargetCount; k++) {
				std::uint32_t idx = detail::kScaledTargets[k];
				if (idx >= rendererData->renderTargets.size()) {
					continue;
				}
				auto* lowSRV = hbaoTargets[idx] ? hbaoTargets[idx]->srv : nullptr;
				auto* fullSRV = hbaoMapped[idx] ? hbaoBackedUp[idx].srView : nullptr;
				if (fullSRV && lowSRV && current == fullSRV) {
					ctx->PSSetShaderResources(slot, 1, &lowSRV);
					break;
				}
			}
			current->Release();
		}
		savedPassResolution.widthScale = GetDynamicWidthRatio(rtMgr);
		savedPassResolution.heightScale = GetDynamicHeightRatio(rtMgr);
		savedPassResolution.active = IsDynamicResolutionActivated(rtMgr);
		savedPassResolution.viewportDefault = IsDynamicViewportDefault(rtMgr);
		ApplyScaledTargetMetadata(true);
		DropDynamicResolutionToFullExtent(rtMgr);
		SetDynamicViewportDefault(rtMgr, false);
		StageExtentDepth();
		hbaoActive = true;
		return true;
	}

	void Upscaling::RestoreHBAOState()
	{
		if (!hbaoActive) {
			return;
		}
		hbaoActive = false;
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (ctx && rendererData) {
			ID3D11ShaderResourceView* boundPS[kProxySRVSlotCount]{};
			ctx->PSGetShaderResources(0, kProxySRVSlotCount, boundPS);
			for (std::uint32_t slot = 0; slot < kProxySRVSlotCount; slot++) {
				auto* current = boundPS[slot];
				if (!current) {
					continue;
				}
				for (std::uint32_t k = 0; k < detail::kScaledTargetCount; k++) {
					std::uint32_t idx = detail::kScaledTargets[k];
					if (idx >= rendererData->renderTargets.size()) {
						continue;
					}
					auto* lowSRV = (hbaoMapped[idx] && hbaoTargets[idx]) ? hbaoTargets[idx]->srv : nullptr;
					auto* fullSRV = hbaoMapped[idx] ? hbaoBackedUp[idx].srView : nullptr;
					if (lowSRV && fullSRV && current == lowSRV) {
						ctx->PSSetShaderResources(slot, 1, &fullSRV);
						break;
					}
				}
				current->Release();
			}
		}
		if (rendererData) {
			for (std::uint32_t k = 0; k < detail::kScaledTargetCount; k++) {
				std::uint32_t idx = detail::kScaledTargets[k];
				if (idx < rendererData->renderTargets.size() && hbaoMapped[idx]) {
					auto& live = rendererData->renderTargets[idx];
					live.texture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(hbaoBackedUp[idx].texture);
					live.copyTexture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(hbaoBackedUp[idx].copyTexture);
					live.rtView = reinterpret_cast<REX::W32::ID3D11RenderTargetView*>(hbaoBackedUp[idx].rtView);
					live.srView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(hbaoBackedUp[idx].srView);
					live.copySRView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(hbaoBackedUp[idx].copySRView);
					live.uaView = reinterpret_cast<REX::W32::ID3D11UnorderedAccessView*>(hbaoBackedUp[idx].uaView);
					hbaoMapped[idx] = false;
				}
				hbaoBackedUp[idx] = HBAOSlot{};
			}
		}
		RestoreFullRenderTargetMetadata();
		UnstageExtentDepth();
		rtMgr.SetDynamicResolutionState(savedPassResolution.widthScale, savedPassResolution.heightScale, savedPassResolution.active);
		SetDynamicViewportDefault(rtMgr, savedPassResolution.viewportDefault);
	}

	void Upscaling::ExitHBAO()
	{
		if (!hbaoActive) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (rendererData && ctx) {
			std::uint32_t idx = HBAOPlatformSlot::kSSAOFinal;
			if (idx < kScaledTargetSpan && hbaoMapped[idx] && hbaoTargets[idx] && hbaoTargets[idx]->resource && hbaoBackedUp[idx].texture) {
				D3D11_TEXTURE2D_DESC lowDesc{};
				hbaoTargets[idx]->resource->GetDesc(&lowDesc);
				D3D11_BOX resultBox{};
				resultBox.left = 0;
				resultBox.top = 0;
				resultBox.front = 0;
				resultBox.right = lowDesc.Width;
				resultBox.bottom = lowDesc.Height;
				resultBox.back = 1;
				ctx->CopySubresourceRegion(hbaoBackedUp[idx].texture, 0, 0, 0, 0, hbaoTargets[idx]->resource, 0, &resultBox);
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
		if (hbaoCacheValid && widthRatio == hbaoCachedWidthRatio && heightRatio == hbaoCachedHeightRatio) {
			return;
		}
		ReleaseHBAOCache();
		auto* device = GetRenderer();
		if (!device) {
			return;
		}
		for (std::uint32_t k = 0; k < detail::kScaledTargetCount; k++) {
			std::uint32_t idx = detail::kScaledTargets[k];
			if (idx >= rendererData->renderTargets.size()) {
				continue;
			}
			auto* liveTex = reinterpret_cast<ID3D11Texture2D*>(rendererData->renderTargets[idx].texture);
			if (!liveTex) {
				continue;
			}
			D3D11_TEXTURE2D_DESC liveDesc{};
			liveTex->GetDesc(&liveDesc);
			std::uint32_t lowWidth = static_cast<std::uint32_t>(static_cast<float>(liveDesc.Width) * widthRatio);
			std::uint32_t lowHeight = static_cast<std::uint32_t>(static_cast<float>(liveDesc.Height) * heightRatio);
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
			if (FAILED(device->CreateTexture2D(&lowDesc, nullptr, &slot->resource))) {
				F4R_Upscaling::g_logger->LogError("CreateTexture2D(hbaoTarget {}) failed", idx);
				ReleaseHBAOCache();
				return;
			}
			auto& live = rendererData->renderTargets[idx];
			if (live.rtView) {
				D3D11_RENDER_TARGET_VIEW_DESC rtDesc{};
				reinterpret_cast<ID3D11RenderTargetView*>(live.rtView)->GetDesc(&rtDesc);
				if (FAILED(device->CreateRenderTargetView(slot->resource, &rtDesc, &slot->rtv))) {
					F4R_Upscaling::g_logger->LogError("CreateRenderTargetView(hbaoTarget {}) failed", idx);
					ReleaseHBAOCache();
					return;
				}
			}
			if (live.srView) {
				D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
				reinterpret_cast<ID3D11ShaderResourceView*>(live.srView)->GetDesc(&srvDesc);
				if (srvDesc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D) {
					srvDesc.Texture2D.MostDetailedMip = 0;
					srvDesc.Texture2D.MipLevels = 1;
				}
				if (FAILED(device->CreateShaderResourceView(slot->resource, &srvDesc, &slot->srv))) {
					F4R_Upscaling::g_logger->LogError("CreateShaderResourceView(hbaoTarget {}) failed", idx);
					ReleaseHBAOCache();
					return;
				}
			}
			if (live.uaView) {
				D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
				reinterpret_cast<ID3D11UnorderedAccessView*>(live.uaView)->GetDesc(&uavDesc);
				if (FAILED(device->CreateUnorderedAccessView(slot->resource, &uavDesc, &slot->uav))) {
					F4R_Upscaling::g_logger->LogError("CreateUnorderedAccessView(hbaoTarget {}) failed", idx);
					ReleaseHBAOCache();
					return;
				}
			}
			hbaoFullDesc[idx] = liveDesc;
			hbaoTargets[idx] = std::move(slot);
		}
		hbaoCachedWidthRatio = widthRatio;
		hbaoCachedHeightRatio = heightRatio;
		hbaoCacheValid = true;
	}

	void Upscaling::ReleaseHBAOCache()
	{
		RestoreHBAOState();
		for (std::uint32_t i = 0; i < kScaledTargetSpan; i++) {
			hbaoTargets[i].reset();
			hbaoBackedUp[i] = HBAOSlot{};
			hbaoMapped[i] = false;
			hbaoFullDesc[i] = D3D11_TEXTURE2D_DESC{};
		}
		hbaoCacheValid = false;
		hbaoCachedWidthRatio = 0.0f;
		hbaoCachedHeightRatio = 0.0f;
	}
}

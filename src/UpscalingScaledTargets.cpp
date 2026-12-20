#include "PCH.hpp"
#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"

namespace F4R_Upscaling
{
	void Upscaling::ReleaseScaledTargets()
	{
		sslrPassOpen = false;
		compositePassOpen = false;
		UnstageExtentDepth();
		PopUnitScreenTriangle();
		ReleasePooledSSLRProxy();
		ReleasePooledSSLRTexture();
		if (scaledTargetsOverridden) {
			CancelExtentPhase();
		}
		bool hasSavedPassTargets = false;
		for (std::uint32_t i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
			if (savedPassRTVs[i]) {
				hasSavedPassTargets = true;
				break;
			}
		}
		if (!hasSavedPassTargets && savedPassDSV) {
			hasSavedPassTargets = true;
		}
		if (hasSavedPassTargets) {
			if (auto* ctxRelease = GetImmediateContext()) {
				ctxRelease->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedPassRTVs, savedPassDSV);
			}
		}
		for (std::uint32_t i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
			SafeRelease(savedPassRTVs[i]);
			savedPassRTVs[i] = nullptr;
		}
		SafeRelease(savedPassDSV);
		savedPassDSV = nullptr;
		ReleaseProxyTargets();
		scaledTargetsValid = false;
		scaledTargetWidthRatio = 0.0f;
		scaledTargetHeightRatio = 0.0f;
		scaledTargetScreenWidth = 0;
		scaledTargetScreenHeight = 0;
		fullExtentDepthTexture.reset();
	}

	void Upscaling::ReleaseProxyTargets()
	{
		for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
			auto& proxy = scaledProxies[i];
			if (proxy.uaView) {
				reinterpret_cast<ID3D11UnorderedAccessView*>(proxy.uaView)->Release();
			}
			if (proxy.srView) {
				reinterpret_cast<ID3D11ShaderResourceView*>(proxy.srView)->Release();
			}
			if (proxy.rtView) {
				reinterpret_cast<ID3D11RenderTargetView*>(proxy.rtView)->Release();
			}
			if (proxy.texture) {
				reinterpret_cast<ID3D11Texture2D*>(proxy.texture)->Release();
			}
			proxy = {};
			fullScaledTargets[i] = {};
		}
	}

	void Upscaling::RebuildScaledProxies(float a_widthRatio, float a_heightRatio)
	{
		if (a_widthRatio == priorScaledWidthRatio && a_heightRatio == priorScaledHeightRatio && scaledTargetsValid) {
			return;
		}
		if (scaledTargetsOverridden) {
			CancelExtentPhase();
		}
		priorScaledWidthRatio = a_widthRatio;
		priorScaledHeightRatio = a_heightRatio;

		if (IsFullExtentScale(a_widthRatio) && IsFullExtentScale(a_heightRatio)) {
			if (scaledTargetsValid) {
				ReleaseScaledTargets();
			}
			return;
		}

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto& state = *RE::BSGraphics::State::GetSingleton();
		auto* device = GetRenderer();
		auto* ctx = GetImmediateContext();
		if (!rendererData || !device) {
			return;
		}

		if (scaledTargetsValid && a_widthRatio == scaledTargetWidthRatio && a_heightRatio == scaledTargetHeightRatio && state.screenWidth == scaledTargetScreenWidth && state.screenHeight == scaledTargetScreenHeight) {
			return;
		}

		ReleaseScaledTargets();

		for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
			const std::uint32_t slot = ResolveRenderTargetID(kProxyTargets[i]);
			if (slot >= rendererData->renderTargets.size()) {
				ReleaseScaledTargets();
				return;
			}
			auto& original = rendererData->renderTargets[slot];
			if (!original.texture) {
				ReleaseScaledTargets();
				return;
			}

			D3D11_TEXTURE2D_DESC texDesc{};
			reinterpret_cast<ID3D11Texture2D*>(original.texture)->GetDesc(&texDesc);
			texDesc.Width = ScaledExtent(texDesc.Width, a_widthRatio);
			texDesc.Height = ScaledExtent(texDesc.Height, a_heightRatio);
			if (texDesc.Width < 1 || texDesc.Height < 1) {
				ReleaseScaledTargets();
				return;
			}

			D3D11_RENDER_TARGET_VIEW_DESC rtViewDesc{};
			if (original.rtView) {
				reinterpret_cast<ID3D11RenderTargetView*>(original.rtView)->GetDesc(&rtViewDesc);
			}
			D3D11_SHADER_RESOURCE_VIEW_DESC srViewDesc{};
			if (original.srView) {
				reinterpret_cast<ID3D11ShaderResourceView*>(original.srView)->GetDesc(&srViewDesc);
			}
			D3D11_UNORDERED_ACCESS_VIEW_DESC uaViewDesc{};
			if (original.uaView) {
				reinterpret_cast<ID3D11UnorderedAccessView*>(original.uaView)->GetDesc(&uaViewDesc);
			}

			auto& proxy = scaledProxies[i];
			auto& saved = fullScaledTargets[i];
			saved = original;
			proxy = {};
			proxy.copyTexture = original.copyTexture;
			proxy.copySRView = original.copySRView;

			if (FAILED(device->CreateTexture2D(&texDesc, nullptr, reinterpret_cast<ID3D11Texture2D**>(&proxy.texture)))) {
				ReleaseScaledTargets();
				return;
			}
			auto* proxyTexture = reinterpret_cast<ID3D11Texture2D*>(proxy.texture);
			if (original.rtView &&
				FAILED(device->CreateRenderTargetView(proxyTexture, &rtViewDesc,
					reinterpret_cast<ID3D11RenderTargetView**>(&proxy.rtView)))) {
				ReleaseScaledTargets();
				return;
			}
			if (original.srView &&
				FAILED(device->CreateShaderResourceView(proxyTexture, &srViewDesc,
					reinterpret_cast<ID3D11ShaderResourceView**>(&proxy.srView)))) {
				ReleaseScaledTargets();
				return;
			}
			if (original.uaView &&
				FAILED(device->CreateUnorderedAccessView(proxyTexture, &uaViewDesc,
					reinterpret_cast<ID3D11UnorderedAccessView**>(&proxy.uaView)))) {
				ReleaseScaledTargets();
				return;
			}
		}

		scaledTargetWidthRatio = a_widthRatio;
		scaledTargetHeightRatio = a_heightRatio;
		scaledTargetScreenWidth = state.screenWidth;
		scaledTargetScreenHeight = state.screenHeight;
		scaledTargetsValid = true;

		if (ctx) {
			const std::uint32_t slot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kMain);
			if (slot < rendererData->renderTargets.size()) {
				auto* rtv = reinterpret_cast<ID3D11RenderTargetView*>(rendererData->renderTargets[slot].rtView);
				if (rtv) {
					ctx->ClearRenderTargetView(rtv, kClearZero.data());
				}
			}
		}
	}
}

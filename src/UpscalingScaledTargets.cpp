#include "PCH.hpp"
#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"

namespace F4R_Upscaling
{
	void Upscaling::ReleaseScaledTargets()
	{
		sslrPassOpen = false;
		compositePassOpen = false;
		PopFullExtentDepth();
		PopUnitScreenTriangle();
		ReleasePooledSSLRProxy();
		ReleasePooledSSLRTexture();
		if (scaledTargetsOverridden) {
			auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
			auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
			const auto* targetIDs = GetRenderTargetIDs(rtMgr);
			if (rendererData && targetIDs) {
				for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
					const std::uint32_t slot = targetIDs[kProxyTargets[i]];
					if (slot >= rendererData->renderTargets.size()) {
						continue;
					}
					auto* proxyTexture = reinterpret_cast<ID3D11Texture2D*>(proxyScaledTargets[i].texture);
					auto& live = rendererData->renderTargets[slot];
					if (proxyTexture &&
						live.texture == reinterpret_cast<REX::W32::ID3D11Texture2D*>(proxyTexture) &&
						savedScaledTargets[i].texture) {
						live = savedScaledTargets[i];
					}
				}
				for (std::uint32_t i = 0; i < kProxyTargetMetaCount; ++i) {
					rtMgr.renderTargetDataArray[i] = savedRenderTargetMeta[i];
				}
				GetSetUseDynViewportAsDefault()(&rtMgr, savedUseDynViewportAsDefault);
			}
			scaledTargetsOverridden = false;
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
		depthOverrideTexture.reset();
	}

	void Upscaling::ReleaseProxyTargets()
	{
		for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
			auto& proxy = proxyScaledTargets[i];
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
			savedScaledTargets[i] = {};
		}
	}

	void Upscaling::UpdateScaledTargets(float a_widthRatio, float a_heightRatio)
	{
		if (a_widthRatio >= 0.999f && a_heightRatio >= 0.999f) {
			if (scaledTargetsValid || scaledTargetsOverridden) {
				ReleaseScaledTargets();
			}
			return;
		}

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto& state = *RE::BSGraphics::State::GetSingleton();
		auto* device = GetRenderer();
		auto* ctx = GetImmediateContext();
		const auto* targetIDs = GetRenderTargetIDs(rtMgr);
		if (!rendererData || !device || !targetIDs) {
			return;
		}

		if (scaledTargetsValid && a_widthRatio == scaledTargetWidthRatio && a_heightRatio == scaledTargetHeightRatio && state.screenWidth == scaledTargetScreenWidth && state.screenHeight == scaledTargetScreenHeight) {
			return;
		}

		ReleaseScaledTargets();

		for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
			const std::uint32_t slot = targetIDs[kProxyTargets[i]];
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
			texDesc.Width = static_cast<std::uint32_t>(static_cast<float>(texDesc.Width) * a_widthRatio);
			texDesc.Height = static_cast<std::uint32_t>(static_cast<float>(texDesc.Height) * a_heightRatio);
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

			auto& proxy = proxyScaledTargets[i];
			auto& saved = savedScaledTargets[i];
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
			static const std::array<float, 4> kClearZero = { 0.0f, 0.0f, 0.0f, 0.0f };
			const std::uint32_t slot = targetIDs[LogicalRenderTarget::kMain];
			if (slot < rendererData->renderTargets.size()) {
				auto* rtv = reinterpret_cast<ID3D11RenderTargetView*>(rendererData->renderTargets[slot].rtView);
				if (rtv) {
					ctx->ClearRenderTargetView(rtv, kClearZero.data());
				}
			}
		}
	}
}

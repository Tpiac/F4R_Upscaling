#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/D3DResources.hpp"

namespace F4R_Upscaling
{
	void Upscaling::ReleaseScaledTargets()
	{
		SSLR.passOpen = false;
		compositePassOpen = false;
		depthStaging.Unstage();
		triangle.PopUnitScreenTriangle();
		SSLR.Release();
		SSLR.ReleaseTexture();
		extent.Release(*this);
		depthStaging.ReleaseTexture();
	}

	void Upscaling::ExtentOverride::Release(Upscaling& a_owner)
	{
		if (overridden) {
			Close(a_owner, {});
		}
		bool hasSavedPassTargets = false;
		for (std::uint32_t i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
			if (savedRTVs[i]) {
				hasSavedPassTargets = true;
				break;
			}
		}
		if (!hasSavedPassTargets && savedDSV) {
			hasSavedPassTargets = true;
		}
		if (hasSavedPassTargets) {
			if (auto* ctxRelease = GetImmediateContext()) {
				ctxRelease->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedRTVs, savedDSV);
			}
		}
		for (std::uint32_t i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
			SafeRelease(savedRTVs[i]);
			savedRTVs[i] = nullptr;
		}
		SafeRelease(savedDSV);
		savedDSV = nullptr;
		ReleaseProxyTargets();
		valid = false;
		widthRatio = 0.0f;
		heightRatio = 0.0f;
		screenWidth = 0;
		screenHeight = 0;
	}

	void Upscaling::ExtentOverride::ReleaseProxyTargets()
	{
		for (std::uint32_t i = 0; i < ExtentOverride::kProxyTargetCount; ++i) {
			auto& proxy = proxies[i];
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
			fullTargets[i] = {};
		}
	}

	void Upscaling::RebuildScaledProxies(float a_widthRatio, float a_heightRatio)
	{
		auto& state = *RE::BSGraphics::State::GetSingleton();
		if (extent.valid &&
			a_widthRatio == extent.widthRatio && a_heightRatio == extent.heightRatio &&
			state.screenWidth == extent.screenWidth && state.screenHeight == extent.screenHeight) {
			auto* rendererDataEarly = RE::BSGraphics::RendererData::GetSingleton();
			bool complete = rendererDataEarly != nullptr;
			for (std::uint32_t i = 0; complete && i < ExtentOverride::kProxyTargetCount; ++i) {
				const std::uint32_t slot = ResolveRenderTargetID(ExtentOverride::kProxyTargets[i]);
				if (slot < rendererDataEarly->renderTargets.size() && !extent.proxies[i].texture) {
					complete = false;
				}
			}
			if (complete) {
				return;
			}
		}
		if (extent.overridden) {
			CancelExtentPhase();
		}

		if (IsFullExtentScale(a_widthRatio) && IsFullExtentScale(a_heightRatio)) {
			if (extent.valid) {
				ReleaseScaledTargets();
			}
			return;
		}

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* device = GetRenderer();
		auto* ctx = GetImmediateContext();
		if (!rendererData || !device) {
			return;
		}

		ReleaseScaledTargets();

		for (std::uint32_t i = 0; i < ExtentOverride::kProxyTargetCount; ++i) {
			const std::uint32_t slot = ResolveRenderTargetID(ExtentOverride::kProxyTargets[i]);
			if (slot >= rendererData->renderTargets.size()) {
				continue;
			}
			auto& original = rendererData->renderTargets[slot];
			if (!original.texture) {
				continue;
			}

			D3D11_TEXTURE2D_DESC texDesc{};
			reinterpret_cast<ID3D11Texture2D*>(original.texture)->GetDesc(&texDesc);
			texDesc.Width = ScaledExtent(texDesc.Width, a_widthRatio);
			texDesc.Height = ScaledExtent(texDesc.Height, a_heightRatio);
			if (texDesc.Width < 1 || texDesc.Height < 1) {
				continue;
			}

			auto& proxy = extent.proxies[i];
			auto& saved = extent.fullTargets[i];
			saved = original;
			proxy = {};
			proxy.copyTexture = original.copyTexture;
			proxy.copySRView = original.copySRView;

			if (!detail::CreateScaledProxyTexture(device, texDesc,
					reinterpret_cast<ID3D11RenderTargetView*>(original.rtView),
					reinterpret_cast<ID3D11ShaderResourceView*>(original.srView),
					reinterpret_cast<ID3D11UnorderedAccessView*>(original.uaView),
					reinterpret_cast<ID3D11Texture2D*&>(proxy.texture),
					reinterpret_cast<ID3D11RenderTargetView*&>(proxy.rtView),
					reinterpret_cast<ID3D11ShaderResourceView*&>(proxy.srView),
					reinterpret_cast<ID3D11UnorderedAccessView*&>(proxy.uaView),
					nullptr,
					false)) {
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
				saved = {};
				continue;
			}
		}

		extent.widthRatio = a_widthRatio;
		extent.heightRatio = a_heightRatio;
		extent.screenWidth = state.screenWidth;
		extent.screenHeight = state.screenHeight;
		extent.valid = true;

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

#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/D3DResources.hpp"

#include "Shaders/MVFix.hpp"
#include "Shaders/RCAS.hpp"
#include "Providers/UpscalingProvider.hpp"
#if F4R_HAS_XESS
#include "Providers/XeSS.hpp"
#endif

namespace F4R_Upscaling
{
	void Upscaling::ProviderSession::EnsureSharpen(
		Upscaling& a_owner,
		ID3D11Device* a_device,
		std::uint32_t a_width,
		std::uint32_t a_height,
		DXGI_FORMAT a_textureFormat,
		DXGI_FORMAT a_srvFormat)
	{
		if (!a_device || a_owner.settings.sharpness <= 0.0f) {
			return;
		}
		if (a_owner.settings.method != Method::DLSS && a_owner.settings.method != Method::XeSS) {
			return;
		}
		if (!RCASCB) {
			RCASCB = detail::CreateConstantBuffer(a_device, "RCASCB", sizeof(detail::RCASConstants));
		}
		if (!RCASShader) {
			RCASShader = detail::CreateComputeShaderFromBytecode(kRCAS, kRCASSize, a_device);
		}
		if (!sharpenTexture) {
			sharpenTexture = detail::CreateSharpenTexture(a_device, a_width, a_height, a_textureFormat, a_srvFormat);
		}
	}

	void Upscaling::ProviderSession::EnsureMotionVectorFix(ID3D11Device* a_device)
	{
		if (!a_device) {
			return;
		}
		if (!MVFixShader) {
			MVFixShader = detail::CreateComputeShaderFromBytecode(kMVFix, kMVFixSize, a_device);
		}
	}

	void Upscaling::ProviderSession::Ensure(Upscaling& a_owner)
	{
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto& state = *RE::BSGraphics::State::GetSingleton();

		auto* device = GetRenderer();
		if (!device) {
			return;
		}

		DXGI_FORMAT backBufferFormat = DXGI_FORMAT_R16G16B16A16_TYPELESS;
		DXGI_FORMAT typedFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
		auto* bbSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kFrameBuffer)].srView);
		if (bbSRV) {
			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
			bbSRV->GetDesc(&srvDesc);
			if (srvDesc.Format != DXGI_FORMAT_UNKNOWN) {
				typedFormat = srvDesc.Format;
			}

			ID3D11Resource* bbRes = nullptr;
			bbSRV->GetResource(&bbRes);
			if (bbRes) {
				D3D11_RESOURCE_DIMENSION dim;
				bbRes->GetType(&dim);
				if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
					D3D11_TEXTURE2D_DESC texDesc;
					static_cast<ID3D11Texture2D*>(bbRes)->GetDesc(&texDesc);
					backBufferFormat = texDesc.Format;
				}
				bbRes->Release();
			}
		}

		std::uint32_t chainWidth = state.screenWidth;
		std::uint32_t chainHeight = state.screenHeight;
		DXGI_FORMAT chainFormat = backBufferFormat;
		DXGI_FORMAT chainTypedFormat = typedFormat;
		{
			auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
			const std::uint32_t mainSlot = rtMgr.GetRenderTargetPlatformID(static_cast<std::size_t>(RE::BSGraphics::RenderTargetID::kMain));
			if (mainSlot < rendererData->renderTargets.size()) {
				auto* mainTexture = reinterpret_cast<ID3D11Texture2D*>(rendererData->renderTargets[mainSlot].texture);
				if (mainTexture) {
					D3D11_TEXTURE2D_DESC mainDesc{};
					mainTexture->GetDesc(&mainDesc);
					if (mainDesc.Width >= 1 && mainDesc.Height >= 1) {
						chainWidth = mainDesc.Width;
						chainHeight = mainDesc.Height;
						chainFormat = mainDesc.Format;
						chainTypedFormat = mainDesc.Format;
						if (auto* mainSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[mainSlot].srView)) {
							D3D11_SHADER_RESOURCE_VIEW_DESC mainSRVDesc{};
							mainSRV->GetDesc(&mainSRVDesc);
							if (mainSRVDesc.Format != DXGI_FORMAT_UNKNOWN) {
								chainTypedFormat = mainSRVDesc.Format;
							}
						}
					}
				}
			}
		}

		if (resourcesCreated) {
			const bool outputChanged = cachedWidth != state.screenWidth ||
									   cachedHeight != state.screenHeight ||
									   cachedFormat != backBufferFormat;

			if (!outputChanged && cachedMethod == a_owner.settings.method) {
				EnsureSharpen(a_owner, device, chainWidth, chainHeight, chainFormat, chainTypedFormat);
				a_owner.EnsureSeamResources(device, chainWidth, chainHeight, chainFormat, chainTypedFormat);
				return;
			}
			active.reset();
#if F4R_HAS_XESS
			{
				auto& XeSS = F4R_Upscaling::XeSS::GetSingleton();
				XeSS.disabled = false;
				if (outputChanged) {
					XeSS.DestroyContext();
				}
			}
#endif
			a_owner.triangle.ReleaseHeldChainTriangle();
			a_owner.ReleaseSeamResources();
			SafeRelease(RCASCB);
			SafeRelease(MVFixShader);
			SafeRelease(RCASShader);
			a_owner.depthStaging.ReleaseShaders();
			resourcesCreated = false;
		}

		const auto method = a_owner.settings.method;

		QualityMode effectiveQuality = a_owner.settings.qualityMode;
#if F4R_HAS_XESS
		auto& XeSS = F4R_Upscaling::XeSS::GetSingleton();
		if (method == Method::XeSS) {
			if (XeSS.disabled) {
				return;
			}
			if (g_enbLoaded && effectiveQuality != QualityMode::Native) {
				effectiveQuality = QualityMode::Native;
				F4R_Upscaling::g_logger->LogInformation("ENB forces Native for XeSS");
			}
		}
#endif

#if F4R_HAS_DLSS
		const bool madeProvider = !active;
#endif
		if (!active) {
			active = CreateUpscalingProvider(method);
		}

		ProviderConfig cfg;
		cfg.quality = effectiveQuality;
		cfg.chainWidth = chainWidth;
		cfg.chainHeight = chainHeight;
		cfg.chainFormat = chainFormat;
		cfg.chainTypedFormat = chainTypedFormat;
		cfg.outputWidth = state.screenWidth;
		cfg.outputHeight = state.screenHeight;
		cfg.outputFormat = backBufferFormat;

		const bool ensured = active && active->EnsureResources(device, cfg);

#if F4R_HAS_DLSS
		if (method == Method::DLSS) {
			if (!ensured) {
				active.reset();
				return;
			}
			if (madeProvider && g_enbLoaded && a_owner.settings.qualityMode != QualityMode::Native) {
				F4R_Upscaling::g_logger->LogInformation("ENB forces Native for DLSS");
			}
		}
#endif
#if F4R_HAS_FSR3
		if (method == Method::FSR3) {
			if (!ensured) {
				F4R_Upscaling::g_logger->LogError("ProviderSession::Ensure: FSR3 provider unavailable");
				active.reset();
			}
			else if (g_enbLoaded && a_owner.settings.qualityMode != QualityMode::Native) {
				F4R_Upscaling::g_logger->LogInformation("ENB forces Native for FSR3");
			}
		}
#endif
#if F4R_HAS_XESS
		if (method == Method::XeSS && !ensured) {
			auto& rtMgrFb = *RE::BSGraphics::RenderTargetManager::GetSingleton();
			XeSS.disabled = true;
			XeSS.DestroyContext();
			XeSS.TeardownD3D12();
			active.reset();
			a_owner.upsclEnabled = false;
			a_owner.currentScale = 1.0f;
			DropDynamicResolutionToFullExtent(rtMgrFb);
			rtMgrFb.SetCurrentViewportForceToRenderTargetDimensions();
			a_owner.runOutcome.RequestResetHistory();
			return;
		}
#endif
		if (method == Method::DLSS || method == Method::FSR3 || method == Method::XeSS) {
			EnsureSharpen(a_owner, device, chainWidth, chainHeight, chainFormat, chainTypedFormat);
			a_owner.EnsureSeamResources(device, chainWidth, chainHeight, chainFormat, chainTypedFormat);
		}

		resourcesCreated = true;
		cachedWidth = state.screenWidth;
		cachedHeight = state.screenHeight;
		cachedFormat = backBufferFormat;
		cachedMethod = a_owner.settings.method;
		F4R_Upscaling::g_logger->LogInformation("Scene Color: {}", DxgiFormatName(chainTypedFormat));
		F4R_Upscaling::g_logger->LogInformation("Frame Buffer: {}", DxgiFormatName(backBufferFormat));
	}
}

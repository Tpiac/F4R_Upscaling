#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/Device.hpp"

#include "Shaders/MVFix.hpp"
#include "Shaders/RCAS.hpp"
#include "Config.hpp"
#if F4R_HAS_STREAMLINE
#include "Providers/Streamline.hpp"
#endif
#if F4R_HAS_XESS
#include "Providers/XeSS.hpp"
#endif
#if F4R_HAS_FSR3
#include "Providers/FidelityFX.hpp"
#endif

namespace F4R_Upscaling
{
	void Upscaling::EnsureSharpenResources(
		ID3D11Device* a_device,
		std::uint32_t a_width,
		std::uint32_t a_height,
		DXGI_FORMAT a_textureFormat,
		DXGI_FORMAT a_srvFormat)
	{
		if (!a_device || settings.sharpness <= 0.0f) {
			return;
		}
		if (settings.method != Method::DLSS && settings.method != Method::XeSS) {
			return;
		}
		if (!rcasCB) {
			rcasCB = detail::CreateConstantBuffer(a_device, "rcasCB", sizeof(detail::RCASConstants));
		}
		if (!rcasShader) {
			rcasShader = detail::CreateComputeShaderFromBytecode(kRCAS, kRCASSize, a_device);
		}
		if (!seamSharpenTexture) {
			seamSharpenTexture = detail::CreateSharpenTexture(a_device, a_width, a_height, a_textureFormat, a_srvFormat);
		}
	}

	void Upscaling::EnsureMotionVectorFixResources(ID3D11Device* a_device)
	{
		if (!a_device) {
			return;
		}
		if (!mvFixShader) {
			mvFixShader = detail::CreateComputeShaderFromBytecode(kMVFix, kMVFixSize, a_device);
		}
	}

	void Upscaling::EnsureUpscalerResources()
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

			if (!outputChanged && cachedMethod == settings.method) {
				EnsureSharpenResources(device, chainWidth, chainHeight, chainFormat, chainTypedFormat);
				EnsureSeamResources(device, chainWidth, chainHeight, chainFormat, chainTypedFormat);
				return;
			}
			dlssOutputTexture.reset();
#if F4R_HAS_FSR3
			fsrOutputTexture.reset();
			fidelityFX.reset();
#endif
#if F4R_HAS_XESS
			xessOutputTexture.reset();
			{
				auto& xess = XeSS::GetSingleton();
				xess.disabled = false;
				if (outputChanged) {
					xess.DestroyContext();
				}
			}
#endif
			ReleaseHeldChainTriangle();
			ReleaseSeamResources();
			SafeRelease(rcasCB);
			SafeRelease(mvFixShader);
			SafeRelease(rcasShader);
			SafeRelease(fullExtentDepthShader);
			SafeRelease(linearDepthShader);
			SafeRelease(linearDepthCB);
			resourcesCreated = false;
		}

		const auto method = settings.method;

#if F4R_HAS_DLSS
		if (method == Method::DLSS && !dlssOutputTexture) {
			dlssOutputTexture = detail::CreateProviderOutputTexture(device, chainWidth, chainHeight, chainFormat, chainTypedFormat, "dlssOutputTexture");
			if (!dlssOutputTexture) {
				return;
			}
			if (g_enbLoaded && settings.qualityMode != QualityMode::Native) {
				F4R_Upscaling::g_logger->LogInformation("ENB forces Native for DLSS");
			}
		}
#endif

#if F4R_HAS_FSR3
		if (method == Method::FSR3) {
			if (!fsrOutputTexture) {
				fsrOutputTexture = detail::CreateProviderOutputTexture(device, chainWidth, chainHeight, chainFormat, chainTypedFormat, "fsrOutputTexture");
				if (!fsrOutputTexture) {
					return;
				}
			}
			fidelityFX = std::make_unique<FidelityFX>();
			if (!fidelityFX->CreateFSRResources(
					device,
					state.screenWidth, state.screenHeight,
					backBufferFormat)) {
				F4R_Upscaling::g_logger->LogError("EnsureUpscalerResources: CreateFSRResources failed");
				fidelityFX.reset();
			}
			else if (g_enbLoaded && settings.qualityMode != QualityMode::Native) {
				F4R_Upscaling::g_logger->LogInformation("ENB forces Native for FSR3");
			}
		}
#endif
#if F4R_HAS_XESS
		if (method == Method::XeSS) {
			auto* context = GetImmediateContext();
			auto& xess = XeSS::GetSingleton();
			auto& rtMgrFb = *RE::BSGraphics::RenderTargetManager::GetSingleton();
			auto fallbackNative = [&](const char* a_reason) {
				if (!xess.disabled) {
					F4R_Upscaling::g_logger->LogWarning("XeSS disabled: {} fallback to Native", a_reason);
					xess.disabled = true;
				}
				xess.DestroyContext();
				xess.TeardownD3D12();
				upsclEnabled = false;
				currentScale = 1.0f;
				DropDynamicResolutionToFullExtent(rtMgrFb);
				rtMgrFb.SetCurrentViewportForceToRenderTargetDimensions();
				resetHistory = true;
			};
			if (xess.disabled) {
				return;
			}
			if (!xess.loaded) {
				xess.Load();
			}
			if (!xess.loaded) {
				fallbackNative("libxess unavailable");
				return;
			}

			if (!xess.device) {
				if (!xess.CreateD3D12(device, context)) {
					F4R_Upscaling::g_logger->LogError("EnsureUpscalerResources: D3D12 interop failed");
					fallbackNative("D3D12 interop unavailable");
					return;
				}
			}

			std::uint32_t width = state.screenWidth;
			std::uint32_t height = state.screenHeight;

			if (!xessOutputTexture) {
				DXGI_FORMAT uavFormat = chainTypedFormat;
				if (uavFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
					uavFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
				}
				xessOutputTexture = std::make_unique<SharedTexture2D>();
				if (!xess.CreateSharedTexture(xessOutputTexture.get(), chainWidth, chainHeight, chainFormat, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, chainTypedFormat, uavFormat)) {
					F4R_Upscaling::g_logger->LogError("CreateSharedTexture(output) failed");
					xessOutputTexture.reset();
					fallbackNative("shared texture creation failed");
					return;
				}
			}

			QualityMode xessQualityMode = settings.qualityMode;
			if (g_enbLoaded && xessQualityMode != QualityMode::Native) {
				xessQualityMode = QualityMode::Native;
				F4R_Upscaling::g_logger->LogInformation("ENB forces Native for XeSS");
			}

			if (!xess.initialized) {
				if (!xess.CreateContext(width, height, xessQualityMode)) {
					fallbackNative("context creation failed");
					return;
				}
				cachedQuality = xessQualityMode;
			}
			else if (cachedQuality != xessQualityMode) {
				xess.DestroyContext();
				if (!xess.CreateContext(width, height, xessQualityMode)) {
					fallbackNative("context creation failed");
					return;
				}
				cachedQuality = xessQualityMode;
			}
		}
#endif
		if (method == Method::DLSS || method == Method::FSR3 || method == Method::XeSS) {
			EnsureSharpenResources(device, chainWidth, chainHeight, chainFormat, chainTypedFormat);
			EnsureSeamResources(device, chainWidth, chainHeight, chainFormat, chainTypedFormat);
		}

		resourcesCreated = true;
		cachedWidth = state.screenWidth;
		cachedHeight = state.screenHeight;
		cachedFormat = backBufferFormat;
		cachedMethod = settings.method;
		F4R_Upscaling::g_logger->LogInformation("Scene Color: {}", DxgiFormatName(chainTypedFormat));
		F4R_Upscaling::g_logger->LogInformation("Frame Buffer: {}", DxgiFormatName(backBufferFormat));
	}
}

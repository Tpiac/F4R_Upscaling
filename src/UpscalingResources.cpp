#include "PCH.hpp"
#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"

#include "Shaders/DepthCopy.hpp"
#include "Shaders/MVFix.hpp"
#include "Shaders/RCAS.hpp"
#include "Config.hpp"
#if F4R_HAS_STREAMLINE
#include "Streamline.hpp"
#endif
#if F4R_HAS_XESS
#include "XeSS.hpp"
#endif
#if F4R_HAS_FSR3
#include "FidelityFX.hpp"
#endif

namespace F4R_Upscaling
{
	void Upscaling::EnsureSharpenResources(
		ID3D11Device* a_device,
		std::uint32_t a_width,
		std::uint32_t a_height,
		DXGI_FORMAT a_backBufferFormat,
		DXGI_FORMAT a_srvFormat)
	{
		if (!a_device || settings.sharpness <= 0.0f) {
			return;
		}
		if (settings.method != Method::DLSS &&
			settings.method != Method::XeSS) {
			return;
		}
		if (!rcasCB) {
			rcasCB = detail::CreateConstantBuffer(a_device, "rcasCB", sizeof(detail::RCASConstants));
		}
		if (!rcasShader) {
			rcasShader = detail::CreateComputeShaderFromBytecode(kRCAS, kRCASSize, a_device);
		}
		if (!tempTexture) {
			tempTexture = detail::CreateSharpenTexture(a_device, a_width, a_height, a_backBufferFormat, a_srvFormat);
		}
	}

	void Upscaling::EnsureMotionVectorFixResources(ID3D11Device* a_device)
	{
		if (!a_device) {
			return;
		}
		if (settings.method != Method::DLSS &&
			settings.method != Method::XeSS) {
			return;
		}
		if (!mvFixCB) {
			mvFixCB = detail::CreateConstantBuffer(a_device, "mvFixCB", sizeof(detail::MotionVectorConstants));
		}
		if (!mvFixShader) {
			mvFixShader = detail::CreateComputeShaderFromBytecode(kMVFix, kMVFixSize, a_device);
		}
	}

	void Upscaling::CheckResources()
	{
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto& state = *RE::BSGraphics::State::GetSingleton();

		auto* device = GetRenderer();
		if (!device) {
			return;
		}

		DXGI_FORMAT backBufferFormat = DXGI_FORMAT_R16G16B16A16_TYPELESS;
		DXGI_FORMAT typedFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
		auto* bbSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[RenderTarget::kFrameBuffer].srView);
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

		if (resourcesCreated) {
			const bool outputChanged = cachedWidth != state.screenWidth ||
									   cachedHeight != state.screenHeight ||
									   cachedFormat != backBufferFormat;

			if (!outputChanged && cachedMethod == settings.method) {
				if (currentScale < 0.999f) {
					if (!flareDepthTexture || !flareDepthTexture->resource || !flareDepthShader || !flareDepthCB || !flareValid) {
						EnsureFlareResources(device, state.screenWidth, state.screenHeight);
					}
				}
				else if (flareValid) {
					flareValid = false;
				}
				EnsureSharpenResources(device, state.screenWidth, state.screenHeight, backBufferFormat, typedFormat);
				EnsureMotionVectorFixResources(device);
				return;
			}
			motionVectorTexture.reset();
			tempTexture.reset();
			workingTexture.reset();
			dlssOutputTexture.reset();
#if F4R_HAS_FSR3
			fidelityFX.reset();
#endif
#if F4R_HAS_XESS
			xessColorTexture.reset();
			xessMotionVectorTexture.reset();
			xessDepthTexture.reset();
			xessOutputTexture.reset();
			{
				auto& xess = XeSS::GetSingleton();
				xess.disabled = false;
				if (outputChanged) {
					xess.DestroyContext();
				}
			}
#endif
			SafeRelease(mvFixCB);
			SafeRelease(rcasCB);
			SafeRelease(mvFixShader);
			SafeRelease(rcasShader);
			SafeRelease(depthCopyShader);
			SafeRelease(depthOverrideShader);
			SafeRelease(linearDepthShader);
			SafeRelease(linearDepthCB);
			SafeRelease(flareDepthCB);
			SafeRelease(flareDepthShader);
			PopFlareDepth();
			flareDepthTexture.reset();
			SafeRelease(flareDepthCopySRV);
			SafeRelease(flareDepthCopyTexture);
			flareDepthCopyFormat = REX::W32::DXGI_FORMAT_UNKNOWN;
			flareDepthCopyWidth = 0;
			flareDepthCopyHeight = 0;
			flareValid = false;
			flareWidth = 0;
			flareHeight = 0;
			resourcesCreated = false;
		}

		const auto method = settings.method;

#if F4R_HAS_FSR3
		if (method == Method::FSR3 && !workingTexture) {
			workingTexture = std::make_unique<Texture2D>();
			D3D11_TEXTURE2D_DESC texDesc = {};
			texDesc.Width = state.screenWidth;
			texDesc.Height = state.screenHeight;
			texDesc.MipLevels = 1;
			texDesc.ArraySize = 1;
			texDesc.Format = backBufferFormat;
			texDesc.SampleDesc.Count = 1;
			texDesc.Usage = D3D11_USAGE_DEFAULT;
			texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_RENDER_TARGET;
			HRESULT hr = device->CreateTexture2D(&texDesc, nullptr, &workingTexture->resource);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateTexture2D(workingTexture) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
				workingTexture.reset();
				return;
			}
		}
#endif

#if F4R_HAS_DLSS
		if (method == Method::DLSS && !workingTexture) {
			workingTexture = std::make_unique<Texture2D>();
			D3D11_TEXTURE2D_DESC texDesc = {};
			texDesc.Width = state.screenWidth;
			texDesc.Height = state.screenHeight;
			texDesc.MipLevels = 1;
			texDesc.ArraySize = 1;
			texDesc.Format = backBufferFormat;
			texDesc.SampleDesc.Count = 1;
			texDesc.Usage = D3D11_USAGE_DEFAULT;
			texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
			HRESULT hr = device->CreateTexture2D(&texDesc, nullptr, &workingTexture->resource);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateTexture2D(workingTexture) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
				workingTexture.reset();
				return;
			}

			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
			srvDesc.Format = typedFormat;
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			srvDesc.Texture2D.MipLevels = 1;
			hr = device->CreateShaderResourceView(workingTexture->resource, &srvDesc, &workingTexture->srv);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateShaderResourceView(workingTexture) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
			}
		}

		if (method == Method::DLSS && !dlssOutputTexture) {
			dlssOutputTexture = std::make_unique<Texture2D>();
			D3D11_TEXTURE2D_DESC texDesc = {};
			texDesc.Width = state.screenWidth;
			texDesc.Height = state.screenHeight;
			texDesc.MipLevels = 1;
			texDesc.ArraySize = 1;
			texDesc.Format = backBufferFormat;
			texDesc.SampleDesc.Count = 1;
			texDesc.Usage = D3D11_USAGE_DEFAULT;
			texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_RENDER_TARGET;
			HRESULT hr = device->CreateTexture2D(&texDesc, nullptr, &dlssOutputTexture->resource);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateTexture2D(dlssOutputTexture) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
				dlssOutputTexture.reset();
				return;
			}

			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
			srvDesc.Format = typedFormat;
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			srvDesc.Texture2D.MipLevels = 1;
			hr = device->CreateShaderResourceView(dlssOutputTexture->resource, &srvDesc, &dlssOutputTexture->srv);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateShaderResourceView(dlssOutputTexture) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
				dlssOutputTexture.reset();
				return;
			}
		}
#endif

#if F4R_HAS_DLSS
		if (method == Method::DLSS) {
			if (!motionVectorTexture) {
				motionVectorTexture = std::make_unique<Texture2D>();
				D3D11_TEXTURE2D_DESC texDesc = {};
				texDesc.Width = state.screenWidth;
				texDesc.Height = state.screenHeight;
				texDesc.MipLevels = 1;
				texDesc.ArraySize = 1;
				texDesc.Format = DXGI_FORMAT_R16G16_FLOAT;
				texDesc.SampleDesc.Count = 1;
				texDesc.Usage = D3D11_USAGE_DEFAULT;
				texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
				HRESULT hr = device->CreateTexture2D(&texDesc, nullptr, &motionVectorTexture->resource);
				if (FAILED(hr)) {
					F4R_Upscaling::g_logger->LogError("CreateTexture2D(motionVector) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
					motionVectorTexture.reset();
					return;
				}

				D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
				uavDesc.Format = DXGI_FORMAT_R16G16_FLOAT;
				uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
				uavDesc.Texture2D.MipSlice = 0;
				hr = device->CreateUnorderedAccessView(motionVectorTexture->resource, &uavDesc, &motionVectorTexture->uav);
				if (FAILED(hr)) {
					F4R_Upscaling::g_logger->LogError("CreateUnorderedAccessView(motionVector) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
					motionVectorTexture.reset();
					return;
				}

				D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
				srvDesc.Format = DXGI_FORMAT_R16G16_FLOAT;
				srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
				srvDesc.Texture2D.MipLevels = 1;
				hr = device->CreateShaderResourceView(motionVectorTexture->resource, &srvDesc, &motionVectorTexture->srv);
				if (FAILED(hr)) {
					F4R_Upscaling::g_logger->LogError("CreateShaderResourceView(motionVector) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
					motionVectorTexture.reset();
					return;
				}

				EnsureMotionVectorFixResources(device);
				EnsureSharpenResources(device, state.screenWidth, state.screenHeight, backBufferFormat, typedFormat);
			}
		}
#endif
#if F4R_HAS_FSR3
		if (method == Method::FSR3) {
			fidelityFX = std::make_unique<FidelityFX>();
			if (!fidelityFX->CreateFSRResources(
					device,
					state.screenWidth, state.screenHeight,
					backBufferFormat, IsHDRColorFormat(typedFormat))) {
				F4R_Upscaling::g_logger->LogError("CheckResources: CreateFSRResources failed");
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
				SetGlobalDynamicRatio(rtMgrFb, 1.0f, 1.0f);
				GetSetCurrentViewportDefault()(&rtMgrFb);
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
					F4R_Upscaling::g_logger->LogError("CheckResources: D3D12 interop failed");
					fallbackNative("D3D12 interop unavailable");
					return;
				}
			}

			std::uint32_t width = state.screenWidth;
			std::uint32_t height = state.screenHeight;

			if (!xessColorTexture) {
				xessColorTexture = std::make_unique<SharedTexture2D>();
				if (!xess.CreateSharedTexture(xessColorTexture.get(), width, height, backBufferFormat, D3D11_BIND_SHADER_RESOURCE, typedFormat)) {
					F4R_Upscaling::g_logger->LogError("CreateSharedTexture(color) failed");
					xessColorTexture.reset();
					fallbackNative("shared texture creation failed");
					return;
				}
			}

			if (!xessMotionVectorTexture) {
				xessMotionVectorTexture = std::make_unique<SharedTexture2D>();
				if (!xess.CreateSharedTexture(xessMotionVectorTexture.get(), width, height, DXGI_FORMAT_R16G16_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R16G16_FLOAT)) {
					F4R_Upscaling::g_logger->LogError("CreateSharedTexture(motionVector) failed");
					xessMotionVectorTexture.reset();
					fallbackNative("shared texture creation failed");
					return;
				}
			}

			if (!xessDepthTexture) {
				xessDepthTexture = std::make_unique<SharedTexture2D>();
				if (!xess.CreateSharedTexture(xessDepthTexture.get(), width, height, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_FLOAT)) {
					F4R_Upscaling::g_logger->LogError("CreateSharedTexture(depth) failed");
					xessDepthTexture.reset();
					fallbackNative("shared texture creation failed");
					return;
				}
			}

			if (!xessOutputTexture) {
				DXGI_FORMAT uavFormat = typedFormat;
				if (uavFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
					uavFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
				}
				xessOutputTexture = std::make_unique<SharedTexture2D>();
				if (!xess.CreateSharedTexture(xessOutputTexture.get(), width, height, backBufferFormat, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, typedFormat, uavFormat)) {
					F4R_Upscaling::g_logger->LogError("CreateSharedTexture(output) failed");
					xessOutputTexture.reset();
					fallbackNative("shared texture creation failed");
					return;
				}
			}

			EnsureSharpenResources(device, width, height, backBufferFormat, typedFormat);

			if (!depthCopyShader) {
				depthCopyShader = detail::CreateComputeShaderFromBytecode(kDepthCopy, kDepthCopySize, device);
			}

			EnsureMotionVectorFixResources(device);

			QualityMode xessQualityMode = settings.qualityMode;
			if (g_enbLoaded && xessQualityMode != QualityMode::Native) {
				xessQualityMode = QualityMode::Native;
				F4R_Upscaling::g_logger->LogInformation("ENB forces Native for XeSS");
			}

			const bool xessHdrInput = IsHDRColorFormat(typedFormat);
			if (!xess.initialized) {
				if (!xess.CreateContext(width, height, xessQualityMode, xessHdrInput)) {
					fallbackNative("context creation failed");
					return;
				}
				cachedQuality = xessQualityMode;
			}
			else if (cachedQuality != xessQualityMode) {
				xess.DestroyContext();
				if (!xess.CreateContext(width, height, xessQualityMode, xessHdrInput)) {
					fallbackNative("context creation failed");
					return;
				}
				cachedQuality = xessQualityMode;
			}
		}
#endif

		if (currentScale < 0.999f) {
			EnsureFlareResources(device, state.screenWidth, state.screenHeight);
		}
		else {
			if (flareDepthBackup) {
				PopFlareDepth();
			}
			flareValid = false;
		}

		resourcesCreated = true;
		cachedWidth = state.screenWidth;
		cachedHeight = state.screenHeight;
		cachedFormat = backBufferFormat;
		cachedMethod = settings.method;
	}
}

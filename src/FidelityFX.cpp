#include "FidelityFX.hpp"
#include "PCH.hpp"
#include "Upscaling.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#if F4R_HAS_FSR3

namespace F4R_Upscaling
{
	namespace
	{
		void WrapDX11TextureAsFfxResource(
			FfxResource& res,
			ID3D11Resource* texture,
			FfxResourceStates state = FFX_RESOURCE_STATE_PIXEL_COMPUTE_READ)
		{
			std::memset(&res, 0, sizeof(FfxResource));
			res.resource = texture;
			res.state = state;
			res.description.type = FFX_RESOURCE_TYPE_TEXTURE2D;
			res.description.usage = state == FFX_RESOURCE_STATE_UNORDERED_ACCESS ?
										FFX_RESOURCE_USAGE_UAV :
										FFX_RESOURCE_USAGE_READ_ONLY;

			if (texture) {
				D3D11_RESOURCE_DIMENSION dim;
				texture->GetType(&dim);
				if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
					D3D11_TEXTURE2D_DESC texDesc;
					static_cast<ID3D11Texture2D*>(texture)->GetDesc(&texDesc);
					res.description.width = texDesc.Width;
					res.description.height = texDesc.Height;
					res.description.mipCount = texDesc.MipLevels;
					res.description.format = ffxGetSurfaceFormatDX11(texDesc.Format);
					res.description.flags = FFX_RESOURCE_FLAGS_NONE;
				}
			}
		}
	}

	FidelityFX::~FidelityFX()
	{
		if (!fsrScratchBuffer.empty()) {
			ffxFsr3ContextDestroy(&fsrContext);
			fsrScratchBuffer.clear();
			fsrScratchBuffer.shrink_to_fit();
		}
	}

	bool FidelityFX::CreateFSRResources(
		ID3D11Device* device,
		std::uint32_t backBufferWidth,
		std::uint32_t backBufferHeight,
		DXGI_FORMAT backBufferFormat)
	{
		if (!fsrScratchBuffer.empty()) {
			F4R_Upscaling::g_logger->LogWarning("CreateFSRResources: already created, skipping");
			return true;
		}

		size_t scratchSize = ffxGetScratchMemorySizeDX11(FFX_FSR3UPSCALER_CONTEXT_COUNT);
		fsrScratchBuffer.assign(scratchSize, std::byte{ 0 });
		if (fsrScratchBuffer.empty() && scratchSize > 0) {
			F4R_Upscaling::g_logger->LogError("CreateFSRResources: allocation failed");
			return false;
		}

		FfxErrorCode err = ffxGetInterfaceDX11(
			&backendInterface,
			reinterpret_cast<FfxDevice>(device),
			fsrScratchBuffer.data(),
			scratchSize,
			FFX_FSR3UPSCALER_CONTEXT_COUNT);
		if (err != FFX_OK) {
			F4R_Upscaling::g_logger->LogError("CreateFSRResources: ffxGetInterfaceDX11 failed error={}", static_cast<int>(err));
			fsrScratchBuffer.clear();
			fsrScratchBuffer.shrink_to_fit();
			return false;
		}

		FfxFsr3ContextDescription contextDesc = {};
		contextDesc.flags = FFX_FSR3_ENABLE_UPSCALING_ONLY;
		contextDesc.flags |= FFX_FSR3_ENABLE_HIGH_DYNAMIC_RANGE;
		contextDesc.flags |= FFX_FSR3_ENABLE_AUTO_EXPOSURE;
		contextDesc.maxRenderSize = { backBufferWidth, backBufferHeight };
		contextDesc.maxUpscaleSize = { backBufferWidth, backBufferHeight };
		contextDesc.displaySize = { backBufferWidth, backBufferHeight };
		contextDesc.backendInterfaceSharedResources = backendInterface;
		contextDesc.backendInterfaceUpscaling = backendInterface;
		contextDesc.backendInterfaceFrameInterpolation = backendInterface;
		contextDesc.fpMessage = nullptr;
		contextDesc.backBufferFormat = ffxGetSurfaceFormatDX11(backBufferFormat);

		err = ffxFsr3ContextCreate(&fsrContext, &contextDesc);
		if (err != FFX_OK) {
			F4R_Upscaling::g_logger->LogError("FSR3 context creation failed error={} (0x{:x})",
				static_cast<int>(err), static_cast<int>(err));
			fsrScratchBuffer.clear();
			fsrScratchBuffer.shrink_to_fit();
			return false;
		}

		const std::array<std::pair<FfxFsr3UpscalerConfigureKey, float>, 5> upscalerConstants = { {
			{ FFX_FSR3UPSCALER_CONFIGURE_UPSCALE_KEY_FVELOCITYFACTOR, 1.0f },
			{ FFX_FSR3UPSCALER_CONFIGURE_UPSCALE_KEY_FREACTIVENESSSCALE, 1.0f },
			{ FFX_FSR3UPSCALER_CONFIGURE_UPSCALE_KEY_FSHADINGCHANGESCALE, 1.0f },
			{ FFX_FSR3UPSCALER_CONFIGURE_UPSCALE_KEY_FACCUMULATIONADDEDPERFRAME, 0.333f },
			{ FFX_FSR3UPSCALER_CONFIGURE_UPSCALE_KEY_FMINDISOCCLUSIONACCUMULATION, -0.333f },
		} };
		for (const auto& [key, value] : upscalerConstants) {
			ffxFsr3SetUpscalerConstant(&fsrContext, key, const_cast<float*>(&value));
		}

		return true;
	}

	ID3D11Resource* FidelityFX::Apply(
		ID3D11Texture2D* texture,
		ID3D11Texture2D* outputTexture,
		ID3D11Resource* depthResource,
		ID3D11Resource* motionVectorResource,
		float jitterX,
		float jitterY,
		std::uint32_t renderWidth,
		std::uint32_t renderHeight)
	{
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (!rendererData) {
			return nullptr;
		}

		auto* ctx = GetImmediateContext();
		if (!ctx) {
			return nullptr;
		}

		auto& aa = Upscaling::GetSingleton();

		const auto* timer = RE::BSTimer::GetSingleton();
		const float frameTimeDelta = timer ? timer->realTimeDelta.count() * 1000.0f : 0.0f;

		FfxResource colorResource;
		WrapDX11TextureAsFfxResource(colorResource, texture);

		FfxResource outputResource;
		WrapDX11TextureAsFfxResource(outputResource, outputTexture, FFX_RESOURCE_STATE_UNORDERED_ACCESS);

		FfxResource providerDepth;
		WrapDX11TextureAsFfxResource(providerDepth, depthResource);

		FfxResource providerMotionVectors;
		WrapDX11TextureAsFfxResource(providerMotionVectors, motionVectorResource);

		const auto [cameraNear, cameraFar] = GetCameraNearFar();

		float cameraFovAngleVertical = 1.0f;
		{
			auto& state = *RE::BSGraphics::State::GetSingleton();
			const auto& camView = state.cameraState.camViewData;
			float proj11 = camView.projMat[1].m128_f32[1];
			if (proj11 != 0.0f && std::isfinite(proj11)) {
				cameraFovAngleVertical = 2.0f * std::atan(1.0f / proj11);
			}
		}

		FfxFsr3DispatchUpscaleDescription dispatch = {};
		dispatch.commandList = reinterpret_cast<FfxCommandList>(ctx);
		dispatch.color = colorResource;
		dispatch.depth = providerDepth;
		dispatch.motionVectors = providerMotionVectors;
		dispatch.upscaleOutput = outputResource;
		dispatch.jitterOffset.x = -jitterX;
		dispatch.jitterOffset.y = -jitterY;
		dispatch.motionVectorScale.x = static_cast<float>(renderWidth);
		dispatch.motionVectorScale.y = static_cast<float>(renderHeight);
		dispatch.enableSharpening = aa.settings.sharpness > 0.0f;
		dispatch.sharpness = std::clamp(aa.settings.sharpness, 0.0f, 1.0f);
		dispatch.frameTimeDelta = frameTimeDelta;
		dispatch.preExposure = 1.0f;
		dispatch.reset = aa.resetHistory;
		dispatch.cameraNear = cameraNear;
		dispatch.cameraFar = cameraFar;
		dispatch.cameraFovAngleVertical = cameraFovAngleVertical;
		dispatch.viewSpaceToMetersFactor = 1.828125f / 128.0f;
		auto& fsrState = *RE::BSGraphics::State::GetSingleton();
		dispatch.renderSize.width = renderWidth;
		dispatch.renderSize.height = renderHeight;
		dispatch.upscaleSize.width = fsrState.screenWidth;
		dispatch.upscaleSize.height = fsrState.screenHeight;
		dispatch.flags = 0;
		dispatch.frameID = static_cast<std::uint64_t>(RE::BSGraphics::State::GetSingleton()->frameCount);

		FfxErrorCode err = ffxFsr3ContextDispatchUpscale(&fsrContext, &dispatch);

		ID3D11Buffer* nullCB = nullptr;
		std::array<ID3D11UnorderedAccessView*, 8> nullUAVs{};
		std::array<ID3D11ShaderResourceView*, 16> nullSRVs{};
		ctx->CSSetConstantBuffers(0, 1, &nullCB);
		ctx->CSSetUnorderedAccessViews(0, static_cast<UINT>(nullUAVs.size()), nullUAVs.data(), nullptr);
		ctx->CSSetShaderResources(0, static_cast<UINT>(nullSRVs.size()), nullSRVs.data());
		ctx->CSSetShader(nullptr, nullptr, 0);

		if (err != FFX_OK) {
			static bool dispatchLogged = false;
			if (!dispatchLogged) {
				dispatchLogged = true;
				F4R_Upscaling::g_logger->LogError("FSR3 upscale dispatch failed error={} (0x{:x})",
					static_cast<int>(err), static_cast<int>(err));
			}
			return nullptr;
		}

		return static_cast<ID3D11Resource*>(outputTexture);
	}

}
#endif

#pragma once

#include "Common.hpp"

#include <vector>

#if F4R_HAS_FSR3

namespace F4R_Upscaling
{
	struct FidelityFX
	{
		FfxFsr3Context FSRContext{};
		std::vector<std::byte> FSRScratchBuffer;
		FfxInterface backendInterface{};

		FidelityFX() = default;
		~FidelityFX();

		FidelityFX(const FidelityFX&) = delete;
		FidelityFX& operator=(const FidelityFX&) = delete;

		bool CreateFSRResources(
			ID3D11Device* device,
			std::uint32_t backBufferWidth,
			std::uint32_t backBufferHeight,
			DXGI_FORMAT backBufferFormat);

		ID3D11Resource* Apply(
			ID3D11Texture2D* texture,
			ID3D11Texture2D* outputTexture,
			ID3D11Resource* depthResource,
			ID3D11Resource* motionVectorResource,
			float jitterX,
			float jitterY,
			std::uint32_t renderWidth,
			std::uint32_t renderHeight,
			float sharpness,
			bool resetHistory);
	};
}
#endif

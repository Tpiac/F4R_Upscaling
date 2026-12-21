#pragma once

#include "Common.hpp"

#include <cstdint>
#include <memory>

namespace F4R_Upscaling
{
	struct ProviderInputs
	{
		ID3D11Resource* color = nullptr;
		ID3D11Resource* motion = nullptr;
		ID3D11Resource* depth = nullptr;
		ID3D11Resource* transparency = nullptr;
		ID3D11Resource* reactiveHint = nullptr;
		float jitterX = 0.0f;
		float jitterY = 0.0f;
		std::uint32_t renderWidth = 1;
		std::uint32_t renderHeight = 1;
		QualityMode qualityMode = QualityMode::Native;
		bool resetHistory = false;
		float sharpness = 0.5f;
	};

	struct ProviderOutput
	{
		ID3D11Resource* resource = nullptr;
		ID3D11ShaderResourceView* view = nullptr;
	};

	struct ProviderConfig
	{
		QualityMode quality = QualityMode::Native;
		std::uint32_t chainWidth = 1;
		std::uint32_t chainHeight = 1;
		DXGI_FORMAT chainFormat = DXGI_FORMAT_UNKNOWN;
		DXGI_FORMAT chainTypedFormat = DXGI_FORMAT_UNKNOWN;
		std::uint32_t outputWidth = 1;
		std::uint32_t outputHeight = 1;
		DXGI_FORMAT outputFormat = DXGI_FORMAT_UNKNOWN;
	};

	class IUpscalingProvider
	{
	public:
		virtual ~IUpscalingProvider() = default;

		virtual bool EnsureResources(ID3D11Device* a_device, const ProviderConfig& a_config) = 0;
		virtual bool Evaluate(const ProviderInputs& a_inputs, ProviderOutput& a_output) = 0;
	};

	std::unique_ptr<IUpscalingProvider> CreateUpscalingProvider(Method a_method);
}

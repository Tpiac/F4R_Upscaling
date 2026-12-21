#pragma once

#include "Common.hpp"

#include <string_view>

namespace F4R_Upscaling
{
	namespace detail
	{
		inline constexpr std::uint32_t kScaledTargetCount = 2;

		inline constexpr std::array<std::uint32_t, kScaledTargetCount> kScaledTargets = {
			HBAOPlatformSlot::kGbufferNormal, HBAOPlatformSlot::kSSAOFinal
		};

		struct DepthLinearizeConstants
		{
			std::uint32_t screenExtentX;
			std::uint32_t screenExtentY;
			std::uint32_t renderExtentX;
			std::uint32_t renderExtentY;
			float depthPlanesX;
			float depthPlanesY;
			float depthPlanesZ;
			float depthPlanesW;
		};
		static_assert(sizeof(DepthLinearizeConstants) % 16 == 0);

		struct SeamInputConstants
		{
			float samplingExtentX;
			float samplingExtentY;
			float paddingX;
			float paddingY;
		};
		static_assert(sizeof(SeamInputConstants) % 16 == 0);

		struct MotionViewConstants
		{
			float renderExtentX;
			float renderExtentY;
			float paddingX;
			float paddingY;
		};
		static_assert(sizeof(MotionViewConstants) % 16 == 0);

		struct ViewDepthConstants
		{
			float cameraFar;
			float cameraNear;
			float cameraFarMinusNear;
			float cameraFarTimesNear;
		};
		static_assert(sizeof(ViewDepthConstants) % 16 == 0);

		struct NearestExtentConstants
		{
			float samplingExtentX;
			float samplingExtentY;
			float paddingX;
			float paddingY;
		};
		static_assert(sizeof(NearestExtentConstants) % 16 == 0);

		struct DepthResolveConstants
		{
			float samplingExtentX;
			float samplingExtentY;
			float jitterUvX;
			float jitterUvY;
		};
		static_assert(sizeof(DepthResolveConstants) % 16 == 0);

		void FillViewDepthConstants(ViewDepthConstants& a_out);

		struct RCASConstants
		{
			float sharpness;
			float pad0;
			float pad1;
			float pad2;
		};
		static_assert(sizeof(RCASConstants) % 16 == 0);

		struct EdgeClampConstants
		{
			float activeExtentX;
			float activeExtentY;
			float paddingX;
			float paddingY;
		};
		static_assert(sizeof(EdgeClampConstants) % 16 == 0);

		inline constexpr std::array<std::string_view, 4> kDLSSPresetLetters{
			"J", "K", "L", "M"
		};

		[[nodiscard]] ID3D11ComputeShader* CreateComputeShaderFromBytecode(
			const unsigned char* a_bytecode,
			unsigned int a_bytecodeSize,
			ID3D11Device* a_device);

		[[nodiscard]] ID3D11VertexShader* CreateVertexShaderFromBytecode(
			const unsigned char* a_bytecode,
			unsigned int a_bytecodeSize,
			ID3D11Device* a_device);

		[[nodiscard]] ID3D11PixelShader* CreatePixelShaderFromBytecode(
			const unsigned char* a_bytecode,
			unsigned int a_bytecodeSize,
			ID3D11Device* a_device);

		std::unique_ptr<Texture2D> CreateSeamTexture(
			ID3D11Device* a_device,
			std::uint32_t a_width,
			std::uint32_t a_height,
			DXGI_FORMAT a_textureFormat,
			DXGI_FORMAT a_srvFormat,
			DXGI_FORMAT a_uavFormat,
			bool a_sharedWithD3D12,
			const char* a_tag);

		std::unique_ptr<Texture2D> CreateSharpenTexture(
			ID3D11Device* a_device,
			std::uint32_t a_width,
			std::uint32_t a_height,
			DXGI_FORMAT a_textureFormat,
			DXGI_FORMAT a_srvFormat);

		std::unique_ptr<Texture2D> CreateProviderOutputTexture(
			ID3D11Device* a_device,
			std::uint32_t a_width,
			std::uint32_t a_height,
			DXGI_FORMAT a_textureFormat,
			DXGI_FORMAT a_srvFormat,
			const char* a_tag);

		[[nodiscard]] bool CreateScaledProxyTexture(
			ID3D11Device* a_device,
			const D3D11_TEXTURE2D_DESC& a_desc,
			ID3D11RenderTargetView* a_sourceRTV,
			ID3D11ShaderResourceView* a_sourceSRV,
			ID3D11UnorderedAccessView* a_sourceUAV,
			ID3D11Texture2D*& a_outTexture,
			ID3D11RenderTargetView*& a_outRTV,
			ID3D11ShaderResourceView*& a_outSRV,
			ID3D11UnorderedAccessView*& a_outUAV,
			const char* a_logTag,
			bool a_adjustSRV);

		std::unique_ptr<Texture2D> CreateR32Texture(
			ID3D11Device* a_device,
			std::uint32_t a_width,
			std::uint32_t a_height,
			const char* a_tag);

		void CopyExtentRegion(ID3D11DeviceContext* a_context, ID3D11Resource* a_destination, ID3D11Resource* a_source, std::uint32_t a_width, std::uint32_t a_height);

		void RunComputePass(
			ID3D11DeviceContext* a_ctx,
			ID3D11ComputeShader* a_shader,
			ID3D11Buffer* a_constants,
			ID3D11ShaderResourceView* const* a_srvs,
			std::uint32_t a_numSRVs,
			ID3D11UnorderedAccessView* a_uav,
			std::uint32_t a_groupX,
			std::uint32_t a_groupY);

		ID3D11Buffer* CreateConstantBuffer(
			ID3D11Device* a_device,
			std::string_view a_name,
			std::uint32_t a_size);

		std::string_view MethodName(Method a_method);

		std::string_view QualityName(QualityMode a_qualityMode);
	}
}

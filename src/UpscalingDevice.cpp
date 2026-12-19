#include "PCH.hpp"
#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"

#include <cmath>
#include <cstring>

namespace F4R_Upscaling
{
	namespace detail
	{
		ID3D11ComputeShader* CreateComputeShaderFromBytecode(
			const unsigned char* a_bytecode,
			unsigned int a_bytecodeSize,
			ID3D11Device* a_device)
		{
			if (!a_bytecode || !a_bytecodeSize || !a_device) {
				return nullptr;
			}

			ID3D11ComputeShader* shader = nullptr;
			HRESULT hr = a_device->CreateComputeShader(a_bytecode, a_bytecodeSize, nullptr, &shader);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateComputeShader failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
				return nullptr;
			}
			return shader;
		}

		ID3D11VertexShader* CreateVertexShaderFromBytecode(
			const unsigned char* a_bytecode,
			unsigned int a_bytecodeSize,
			ID3D11Device* a_device)
		{
			if (!a_bytecode || !a_bytecodeSize || !a_device) {
				return nullptr;
			}

			ID3D11VertexShader* shader = nullptr;
			const HRESULT hr = a_device->CreateVertexShader(a_bytecode, a_bytecodeSize, nullptr, &shader);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateVertexShader failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
				return nullptr;
			}
			return shader;
		}

		ID3D11PixelShader* CreatePixelShaderFromBytecode(
			const unsigned char* a_bytecode,
			unsigned int a_bytecodeSize,
			ID3D11Device* a_device)
		{
			if (!a_bytecode || !a_bytecodeSize || !a_device) {
				return nullptr;
			}

			ID3D11PixelShader* shader = nullptr;
			const HRESULT hr = a_device->CreatePixelShader(a_bytecode, a_bytecodeSize, nullptr, &shader);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreatePixelShader failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
				return nullptr;
			}
			return shader;
		}

		std::unique_ptr<Texture2D> CreateSharpenTexture(
			ID3D11Device* a_device,
			std::uint32_t a_width,
			std::uint32_t a_height,
			DXGI_FORMAT a_textureFormat,
			DXGI_FORMAT a_srvFormat)
		{
			DXGI_FORMAT uavFormat = a_srvFormat;
			if (uavFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
				uavFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
			}

			auto texture = std::make_unique<Texture2D>();
			D3D11_TEXTURE2D_DESC texDesc = {};
			texDesc.Width = a_width;
			texDesc.Height = a_height;
			texDesc.MipLevels = 1;
			texDesc.ArraySize = 1;
			texDesc.Format = a_textureFormat;
			texDesc.SampleDesc.Count = 1;
			texDesc.Usage = D3D11_USAGE_DEFAULT;
			texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;

			HRESULT hr = a_device->CreateTexture2D(&texDesc, nullptr, &texture->resource);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateTexture2D(sharpenTexture) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
				return nullptr;
			}

			D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
			uavDesc.Format = uavFormat;
			uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
			uavDesc.Texture2D.MipSlice = 0;
			hr = a_device->CreateUnorderedAccessView(texture->resource, &uavDesc, &texture->uav);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateUnorderedAccessView(sharpenTexture) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
				return nullptr;
			}

			return texture;
		}

		std::unique_ptr<Texture2D> CreateR32Texture(
			ID3D11Device* a_device,
			std::uint32_t a_width,
			std::uint32_t a_height,
			const char* a_tag)
		{
			auto texture = std::make_unique<Texture2D>();
			D3D11_TEXTURE2D_DESC texDesc = {};
			texDesc.Width = a_width;
			texDesc.Height = a_height;
			texDesc.MipLevels = 1;
			texDesc.ArraySize = 1;
			texDesc.Format = DXGI_FORMAT_R32_FLOAT;
			texDesc.SampleDesc.Count = 1;
			texDesc.Usage = D3D11_USAGE_DEFAULT;
			texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;

			HRESULT hr = a_device->CreateTexture2D(&texDesc, nullptr, &texture->resource);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("{}: CreateTexture2D({}x{}) failed hr=0x{:x}, will retry", a_tag, a_width, a_height, static_cast<std::uint32_t>(hr));
				return nullptr;
			}

			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
			srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			srvDesc.Texture2D.MipLevels = 1;
			hr = a_device->CreateShaderResourceView(texture->resource, &srvDesc, &texture->srv);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("{}: CreateSRV failed hr=0x{:x}, will retry", a_tag, static_cast<std::uint32_t>(hr));
				return nullptr;
			}

			D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
			uavDesc.Format = DXGI_FORMAT_R32_FLOAT;
			uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
			uavDesc.Texture2D.MipSlice = 0;
			hr = a_device->CreateUnorderedAccessView(texture->resource, &uavDesc, &texture->uav);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("{}: CreateUAV failed hr=0x{:x}, will retry", a_tag, static_cast<std::uint32_t>(hr));
				return nullptr;
			}

			return texture;
		}

		std::unique_ptr<Texture2D> CreateSeamTexture(
			ID3D11Device* a_device,
			std::uint32_t a_width,
			std::uint32_t a_height,
			DXGI_FORMAT a_textureFormat,
			DXGI_FORMAT a_srvFormat,
			DXGI_FORMAT a_uavFormat,
			bool a_sharedWithD3D12,
			const char* a_tag)
		{
			if (!a_device || a_width < 1 || a_height < 1) {
				return nullptr;
			}

			auto texture = std::make_unique<Texture2D>();
			D3D11_TEXTURE2D_DESC texDesc = {};
			texDesc.Width = a_width;
			texDesc.Height = a_height;
			texDesc.MipLevels = 1;
			texDesc.ArraySize = 1;
			texDesc.Format = a_textureFormat;
			texDesc.SampleDesc.Count = 1;
			texDesc.Usage = D3D11_USAGE_DEFAULT;
			texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
			if (a_sharedWithD3D12) {
				texDesc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
			}

			HRESULT hr = a_device->CreateTexture2D(&texDesc, nullptr, &texture->resource);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogWarning("{}: CreateTexture2D({}x{}, format={}) failed hr=0x{:x}",
					a_tag, a_width, a_height, static_cast<std::uint32_t>(a_textureFormat), static_cast<std::uint32_t>(hr));
				return nullptr;
			}

			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
			srvDesc.Format = a_srvFormat;
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			srvDesc.Texture2D.MipLevels = 1;
			hr = a_device->CreateShaderResourceView(texture->resource, &srvDesc, &texture->srv);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogWarning("{}: CreateSRV(format={}) failed hr=0x{:x}", a_tag, static_cast<std::uint32_t>(a_srvFormat), static_cast<std::uint32_t>(hr));
				return nullptr;
			}

			D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
			uavDesc.Format = a_uavFormat;
			uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
			uavDesc.Texture2D.MipSlice = 0;
			hr = a_device->CreateUnorderedAccessView(texture->resource, &uavDesc, &texture->uav);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogWarning("{}: CreateUAV(format={}) failed hr=0x{:x}",
					a_tag, static_cast<std::uint32_t>(a_uavFormat), static_cast<std::uint32_t>(hr));
				return nullptr;
			}

			return texture;
		}

		void RunComputePass(
			ID3D11DeviceContext* a_ctx,
			ID3D11ComputeShader* a_shader,
			ID3D11Buffer* a_constants,
			ID3D11ShaderResourceView* const* a_srvs,
			std::uint32_t a_numSRVs,
			ID3D11UnorderedAccessView* a_uav,
			std::uint32_t a_groupX,
			std::uint32_t a_groupY)
		{
			if (a_constants) {
				a_ctx->CSSetConstantBuffers(0, 1, &a_constants);
			}
			a_ctx->CSSetShaderResources(0, a_numSRVs, a_srvs);
			ID3D11UnorderedAccessView* uavs[1] = { a_uav };
			a_ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
			a_ctx->CSSetShader(a_shader, nullptr, 0);
			a_ctx->Dispatch(a_groupX, a_groupY, 1);

			ID3D11UnorderedAccessView* nullUav[1] = { nullptr };
			a_ctx->CSSetUnorderedAccessViews(0, 1, nullUav, nullptr);
			ID3D11ShaderResourceView* nullSrvs[2] = { nullptr, nullptr };
			a_ctx->CSSetShaderResources(0, a_numSRVs, nullSrvs);
			ID3D11Buffer* nullBuf = nullptr;
			a_ctx->CSSetConstantBuffers(0, 1, &nullBuf);
			a_ctx->CSSetShader(nullptr, nullptr, 0);
		}

		void FillViewDepthConstants(ViewDepthConstants& a_out)
		{
			const auto [cameraNear, cameraFar] = GetCameraNearFar();
			a_out.cameraFar = cameraFar;
			a_out.cameraFarMinusNear = cameraFar - cameraNear;
			a_out.cameraFarTimesNear = cameraFar * cameraNear;
		}

		ID3D11Buffer* CreateConstantBuffer(ID3D11Device* a_device, std::string_view a_name, std::uint32_t a_size)
		{
			D3D11_BUFFER_DESC desc = {};
			desc.ByteWidth = a_size;
			desc.Usage = D3D11_USAGE_DEFAULT;
			desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			ID3D11Buffer* buffer = nullptr;
			HRESULT hr = a_device->CreateBuffer(&desc, nullptr, &buffer);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateBuffer({}) failed hr=0x{:x}", a_name, static_cast<std::uint32_t>(hr));
				return nullptr;
			}
			return buffer;
		}
	}

	void Upscaling::PushUnitScreenTriangle()
	{
		auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
		if (!imageSpaceManager || unitScreenTriangle) {
			return;
		}
		if (!imageSpaceManager->dynamicScreenTriShape || !imageSpaceManager->screenTriShape) {
			return;
		}
		unitScreenTriangle = imageSpaceManager->dynamicScreenTriShape;
		imageSpaceManager->dynamicScreenTriShape = imageSpaceManager->screenTriShape;
	}

	void Upscaling::PopUnitScreenTriangle()
	{
		if (!unitScreenTriangle) {
			return;
		}
		if (auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton()) {
			imageSpaceManager->dynamicScreenTriShape = unitScreenTriangle;
		}
		unitScreenTriangle = nullptr;
	}

}
namespace F4R_Upscaling
{
	namespace detail
	{
		std::string_view MethodName(Method a_method)
		{
			switch (a_method) {
				case Method::FSR3:
					return "FSR3";
				case Method::DLSS:
					return "DLSS";
				case Method::XeSS:
					return "XeSS";
				case Method::Off:
					return "Off";
			}
			return "Off";
		}

		std::string_view QualityName(QualityMode a_qualityMode)
		{
			switch (a_qualityMode) {
				case QualityMode::Quality:
					return "Quality";
				case QualityMode::Balanced:
					return "Balanced";
				case QualityMode::Performance:
					return "Performance";
				case QualityMode::Native:
				default:
					return "Native";
			}
		}
	}
}

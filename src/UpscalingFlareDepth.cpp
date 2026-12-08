#include "PCH.hpp"
#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"

#include "Shaders/DepthUpscale.hpp"

namespace F4R_Upscaling
{
	void Upscaling::EnsureFlareResources(ID3D11Device* a_device, std::uint32_t a_width, std::uint32_t a_height)
	{
		if (!a_device || a_width < 1 || a_height < 1) {
			return;
		}

		bool needTexture = false;
		if (!flareDepthTexture || !flareDepthTexture->resource) {
			needTexture = true;
		}
		else {
			D3D11_TEXTURE2D_DESC curDesc = {};
			flareDepthTexture->resource->GetDesc(&curDesc);
			if (curDesc.Width != a_width || curDesc.Height != a_height) {
				needTexture = true;
			}
		}
		if (needTexture) {
			if (flareDepthBackup) {
				PopFlareDepth();
			}
			flareDepthTexture.reset();
			flareValid = false;
			auto texture = detail::CreateR32Texture(a_device, a_width, a_height, "EnsureFlareResources");
			if (!texture) {
				return;
			}
			flareDepthTexture = std::move(texture);
		}

		if (!flareDepthCB) {
			flareDepthCB = detail::CreateConstantBuffer(a_device, "flareDepthCB", sizeof(detail::FlareDepthConstants));
			if (!flareDepthCB) {
				return;
			}
		}
		if (!flareDepthShader) {
			flareDepthShader = detail::CreateComputeShaderFromBytecode(kDepthUpscale, kDepthUpscaleSize, a_device);
			if (!flareDepthShader) {
				return;
			}
		}
	}

	void Upscaling::InvalidateFlareDepth()
	{
		PopFlareDepth();
		flareValid = false;
	}

	ID3D11ShaderResourceView* Upscaling::EnsureFlareDepthCopy(REX::W32::ID3D11Device* a_device, REX::W32::ID3D11Texture2D* a_srcTexture)
	{
		if (!a_device || !a_srcTexture) {
			return nullptr;
		}

		REX::W32::D3D11_TEXTURE2D_DESC srcDesc = {};
		a_srcTexture->GetDesc(&srcDesc);

		REX::W32::DXGI_FORMAT srvFormat = REX::W32::DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
		if (srcDesc.format == REX::W32::DXGI_FORMAT_D32_FLOAT || srcDesc.format == REX::W32::DXGI_FORMAT_R32_TYPELESS) {
			srvFormat = REX::W32::DXGI_FORMAT_R32_FLOAT;
		}

		if (flareDepthCopyTexture && flareDepthCopySRV &&
			flareDepthCopyFormat == srvFormat &&
			flareDepthCopyWidth == srcDesc.width &&
			flareDepthCopyHeight == srcDesc.height) {
			return flareDepthCopySRV;
		}

		SafeRelease(flareDepthCopySRV);
		SafeRelease(flareDepthCopyTexture);

		REX::W32::D3D11_TEXTURE2D_DESC tmpDesc = srcDesc;
		tmpDesc.format = srvFormat;
		tmpDesc.bindFlags = D3D11_BIND_SHADER_RESOURCE;
		tmpDesc.usage = REX::W32::D3D11_USAGE_DEFAULT;
		tmpDesc.cpuAccessFlags = 0;
		tmpDesc.miscFlags = 0;

		REX::W32::ID3D11Texture2D* tmpTex = nullptr;
		HRESULT hr = a_device->CreateTexture2D(&tmpDesc, nullptr, &tmpTex);

		if (FAILED(hr) || !tmpTex) {
			return nullptr;
		}

		flareDepthCopyTexture = reinterpret_cast<ID3D11Texture2D*>(tmpTex);

		REX::W32::D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
		srvDesc.format = srvFormat;
		srvDesc.viewDimension = REX::W32::D3D11_SRV_DIMENSION_TEXTURE2D;
		srvDesc.texture2D.mipLevels = 1;
		REX::W32::ID3D11ShaderResourceView* tmpSRV = nullptr;
		hr = a_device->CreateShaderResourceView(tmpTex, &srvDesc, &tmpSRV);

		if (FAILED(hr) || !tmpSRV) {
			SafeRelease(flareDepthCopyTexture);
			return nullptr;
		}

		flareDepthCopySRV = reinterpret_cast<ID3D11ShaderResourceView*>(tmpSRV);
		flareDepthCopyFormat = srvFormat;
		flareDepthCopyWidth = srcDesc.width;
		flareDepthCopyHeight = srcDesc.height;

		return flareDepthCopySRV;
	}

	void Upscaling::BuildFlareDepth(RE::BSGraphics::RenderTargetManager& a_rtMgr)
	{
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (!rendererData || !ctx) {
			flareValid = false;
			return;
		}

		auto& state = *RE::BSGraphics::State::GetSingleton();

		if (flareDepthBackup) {
			PopFlareDepth();
		}

		std::uint32_t renderW = static_cast<std::uint32_t>(static_cast<float>(state.screenWidth) * GetDynWidthRatio(a_rtMgr) + 0.5f);
		std::uint32_t renderH = static_cast<std::uint32_t>(static_cast<float>(state.screenHeight) * GetDynHeightRatio(a_rtMgr) + 0.5f);
		if (renderW < 1) {
			renderW = 1;
		}
		if (renderH < 1) {
			renderH = 1;
		}

		auto* device = GetRenderer();
		if (!device) {
			flareValid = false;
			return;
		}
		EnsureFlareResources(device, state.screenWidth, state.screenHeight);
		if (!flareDepthTexture || !flareDepthTexture->resource || !flareDepthTexture->uav || !flareDepthShader || !flareDepthCB) {
			flareValid = false;
			return;
		}

		auto* depthSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->depthStencilTargets[DepthStencil::kMain].srViewDepth);
		if (!depthSRV) {
			flareValid = false;
			return;
		}

		detail::FlareDepthConstants consts{};
		consts.targetWidth = state.screenWidth;
		consts.targetHeight = state.screenHeight;
		consts.sourceWidth = renderW;
		consts.sourceHeight = renderH;
		ctx->UpdateSubresource(flareDepthCB, 0, nullptr, &consts, 0, 0);

		ID3D11ShaderResourceView* srvs[1] = { depthSRV };
		ID3D11UnorderedAccessView* uavs[1] = { flareDepthTexture->uav };
		ctx->CSSetConstantBuffers(0, 1, &flareDepthCB);
		ctx->CSSetShaderResources(0, 1, srvs);
		ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
		ctx->CSSetShader(flareDepthShader, nullptr, 0);
		ctx->Dispatch((state.screenWidth + 7) / 8, (state.screenHeight + 7) / 8, 1);

		ID3D11UnorderedAccessView* nullUAVs[1] = { nullptr };
		ctx->CSSetUnorderedAccessViews(0, 1, nullUAVs, nullptr);
		ID3D11ShaderResourceView* nullSRVs[1] = { nullptr };
		ctx->CSSetShaderResources(0, 1, nullSRVs);
		ctx->CSSetShader(nullptr, nullptr, 0);

		flareValid = true;
		flareWidth = state.screenWidth;
		flareHeight = state.screenHeight;
	}

	void Upscaling::PushFlareDepth()
	{
		if (!flareValid) {
			return;
		}
		if (!flareDepthTexture || !flareDepthTexture->srv) {
			return;
		}
		auto& state = *RE::BSGraphics::State::GetSingleton();
		if (flareWidth != state.screenWidth || flareHeight != state.screenHeight) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (!rendererData) {
			return;
		}
		if (flareDepthBackup) {
			return;
		}
		auto* liveDepth = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->depthStencilTargets[DepthStencil::kMain].srViewDepth);
		if (!liveDepth) {
			return;
		}
		flareDepthBackup = liveDepth;
		flareDepthBackup->AddRef();
		rendererData->depthStencilTargets[DepthStencil::kMain].srViewDepth = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(flareDepthTexture->srv);
	}

	void Upscaling::PopFlareDepth()
	{
		if (!flareDepthBackup) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (!rendererData) {
			return;
		}
		rendererData->depthStencilTargets[DepthStencil::kMain].srViewDepth = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(flareDepthBackup);
		flareDepthBackup->Release();
		flareDepthBackup = nullptr;
	}
}

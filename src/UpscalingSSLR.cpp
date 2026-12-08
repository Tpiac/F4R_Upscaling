#include "PCH.hpp"
#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"

namespace F4R_Upscaling
{
	void Upscaling::AcquirePooledSSLRProxy()
	{
		if (!sslrPassOpen || pooledProxyActive) {
			return;
		}

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* device = GetRenderer();
		const auto* targetIDs = GetRenderTargetIDs(rtMgr);
		if (!rendererData || !device || !targetIDs) {
			return;
		}

		const std::uint32_t slot = targetIDs[LogicalRenderTarget::kSSLRBlurH];
		if (slot >= rendererData->renderTargets.size()) {
			return;
		}
		auto& live = rendererData->renderTargets[slot];
		if (!live.texture) {
			return;
		}

		D3D11_TEXTURE2D_DESC texDesc{};
		reinterpret_cast<ID3D11Texture2D*>(live.texture)->GetDesc(&texDesc);
		texDesc.Width = static_cast<std::uint32_t>(
			static_cast<float>(texDesc.Width) * scaledTargetWidthRatio);
		texDesc.Height = static_cast<std::uint32_t>(
			static_cast<float>(texDesc.Height) * scaledTargetHeightRatio);
		if (texDesc.Width < 1 || texDesc.Height < 1) {
			return;
		}

		if (!pooledProxyTexture || !pooledProxyTexture->resource || pooledProxyWidth != texDesc.Width || pooledProxyHeight != texDesc.Height || pooledProxyFormat != texDesc.Format) {
			ReleasePooledSSLRTexture();
			D3D11_RENDER_TARGET_VIEW_DESC rtViewDesc{};
			if (live.rtView) {
				reinterpret_cast<ID3D11RenderTargetView*>(live.rtView)->GetDesc(&rtViewDesc);
			}
			D3D11_SHADER_RESOURCE_VIEW_DESC srViewDesc{};
			if (live.srView) {
				reinterpret_cast<ID3D11ShaderResourceView*>(live.srView)->GetDesc(&srViewDesc);
			}
			D3D11_UNORDERED_ACCESS_VIEW_DESC uaViewDesc{};
			if (live.uaView) {
				reinterpret_cast<ID3D11UnorderedAccessView*>(live.uaView)->GetDesc(&uaViewDesc);
			}

			auto texture = std::make_unique<Texture2D>();
			if (FAILED(device->CreateTexture2D(&texDesc, nullptr, &texture->resource))) {
				return;
			}
			if (live.rtView &&
				FAILED(device->CreateRenderTargetView(texture->resource, &rtViewDesc,
					&texture->rtv))) {
				return;
			}
			if (live.srView &&
				FAILED(device->CreateShaderResourceView(texture->resource, &srViewDesc,
					&texture->srv))) {
				return;
			}
			if (live.uaView &&
				FAILED(device->CreateUnorderedAccessView(texture->resource, &uaViewDesc,
					&texture->uav))) {
				return;
			}
			pooledProxyTexture = std::move(texture);
			pooledProxyWidth = texDesc.Width;
			pooledProxyHeight = texDesc.Height;
			pooledProxyFormat = texDesc.Format;
		}

		pooledProxySaved = live;
		live = {};
		live.texture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(pooledProxyTexture->resource);
		live.rtView = reinterpret_cast<REX::W32::ID3D11RenderTargetView*>(pooledProxyTexture->rtv);
		live.srView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(pooledProxyTexture->srv);
		live.uaView = reinterpret_cast<REX::W32::ID3D11UnorderedAccessView*>(pooledProxyTexture->uav);
		live.copyTexture = pooledProxySaved.copyTexture;
		live.copySRView = pooledProxySaved.copySRView;
		pooledProxySlot = slot;
		pooledProxyActive = true;
	}

	void Upscaling::ReleasePooledSSLRProxy()
	{
		if (!pooledProxyActive) {
			return;
		}
		pooledProxyActive = false;

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		const auto* targetIDs = GetRenderTargetIDs(rtMgr);

		const bool slotReused = rendererData && targetIDs && targetIDs[LogicalRenderTarget::kSSLRBlurH] != pooledProxySlot;
		if (slotReused) {
			F4R_Upscaling::g_logger->LogWarning("SSLR pooled slot moved while it was held: slot={} now={}",
				pooledProxySlot, targetIDs[LogicalRenderTarget::kSSLRBlurH]);
		}

		if (rendererData && pooledProxySlot < rendererData->renderTargets.size() && rendererData->renderTargets[pooledProxySlot].texture == reinterpret_cast<REX::W32::ID3D11Texture2D*>(pooledProxyTexture->resource)) {
			rendererData->renderTargets[pooledProxySlot] = pooledProxySaved;
		}
		pooledProxySaved = {};
	}

	void Upscaling::ReleasePooledSSLRTexture()
	{
		pooledProxyTexture.reset();
		pooledProxyWidth = 0;
		pooledProxyHeight = 0;
		pooledProxyFormat = DXGI_FORMAT_UNKNOWN;
	}

	void Upscaling::BeginSSLRPass()
	{
		if (sslrPassOpen) {
			return;
		}
		if (!EnterFullExtentPass(ProxyPass::SSLR, kProxySSLRCopyIn, false)) {
			return;
		}
		sslrPassOpen = true;
		PushUnitScreenTriangle();
	}

	void Upscaling::EndSSLRPass()
	{
		if (!sslrPassOpen) {
			return;
		}
		sslrPassOpen = false;
		PopUnitScreenTriangle();
		ExitFullExtentPass(ProxyPass::SSLR, kProxySSLRCopyOut);
	}
}

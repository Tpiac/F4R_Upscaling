#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/Device.hpp"

namespace F4R_Upscaling
{
	void Upscaling::AcquirePooledSSLRProxy()
	{
		if (!sslrPassOpen || pooledProxyActive) {
			return;
		}

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* device = GetRenderer();
		if (!rendererData || !device) {
			return;
		}

		const std::uint32_t slot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kSSRBlurred0);
		if (slot >= rendererData->renderTargets.size()) {
			return;
		}
		auto& live = rendererData->renderTargets[slot];
		if (!live.texture) {
			return;
		}

		D3D11_TEXTURE2D_DESC texDesc{};
		reinterpret_cast<ID3D11Texture2D*>(live.texture)->GetDesc(&texDesc);
		texDesc.Width = ScaledExtent(texDesc.Width, scaledTargetWidthRatio);
		texDesc.Height = ScaledExtent(texDesc.Height, scaledTargetHeightRatio);
		if (texDesc.Width < 1 || texDesc.Height < 1) {
			return;
		}

		if (!pooledProxyTexture || !pooledProxyTexture->resource || pooledProxyWidth != texDesc.Width || pooledProxyHeight != texDesc.Height || pooledProxyFormat != texDesc.Format) {
			ReleasePooledSSLRTexture();
			auto texture = std::make_unique<Texture2D>();
			if (!detail::CreateScaledProxyTexture(device, texDesc,
					reinterpret_cast<ID3D11RenderTargetView*>(live.rtView),
					reinterpret_cast<ID3D11ShaderResourceView*>(live.srView),
					reinterpret_cast<ID3D11UnorderedAccessView*>(live.uaView),
					texture->resource,
					texture->rtv,
					texture->srv,
					texture->uav,
					nullptr,
					false)) {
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
		const std::uint32_t sslrBlurHSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kSSRBlurred0);

		const bool slotReused = rendererData && sslrBlurHSlot != pooledProxySlot;
		if (slotReused) {
			F4R_Upscaling::g_logger->LogWarning("SSLR pooled slot moved while it was held: slot={} now={}",
				pooledProxySlot, sslrBlurHSlot);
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
		if (!OpenExtentPhase(ExtentPhase::Sslr, kProxySSLRCopyIn, false)) {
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
		CloseExtentPhase(kProxySSLRCopyOut);
	}
}

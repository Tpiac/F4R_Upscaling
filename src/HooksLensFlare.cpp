#include "PCH.hpp"
#include "Upscaling.hpp"
#include "HooksRuntime.hpp"

namespace
{
	using namespace RE;
	using namespace RE::BSGraphics;
	using namespace F4R_Upscaling;
	using LensFlare_ForceFullResDepthFunc = void(RE::NiCamera*);
	LensFlare_ForceFullResDepthFunc* g_originalLensFlare_ForceFullResDepth = nullptr;

	void Hook_LensFlare_ForceFullResDepth(RE::NiCamera* a_camera)
	{
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto& up = Upscaling::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		auto* device = GetRenderer();

		up.PopFlareDepth();

		if (up.upsclEnabled && up.currentScale < 0.999f) {
			if (rendererData && ctx && device) {
				auto& dst = rendererData->depthStencilTargets[DepthStencil::kMain];
				auto* srcTexture = dst.texture;

				if (srcTexture) {
					auto* copySRV = up.EnsureFlareDepthCopy(reinterpret_cast<REX::W32::ID3D11Device*>(device), srcTexture);

					if (copySRV) {
						auto* rCtx = reinterpret_cast<REX::W32::ID3D11DeviceContext*>(ctx);
						rCtx->CopyResource(reinterpret_cast<REX::W32::ID3D11Resource*>(up.flareDepthCopyTexture), static_cast<REX::W32::ID3D11Resource*>(srcTexture));

						auto* savedSRV = dst.srViewDepth;
						dst.srViewDepth = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(copySRV);
						up.BuildFlareDepth(rtMgr);
						dst.srViewDepth = savedSRV;
					}
				}
			}
		}

		const bool dynLow = (GetDynWidthRatio(rtMgr) != 1.0f || GetDynHeightRatio(rtMgr) != 1.0f);
		const bool need = dynLow && up.upsclEnabled && up.currentScale < 0.999f && up.flareValid && up.flareDepthTexture && up.flareDepthTexture->srv;
		if (need) {
			up.PushFlareDepth();
		}
		g_originalLensFlare_ForceFullResDepth(a_camera);
		up.PopFlareDepth();
	}
}

namespace F4R_Upscaling
{
	void InstallLensFlareForceFullResDepthHook()
	{
		{
			if (!g_originalLensFlare_ForceFullResDepth) {
				const auto addr = (IsAE() || IsNG())
					? REL::Relocation{ REL::Id<>{ 2317547 } }.GetAddress()
					: REL::Relocation{ REL::Id<>{ 676108 } }.GetAddress();
				g_originalLensFlare_ForceFullResDepth = reinterpret_cast<LensFlare_ForceFullResDepthFunc*>(addr);
				InstallDetour(
					reinterpret_cast<void**>(&g_originalLensFlare_ForceFullResDepth),
					reinterpret_cast<void*>(&Hook_LensFlare_ForceFullResDepth),
					"LensFlare_ForceFullResDepth");
			}
		}
	}
}


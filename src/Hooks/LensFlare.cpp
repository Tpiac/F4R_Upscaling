#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Hooks/Runtime.hpp"

namespace
{
	using namespace RE;
	using namespace RE::BSGraphics;
	using namespace F4R_Upscaling;
	using LensFlare_RenderFunc = void(RE::NiCamera*);
	LensFlare_RenderFunc* g_originalLensFlare_Render = nullptr;

	void Hook_LensFlare_Render(RE::NiCamera* a_camera)
	{
		auto& up = Upscaling::GetSingleton();
		const bool proxyPassOpen = up.scaledTargetsOverridden || up.sslrPassOpen || up.compositePassOpen;

		if (up.upsclEnabled && IsScaledScale(up.currentScale) && !proxyPassOpen && up.StageExtentDepth()) {
			g_originalLensFlare_Render(a_camera);
			up.UnstageExtentDepth();
			return;
		}

		g_originalLensFlare_Render(a_camera);
	}
}

namespace F4R_Upscaling
{
	void InstallLensFlareDepthOverrideHook()
	{
		{
			if (!g_originalLensFlare_Render) {
				const auto addr = (IsAE() || IsNG()) ? REL::Relocation{ REL::Id<>{ 2317547 } }.GetAddress() : REL::Relocation{ REL::Id<>{ 676108 } }.GetAddress();
				g_originalLensFlare_Render = reinterpret_cast<LensFlare_RenderFunc*>(addr);
				InstallDetour(
					reinterpret_cast<void**>(&g_originalLensFlare_Render),
					reinterpret_cast<void*>(&Hook_LensFlare_Render),
					"LensFlare_Render");
			}
		}
	}
}

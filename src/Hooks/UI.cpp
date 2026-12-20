#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Hooks/Runtime.hpp"

namespace
{
	using namespace RE;
	using namespace RE::BSGraphics;
	using namespace F4R_Upscaling;
	using PipboyMenu_RenderFunc = void(RE::Interface3D::Renderer*);
	PipboyMenu_RenderFunc* g_originalPipboyMenu_Render = nullptr;

	void Hook_PipboyMenu_Render(RE::Interface3D::Renderer* a_this)
	{
		if (!a_this) {
			if (g_originalPipboyMenu_Render) {
				g_originalPipboyMenu_Render(a_this);
			}
			return;
		}
		FullResRenderScope scope{ Upscaling::GetSingleton().upsclEnabled && IsScaledScale(Upscaling::GetSingleton().currentScale) && IsPipboyRenderTarget(*a_this) };
		if (g_originalPipboyMenu_Render) {
			g_originalPipboyMenu_Render(a_this);
		}
	}
}

namespace F4R_Upscaling
{
	void InstallPipboyMenuRenderHook()
	{
		{
			if (!g_originalPipboyMenu_Render) {
				const auto addr = IsOG() ? REL::Relocation{ REL::Id<>{ 1189309 } }.GetAddress() : REL::Relocation{ REL::Id<>{ 2222566 } }.GetAddress();
				g_originalPipboyMenu_Render = reinterpret_cast<PipboyMenu_RenderFunc*>(addr);
				InstallDetour(
					reinterpret_cast<void**>(&g_originalPipboyMenu_Render),
					reinterpret_cast<void*>(&Hook_PipboyMenu_Render),
					"PipboyMenu_Render");
			}
		}
	}
}

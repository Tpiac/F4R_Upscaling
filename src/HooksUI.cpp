#include "PCH.hpp"
#include "Upscaling.hpp"
#include "HooksRuntime.hpp"
#include <string_view>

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
		FullResRenderScope scope{ Upscaling::GetSingleton().upsclEnabled && Upscaling::GetSingleton().currentScale < 0.999f && IsPipboyRenderTarget(*a_this) && Upscaling::GetSingleton().settings.bPipboyMenu };
		if (g_originalPipboyMenu_Render) {
			g_originalPipboyMenu_Render(a_this);
		}
	}

	using Interface3D_CreateFunc = RE::Interface3D::Renderer*(
		const RE::BSFixedString&, RE::UI_DEPTH_PRIORITY, float, bool);
	Interface3D_CreateFunc* g_originalInterface3D_Create = nullptr;

	RE::Interface3D::Renderer* Hook_Interface3D_Create(
		const RE::BSFixedString& a_name,
		RE::UI_DEPTH_PRIORITY a_depth,
		float a_fov,
		bool a_alwaysRenderWhenEnabled)
	{
		auto* renderer = g_originalInterface3D_Create
			? g_originalInterface3D_Create(a_name, a_depth, a_fov, a_alwaysRenderWhenEnabled)
			: nullptr;
		if (renderer && Upscaling::GetSingleton().settings.method != Method::Off) {
			if (a_name == "Container3D") {
				renderer->postAA = true;
				renderer->useFullPremultAlpha = true;
			}
			else if (a_name == "WorkbenchItem3D" || a_name == "ExamineMenuItem3D") {
				renderer->postAA = Upscaling::GetSingleton().settings.bExamineMenu;
				renderer->useFullPremultAlpha = true;
			}
		}
		return renderer;
	}
}

namespace F4R_Upscaling
{
	void InstallPipboyMenuRenderHook()
	{
		{
			if (!g_originalPipboyMenu_Render) {
				const auto addr = IsOG()
					? REL::Relocation{ REL::Id<>{ 1189309 } }.GetAddress()
					: REL::Relocation{ REL::Id<>{ 2222566 } }.GetAddress();
				g_originalPipboyMenu_Render = reinterpret_cast<PipboyMenu_RenderFunc*>(addr);
				InstallDetour(
					reinterpret_cast<void**>(&g_originalPipboyMenu_Render),
					reinterpret_cast<void*>(&Hook_PipboyMenu_Render),
					"PipboyMenu_Render");
			}
		}
	}

	void InstallInterface3DRendererCreateHook()
	{
		{
			if (!g_originalInterface3D_Create) {
				const auto addr = REL::Relocation{ RE::ID::Interface3D::Create }.GetAddress();
				g_originalInterface3D_Create = reinterpret_cast<Interface3D_CreateFunc*>(addr);
				InstallDetour(
					reinterpret_cast<void**>(&g_originalInterface3D_Create),
					reinterpret_cast<void*>(&Hook_Interface3D_Create),
					"Interface3D_Renderer_Create");
			}
		}
	}
}

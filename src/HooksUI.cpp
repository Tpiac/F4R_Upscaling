#include "PCH.hpp"
#include "Upscaling.hpp"
#include "HooksRuntime.hpp"
#include <string_view>
#include <Detours.h>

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
		FullResRenderScope scope{ Upscaling::GetSingleton().upsclEnabled && Upscaling::GetSingleton().currentScale < 0.999f && IsPipboyRenderTarget(*a_this) };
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
		if (renderer && Upscaling::GetSingleton().settings.method != Method::Off &&
			(a_name == "WorkbenchItem3D" || a_name == "Container3D" || a_name == "ExamineMenuItem3D")) {
			renderer->postAA = true;
			renderer->useFullPremultAlpha = true;
		}
		return renderer;
	}
}

namespace F4R_Upscaling
{
	void InstallPipboyMenuRenderHook()
	{
		{
			std::uintptr_t hookAddr = IsOG()
				? REL::Relocation{ REL::Id<>{ 1189309 } }.GetAddress()
				: REL::Relocation{ REL::Id<>{ 2222566 } }.GetAddress();
			auto result = Detours::X64::DetourFunction(hookAddr, reinterpret_cast<std::uintptr_t>(&Hook_PipboyMenu_Render));
			g_originalPipboyMenu_Render = reinterpret_cast<PipboyMenu_RenderFunc*>(result);
			LogHookResult("PipboyMenu_Render", result);
		}
	}

	void InstallInterface3DRendererCreateHook()
	{
		{
			std::uintptr_t hookAddr = REL::Relocation{ RE::ID::Interface3D::Create }.GetAddress();
			auto result = Detours::X64::DetourFunction(hookAddr, reinterpret_cast<std::uintptr_t>(&Hook_Interface3D_Create));
			g_originalInterface3D_Create = reinterpret_cast<Interface3D_CreateFunc*>(result);
			LogHookResult("Interface3D_Renderer_Create", result);
		}
	}
}

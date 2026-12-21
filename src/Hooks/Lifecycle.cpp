#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Hooks/WorldTransformFix.hpp"
#include "Hooks/Runtime.hpp"

namespace
{
	using namespace RE;
	using namespace RE::BSGraphics;
	using namespace F4R_Upscaling;
	using Loading_ResetDynamicResolutionFunc = void();
	Loading_ResetDynamicResolutionFunc* g_originalLoading_ResetDynamicResolution = nullptr;

	void Hook_Loading_ResetDynamicResolution()
	{
		g_originalLoading_ResetDynamicResolution();

		auto& rtMgr = *RenderTargetManager::GetSingleton();
		DropDynamicResolutionToFullExtent(rtMgr);
		auto& up = Upscaling::GetSingleton();
		up.RequestReset();
		up.ReleaseHBAOCache();
		up.ReleaseScaledTargets();

		WorldTransformFix::RequestSceneSweep();
	}

	using ImageSpace_RestoreDynamicResolutionFunc = void(void*);
	ImageSpace_RestoreDynamicResolutionFunc* g_originalImageSpace_RestoreDynamicResolution = nullptr;

	void Hook_ImageSpace_RestoreDynamicResolution(void* a_this)
	{
		auto& up = Upscaling::GetSingleton();

		up.ReinstateVatsMask();

		if (up.scaledTargetsOverridden) {
			up.CancelExtentPhase();
		}
		if (up.hbaoActive) {
			up.ExitHBAO();
		}

		up.EnterUiScope();

		g_originalImageSpace_RestoreDynamicResolution(a_this);

		up.LeaveUiScope();
	}
}

namespace F4R_Upscaling
{
	void InstallLoadingResetDynamicResolutionHook()
	{
		auto addr = ResolveAddr(REL::Id<>{ 135719 }, 0x2BD, REL::Id<>{ 0x225209 }, 0x275);
		auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_Loading_ResetDynamicResolution), "Loading_ResetDynamicResolution", false);
		g_originalLoading_ResetDynamicResolution = reinterpret_cast<Loading_ResetDynamicResolutionFunc*>(result);
	}

	void InstallImageSpaceRestoreDynamicResolutionHook()
	{
		if (!g_originalImageSpace_RestoreDynamicResolution) {
			const auto addr = ResolveAddr(REL::Id<>{ 587723 }, 0, REL::Id<>{ 0x235FF2 }, 0);
			g_originalImageSpace_RestoreDynamicResolution = reinterpret_cast<ImageSpace_RestoreDynamicResolutionFunc*>(addr);
			InstallDetour(
				reinterpret_cast<void**>(&g_originalImageSpace_RestoreDynamicResolution),
				reinterpret_cast<void*>(&Hook_ImageSpace_RestoreDynamicResolution),
				"ImageSpace_RestoreDynamicResolution");
		}
	}
}

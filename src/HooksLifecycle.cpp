#include "PCH.hpp"
#include "Upscaling.hpp"
#include "WorldTransformFix.hpp"
#include "HooksRuntime.hpp"
#include <Detours.h>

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

		auto& rtMgr = RenderTargetManager::GetSingleton();
		SetGlobalDynamicRatio(rtMgr, 1.0f, 1.0f);
		GetSetCurrentViewportDefault()(&rtMgr);
		auto& up = Upscaling::GetSingleton();
		up.InvalidateFlareDepth();
		up.RequestReset();
		up.ReleaseHBAOCache();
		up.ReleaseScaledTargets();

		WorldTransformFix::RequestSceneSweep();
	}

	using ImageSpace_RestoreDynamicResolutionFunc = void(void*);
	ImageSpace_RestoreDynamicResolutionFunc* g_originalImageSpace_RestoreDynamicResolution = nullptr;

	void Hook_ImageSpace_RestoreDynamicResolution(void* a_this)
	{
		auto& rtMgr = RenderTargetManager::GetSingleton();
		auto& up = Upscaling::GetSingleton();
		const auto& state = State::GetSingleton();

		if (up.scaledTargetsOverridden) {
			up.AbortFullExtentPass();
		}
		if (up.hbaoActive) {
			up.ExitHBAO();
		}

		const bool needUpscale = up.upsclEnabled && up.currentScale < 0.999f;
		up.seamVisited = false;

		g_originalImageSpace_RestoreDynamicResolution(a_this);

		if (needUpscale && !up.seamVisited) {
			REX::LogWarning(
				"MissedSeam frame={} scale={:.3f} ratio={:.3f}/{:.3f}: upscale call site missed, recovering",
				state.frameCount, up.currentScale,
				GetDynWidthRatio(rtMgr), GetDynHeightRatio(rtMgr));
			up.Apply();
			up.savedWidthRatio = GetDynWidthRatio(rtMgr);
			up.savedHeightRatio = GetDynHeightRatio(rtMgr);
		}

		SetGlobalDynamicRatio(rtMgr, up.savedWidthRatio, up.savedHeightRatio);
		GetSetCurrentViewportDefault()(&rtMgr);
	}
}

namespace F4R_Upscaling
{
	void InstallLoadingResetDynamicResolutionHook()
	{
		{
			auto addr = ResolveAddr(0x1297BE0 + 0x2BD, 0x225209, 0x275);
			auto result = REL::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_Loading_ResetDynamicResolution));
			g_originalLoading_ResetDynamicResolution = reinterpret_cast<Loading_ResetDynamicResolutionFunc*>(result);
			LogHookResult("Loading_ResetDynamicResolution", result);
		}
	}

	void InstallImageSpaceRestoreDynamicResolutionHook()
	{
		{
			auto addr = ResolveAddr(0x2857110, 0x235FF2, 0);
			auto result = Detours::X64::DetourFunction(addr, reinterpret_cast<std::uintptr_t>(&Hook_ImageSpace_RestoreDynamicResolution));
			g_originalImageSpace_RestoreDynamicResolution = reinterpret_cast<ImageSpace_RestoreDynamicResolutionFunc*>(result);
			LogHookResult("ImageSpace_RestoreDynamicResolution", result);
		}
	}
}


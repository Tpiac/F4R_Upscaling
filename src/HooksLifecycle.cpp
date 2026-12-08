#include "PCH.hpp"
#include "Upscaling.hpp"
#include "WorldTransformFix.hpp"
#include "HooksRuntime.hpp"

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
		auto& rtMgr = *RenderTargetManager::GetSingleton();
		auto& up = Upscaling::GetSingleton();
		const auto& state = *State::GetSingleton();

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
			F4R_Upscaling::g_logger->LogWarning(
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
			auto addr = ResolveAddr(REL::Id<>{ 135719 }, 0x2BD, REL::Id<>{ 0x225209 }, 0x275);
			auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_Loading_ResetDynamicResolution));
			g_originalLoading_ResetDynamicResolution = reinterpret_cast<Loading_ResetDynamicResolutionFunc*>(result);
			LogHookResult("Loading_ResetDynamicResolution", result);
		}
	}

	void InstallImageSpaceRestoreDynamicResolutionHook()
	{
		{
			if (!g_originalImageSpace_RestoreDynamicResolution) {
				const auto addr = (IsAE() || IsNG())
					? REL::Relocation{ REL::Id<>{ 0x235FF2 } }.GetAddress()
					: REL::Relocation{ REL::Id<>{ 587723 } }.GetAddress();
				g_originalImageSpace_RestoreDynamicResolution = reinterpret_cast<ImageSpace_RestoreDynamicResolutionFunc*>(addr);
				InstallDetour(
					reinterpret_cast<void**>(&g_originalImageSpace_RestoreDynamicResolution),
					reinterpret_cast<void*>(&Hook_ImageSpace_RestoreDynamicResolution),
					"ImageSpace_RestoreDynamicResolution");
			}
		}
	}
}


#include "PCH.hpp"
#include "Upscaling.hpp"
#include "WorldTransformFix.hpp"
#include "HooksRuntime.hpp"

namespace
{
	using namespace RE;
	using namespace RE::BSGraphics;
	using namespace F4R_Upscaling;
	using PreRender_UpdateUpscStateFunc = void(RenderTargetManager*, void*, void*, void*, void*);
	PreRender_UpdateUpscStateFunc* g_originalPreRender_UpdateUpscState = nullptr;

	void Hook_PreRender_UpdateUpscState(RenderTargetManager* a_this, void* a_p2, void* a_p3, void* a_p4, void* a_p5)
	{
		WorldTransformFix::Update();

		EnsureFullScreenBlurHook();

		g_originalPreRender_UpdateUpscState(a_this, a_p2, a_p3, a_p4, a_p5);
		Upscaling::GetSingleton().Update();
	}

	using PostRender_UpscThenRestoreFullResFunc = void(RenderTargetManager*, bool);
	PostRender_UpscThenRestoreFullResFunc* g_originalPostRender_UpscThenRestoreFullRes = nullptr;

	void Hook_PostRender_UpscThenRestoreFullRes(RenderTargetManager* a_this, bool a_p2)
	{
		g_originalPostRender_UpscThenRestoreFullRes(a_this, a_p2);

		auto& up = Upscaling::GetSingleton();
		up.seamVisited = true;
		up.Apply();

		if (up.upsclEnabled && up.currentScale < 0.999f) {
			up.BuildFlareDepth(*a_this);
		}

		up.savedWidthRatio = GetDynWidthRatio(*a_this);
		up.savedHeightRatio = GetDynHeightRatio(*a_this);
		SetGlobalDynamicRatio(*a_this, 1.0f, 1.0f);
		GetSetCurrentViewportDefault()(a_this);
	}

	using SamplerState_OverrideMipBiasFunc = void(void*);
	SamplerState_OverrideMipBiasFunc* g_originalSamplerState_OverrideMipBias = nullptr;

	void Hook_SamplerState_OverrideMipBias(void* a_this)
	{
		Upscaling::GetSingleton().OverrideSamplerStates();
		g_originalSamplerState_OverrideMipBias(a_this);
		Upscaling::GetSingleton().ResetSamplerStates();
	}

	using SamplerState_RestoreMipBiasFunc = void(void*);
	SamplerState_RestoreMipBiasFunc* g_originalSamplerState_RestoreMipBias = nullptr;

	void Hook_SamplerState_RestoreMipBias(void* a_this)
	{
		Upscaling::GetSingleton().OverrideSamplerStates();
		g_originalSamplerState_RestoreMipBias(a_this);
		Upscaling::GetSingleton().ResetSamplerStates();
	}
}

namespace F4R_Upscaling
{
	void InstallPreRenderUpdateUpscStateHook()
	{
		{
			auto addr = ResolveAddr(REL::Id<>{ 984743 }, 0x14B, REL::Id<>{ 0x235FF1 }, 0x29F);
			auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_PreRender_UpdateUpscState));
			g_originalPreRender_UpdateUpscState = reinterpret_cast<PreRender_UpdateUpscStateFunc*>(result);
			LogHookResult("PreRender_UpdateUpscState", result);
		}
	}

	void InstallPostRenderUpscThenRestoreFullResHook()
	{
		{
			auto addr = ResolveAddr(REL::Id<>{ 587723 }, 0xE1, REL::Id<>{ 0x235FF2 }, 0xC5);
			auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_PostRender_UpscThenRestoreFullRes));
			g_originalPostRender_UpscThenRestoreFullRes = reinterpret_cast<PostRender_UpscThenRestoreFullResFunc*>(result);
			LogHookResult("PostRender_UpscThenRestoreFullRes", result);
		}
	}

	void InstallSamplerStateOverrideMipBiasHook()
	{
		{
			auto addr = ResolveAddr(REL::Id<>{ 984743 }, 0x17F, REL::Id<>{ 0x235FF1 }, 0x2E3);
			auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_SamplerState_OverrideMipBias));
			g_originalSamplerState_OverrideMipBias = reinterpret_cast<SamplerState_OverrideMipBiasFunc*>(result);
			LogHookResult("SamplerState_OverrideMipBias", result);
		}
	}

	void InstallSamplerStateRestoreMipBiasHook()
	{
		{
			auto addr = ResolveAddr(REL::Id<>{ 984743 }, 0x1C9, REL::Id<>{ 0x235FF1 }, 0x3A6);
			auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_SamplerState_RestoreMipBias));
			g_originalSamplerState_RestoreMipBias = reinterpret_cast<SamplerState_RestoreMipBiasFunc*>(result);
			LogHookResult("SamplerState_RestoreMipBias", result);
		}
	}

	void Upscaling::InvokeHBAODynRes(bool a_dynamic)
	{
		if (g_originalPostRender_UpscThenRestoreFullRes) {
			auto& rtMgr = *RenderTargetManager::GetSingleton();
			g_originalPostRender_UpscThenRestoreFullRes(&rtMgr, a_dynamic);
		}
	}
}


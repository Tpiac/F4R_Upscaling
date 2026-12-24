#include "PCH.hpp"

#include "Hooks.hpp"
#include "PreviousWorldFix.hpp"
#include "Upscaling/Upscaling.hpp"

#include <optional>

#include "REL/Hooks/Vft.hpp"

namespace
{
	using RE::ImageSpaceEffectTemporalAA;
	using RE::BSGraphics::RenderTargetManager;
	using namespace F4R_Upscaling;

	using TAA_OffWhileUpscFunc = bool(ImageSpaceEffectTemporalAA*);

	TAA_OffWhileUpscFunc* g_originalTAA_OffWhileUpsc = nullptr;
	std::optional<REL::Hooks::Vft<TAA_OffWhileUpscFunc>> g_vftTAA_OffWhileUpsc;

	using LensFlare_RenderFunc = void(RE::NiCamera*);
	LensFlare_RenderFunc* g_originalLensFlare_Render = nullptr;

	void Hook_LensFlare_Render(RE::NiCamera* a_camera)
	{
		auto& up = Upscaling::GetSingleton();
		const bool staged = up.StageDepthForFlare();
		g_originalLensFlare_Render(a_camera);
		if (staged) {
			up.UnstageDepthForFlare();
		}
	}

	bool Hook_TAA_OffWhileUpsc(ImageSpaceEffectTemporalAA* a_this)
	{
		auto& up = Upscaling::GetSingleton();
		const bool suppress = up.OwnsFrameState() && up.runOutcome.IsProviderOutputLatched();
		if (suppress) {
			return false;
		}
		return g_originalTAA_OffWhileUpsc(a_this);
	}

	constexpr std::uint32_t kEffectWorldCamera = static_cast<std::uint32_t>(
		RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_WORLD_CAMERA);
	constexpr std::uint32_t kEffectFullScreenColor = static_cast<std::uint32_t>(
		RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_FULLSCREEN_COLOR);

	using RenderEffectRangeFunc = void(void*, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);
	RenderEffectRangeFunc* g_originalRenderEffectRange = nullptr;

	void Hook_RenderEffectRange(void* a_this, std::uint32_t a_p2, std::uint32_t a_p3, std::uint32_t a_p4, std::uint32_t a_p5)
	{
		auto& up = Upscaling::GetSingleton();

		const bool fullRange = a_p2 == kEffectWorldCamera && a_p3 == kEffectFullScreenColor;
		up.frame.MarkSeamRangeEntered();

		if (fullRange) {
			up.RunSeamForRange();
		}
		g_originalRenderEffectRange(a_this, a_p2, a_p3, a_p4, a_p5);
		up.VATS.Reinstate();
	}

	using Hook_DeferredCompositeFunc = void(void*, std::uint32_t, bool);
	Hook_DeferredCompositeFunc* g_originalDeferredCompositeRenderPass = nullptr;
	Hook_DeferredCompositeFunc* g_originalDeferredCompositeFogPass = nullptr;
	using DeferredCompositeEndFunc = void(void*);
	DeferredCompositeEndFunc* g_originalDeferredCompositeEnd = nullptr;

	void Hook_DeferredCompositeRenderPass(void* a_this, std::uint32_t a_p2, bool a_p3)
	{
		auto& up = Upscaling::GetSingleton();

		const bool entered = up.BeginCompositePass(Upscaling::ExtentOverride::ExtentPhase::CompositePrimary);
		if (entered && up.extent.WillDeferredScatterRun()) {
			up.HoldCompositePass();
			g_originalDeferredCompositeRenderPass(a_this, a_p2, a_p3);
			return;
		}

		g_originalDeferredCompositeRenderPass(a_this, a_p2, a_p3);
		if (entered) {
			up.EndCompositePass();
		}
	}

	void Hook_DeferredCompositeFogPass(void* a_this, std::uint32_t a_p2, bool a_p3)
	{
		auto& up = Upscaling::GetSingleton();

		if (up.IsCompositePassHeld()) {
			up.ReassertCompositeOverride();
			g_originalDeferredCompositeFogPass(a_this, a_p2, a_p3);
			up.EndCompositePass();
			return;
		}

		const bool entered = up.BeginCompositePass(Upscaling::ExtentOverride::ExtentPhase::CompositeSecondary);
		g_originalDeferredCompositeFogPass(a_this, a_p2, a_p3);
		if (entered) {
			up.EndCompositePass();
		}
	}

	void Hook_DeferredCompositeEnd(void* a_desc)
	{
		auto& up = Upscaling::GetSingleton();
		if (up.IsCompositePassHeld()) {
			up.EndCompositePass();
		}
		g_originalDeferredCompositeEnd(a_desc);
	}

	using Loading_ResetDynamicResolutionFunc = void();
	Loading_ResetDynamicResolutionFunc* g_originalLoading_ResetDynamicResolution = nullptr;

	void Hook_Loading_ResetDynamicResolution()
	{
		g_originalLoading_ResetDynamicResolution();

		auto& rtMgr = *RenderTargetManager::GetSingleton();
		DropDynamicResolutionToFullExtent(rtMgr);
		auto& up = Upscaling::GetSingleton();
		up.RequestReset();
		up.HBAO.Release(up);
		up.ReleaseScaledTargets();

		PreviousWorldFix::RequestSceneSweep();
	}

	using ImageSpace_RestoreDynamicResolutionFunc = void(void*);
	ImageSpace_RestoreDynamicResolutionFunc* g_originalImageSpace_RestoreDynamicResolution = nullptr;

	void Hook_ImageSpace_RestoreDynamicResolution(void* a_this)
	{
		auto& up = Upscaling::GetSingleton();

		up.VATS.Reinstate();

		up.CancelProxyPasses();
		up.ExitHBAOIfActive();

		up.frame.EnterUi(up);

		g_originalImageSpace_RestoreDynamicResolution(a_this);

		up.frame.LeaveUi(up);
	}

	using PreRender_UpdateUpscStateFunc = void(RenderTargetManager*, void*, void*, void*, void*);
	PreRender_UpdateUpscStateFunc* g_originalPreRender_UpdateUpscState = nullptr;

	void Hook_PreRender_UpdateUpscState(RenderTargetManager* a_this, void* a_p2, void* a_p3, void* a_p4, void* a_p5)
	{
		auto& up = Upscaling::GetSingleton();

		PreviousWorldFix::Update();

		up.triangle.ReleaseHeldChainTriangle();

		g_originalPreRender_UpdateUpscState(a_this, a_p2, a_p3, a_p4, a_p5);
		up.Update();
	}

	using PostRender_FinishSeamBeforeUIFunc = void(RenderTargetManager*, bool);
	PostRender_FinishSeamBeforeUIFunc* g_originalPostRender_FinishSeamBeforeUI = nullptr;

	void Hook_PostRender_FinishSeamBeforeUI(RenderTargetManager* a_this, bool a_p2)
	{
		g_originalPostRender_FinishSeamBeforeUI(a_this, a_p2);

		auto& up = Upscaling::GetSingleton();
		up.runOutcome.FinishSeamBeforeUI(up);
	}

	using SamplerState_OverrideMipBiasFunc = void(void*);
	SamplerState_OverrideMipBiasFunc* g_originalSamplerState_OverrideMipBias = nullptr;

	void Hook_SamplerState_OverrideMipBias(void* a_this)
	{
		auto& up = Upscaling::GetSingleton();
		up.world.LatchCamera(up);
		up.sampler.Override(up);
		g_originalSamplerState_OverrideMipBias(a_this);
		up.sampler.Reset(up);
	}

	using SamplerState_RestoreMipBiasFunc = void(void*);
	SamplerState_RestoreMipBiasFunc* g_originalSamplerState_RestoreMipBias = nullptr;

	void Hook_SamplerState_RestoreMipBias(void* a_this)
	{
		auto& up = Upscaling::GetSingleton();
		up.sampler.Override(up);
		g_originalSamplerState_RestoreMipBias(a_this);
		up.sampler.Reset(up);
	}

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
		FullResRenderScope scope{ Upscaling::GetSingleton().IsUpscalerEnabled() && IsScaledScale(Upscaling::GetSingleton().CurrentScale()) && IsPipboyRenderTarget(*a_this) };
		if (g_originalPipboyMenu_Render) {
			g_originalPipboyMenu_Render(a_this);
		}
	}

	using SetViewportDefaultFunc = void(RE::BSGraphics::RenderTargetManager*, bool);
	SetViewportDefaultFunc* g_originalViewportDefault = nullptr;

	void Hook_DrawWorldBegin_ViewportDefault(RE::BSGraphics::RenderTargetManager* a_this, bool a_enabled)
	{
		auto& up = Upscaling::GetSingleton();
		g_originalViewportDefault(a_this, up.IsUpscalerEnabled() || a_enabled);
	}

	using UpdateTemporalDataFunc = void(RE::BSGraphics::State*);
	UpdateTemporalDataFunc* g_originalUpdateTemporalData = nullptr;

	void Hook_UpdateTemporalData(RE::BSGraphics::State* a_state)
	{
		auto& up = Upscaling::GetSingleton();
		up.ConsumeNativeFallback();
		up.runOutcome.ConfigureTemporalState(up);
		g_originalUpdateTemporalData(a_state);
	}

	bool CallsInto(std::uintptr_t a_callSite, std::uintptr_t a_target)
	{
		if (*reinterpret_cast<const std::uint8_t*>(a_callSite) != kCallOpcode) {
			return false;
		}
		const auto displacement = *reinterpret_cast<const std::int32_t*>(a_callSite + 1);
		return a_callSite + 5 + static_cast<std::ptrdiff_t>(displacement) == a_target;
	}
}

namespace F4R_Upscaling
{
	void InstallTAAOffWhileUpscHook()
	{
		if (!g_vftTAA_OffWhileUpsc) {
			g_vftTAA_OffWhileUpsc.emplace(
				"ImageSpaceEffectTemporalAA",
				RE::VTABLE::ImageSpaceEffectTemporalAA[0],
				8,
				&Hook_TAA_OffWhileUpsc,
				F4R_Upscaling::g_logger);
			g_vftTAA_OffWhileUpsc->Setup(**F4SE::GetTrampoline());
			g_vftTAA_OffWhileUpsc->Enable();
			g_originalTAA_OffWhileUpsc = g_vftTAA_OffWhileUpsc->get();
			if (!g_vftTAA_OffWhileUpsc->GetIsEnabled()) {
				LogHookResult("TAA_OffWhileUpsc", 0);
			}
		}
	}

	void InstallRenderEffectRangeHook()
	{
		auto addr = ResolveAddr(REL::Id<>{ 587723 }, 0x9F, REL::Id<>{ 0x235FF2 }, 0x83);
		auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_RenderEffectRange), "RenderEffectRange", false);
		g_originalRenderEffectRange = reinterpret_cast<RenderEffectRangeFunc*>(result);
	}

	void InstallLensFlareDepthOverrideHook()
	{
		if (!g_originalLensFlare_Render) {
			const auto addr = ResolveAddr(REL::Id<>{ 676108 }, 0, REL::Id<>{ 2317547 }, 0);
			g_originalLensFlare_Render = reinterpret_cast<LensFlare_RenderFunc*>(addr);
			InstallDetour(
				reinterpret_cast<void**>(&g_originalLensFlare_Render),
				reinterpret_cast<void*>(&Hook_LensFlare_Render),
				"LensFlare_Render");
		}
	}

	void InstallDeferredCompositeRenderPassHook()
	{
		auto addr = ResolveAddr(REL::Id<>{ 728427 }, 0x8DC, REL::Id<>{ 2318313 }, 0x915);
		auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_DeferredCompositeRenderPass), "Hook_DeferredCompositeRenderPass", false);
		g_originalDeferredCompositeRenderPass = reinterpret_cast<Hook_DeferredCompositeFunc*>(result);
	}

	void InstallDeferredCompositeFogPassHook()
	{
		if (IsOG()) {
			auto addr = GetOGAddr(REL::Id<>{ 728427 }, 0x989);
			auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_DeferredCompositeFogPass), "Hook_DeferredCompositeFogPass", false);
			g_originalDeferredCompositeFogPass = reinterpret_cast<Hook_DeferredCompositeFunc*>(result);
		}
	}

	void InstallDeferredCompositeEndHook()
	{
		if (IsOG()) {
			auto addr = GetOGAddr(REL::Id<>{ 728427 }, 0xA1E);
			auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_DeferredCompositeEnd), "Hook_DeferredCompositeEnd", true);
			g_originalDeferredCompositeEnd = reinterpret_cast<DeferredCompositeEndFunc*>(result);
		}
	}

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

	void InstallPreRenderUpdateUpscStateHook()
	{
		auto addr = ResolveAddr(REL::Id<>{ 984743 }, 0x14B, REL::Id<>{ 0x235FF1 }, 0x29F);
		auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_PreRender_UpdateUpscState), "PreRender_UpdateUpscState", false);
		g_originalPreRender_UpdateUpscState = reinterpret_cast<PreRender_UpdateUpscStateFunc*>(result);
	}

	void InstallPostRenderFinishSeamBeforeUIHook()
	{
		auto addr = ResolveAddr(REL::Id<>{ 587723 }, 0xE1, REL::Id<>{ 0x235FF2 }, 0xC5);
		auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_PostRender_FinishSeamBeforeUI), "PostRender_FinishSeamBeforeUI", false);
		g_originalPostRender_FinishSeamBeforeUI = reinterpret_cast<PostRender_FinishSeamBeforeUIFunc*>(result);
	}

	void InstallSamplerStateOverrideMipBiasHook()
	{
		auto addr = ResolveAddr(REL::Id<>{ 984743 }, 0x17F, REL::Id<>{ 0x235FF1 }, 0x2E3);
		auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_SamplerState_OverrideMipBias), "SamplerState_OverrideMipBias", false);
		g_originalSamplerState_OverrideMipBias = reinterpret_cast<SamplerState_OverrideMipBiasFunc*>(result);
	}

	void InstallSamplerStateRestoreMipBiasHook()
	{
		auto addr = ResolveAddr(REL::Id<>{ 984743 }, 0x1C9, REL::Id<>{ 0x235FF1 }, 0x3A6);
		auto result = InstallCallHook(addr, reinterpret_cast<void*>(&Hook_SamplerState_RestoreMipBias), "SamplerState_RestoreMipBias", false);
		g_originalSamplerState_RestoreMipBias = reinterpret_cast<SamplerState_RestoreMipBiasFunc*>(result);
	}

	void InstallPipboyMenuRenderHook()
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

	void InstallDrawWorldBeginHooks()
	{
		const auto viewportCall = ResolveAddr(RE::ID::DrawWorld::Begin, 0x26, RE::ID::DrawWorld::Begin, 0x26);
		const auto viewportTarget = REL::Relocation{ RE::ID::BSGraphics::RenderTargetManager::SetUseDynamicResolutionViewportAsDefaultViewport }.GetAddress();
		if (CallsInto(viewportCall, viewportTarget)) {
			auto result = InstallCallHook(viewportCall, reinterpret_cast<void*>(&Hook_DrawWorldBegin_ViewportDefault), "DrawWorldBegin_ViewportDefault", false);
			g_originalViewportDefault = reinterpret_cast<SetViewportDefaultFunc*>(result);
		}
		else {
			F4R_Upscaling::g_logger->LogWarning(
				"DrawWorldBegin_ViewportDefault: call site 0x{:X} does not target the expected function; skipping",
				viewportCall);
		}

		const auto temporalCall = ResolveAddr(RE::ID::DrawWorld::Begin, 0x3C1, RE::ID::DrawWorld::Begin, 0x38C);
		const auto temporalTarget = REL::Relocation{ RE::ID::BSGraphics::State::UpdateTemporalData }.GetAddress();
		if (CallsInto(temporalCall, temporalTarget)) {
			auto result = InstallCallHook(temporalCall, reinterpret_cast<void*>(&Hook_UpdateTemporalData), "DrawWorldBegin_UpdateTemporalData", false);
			g_originalUpdateTemporalData = reinterpret_cast<UpdateTemporalDataFunc*>(result);
		}
		else {
			F4R_Upscaling::g_logger->LogWarning(
				"DrawWorldBegin_UpdateTemporalData: call site 0x{:X} does not target the expected function; skipping",
				temporalCall);
		}
	}

	void Upscaling::InstallHooks()
	{
		InstallTAAOffWhileUpscHook();

		InstallPreRenderUpdateUpscStateHook();

		InstallPostRenderFinishSeamBeforeUIHook();

		InstallSamplerStateOverrideMipBiasHook();

		InstallSamplerStateRestoreMipBiasHook();

		InstallRenderEffectRangeHook();

		InstallDeferredCompositeRenderPassHook();

		InstallDeferredCompositeFogPassHook();

		InstallDeferredCompositeEndHook();

		InstallLoadingResetDynamicResolutionHook();

		InstallImageSpaceRestoreDynamicResolutionHook();

		InstallLensFlareDepthOverrideHook();

		InstallHBAORenderHook();

		InstallSSLRSetRayStartHook();

		InstallSSRLAcquireBlurHHook();

		InstallSSRLReleaseBlurHHook();

		InstallPipboyMenuRenderHook();

		InstallDrawWorldBeginHooks();
	}
}

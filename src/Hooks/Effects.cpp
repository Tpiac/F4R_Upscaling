#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Hooks/Runtime.hpp"

#include <optional>

#include "REL/Hooks/Vft.hpp"

namespace
{
	using namespace RE;
	using namespace RE::BSGraphics;
	using namespace F4R_Upscaling;
	using TAA_OffWhileUpscFunc = bool(ImageSpaceEffectTemporalAA*);

	TAA_OffWhileUpscFunc* g_originalTAA_OffWhileUpsc = nullptr;
	std::optional<REL::Hooks::Vft<TAA_OffWhileUpscFunc>> g_vftTAA_OffWhileUpsc;

	using LensFlare_RenderFunc = void(RE::NiCamera*);
	LensFlare_RenderFunc* g_originalLensFlare_Render = nullptr;

	void Hook_LensFlare_Render(RE::NiCamera* a_camera)
	{
		auto& up = Upscaling::GetSingleton();
		const bool proxyPassOpen = up.scaledTargetsOverridden || up.sslrPassOpen || up.compositePassOpen;
		const bool staged = up.upsclEnabled && IsScaledScale(up.currentScale) && !proxyPassOpen && up.StageExtentDepth();
		g_originalLensFlare_Render(a_camera);
		if (staged) {
			up.UnstageExtentDepth();
		}
	}

	bool Hook_TAA_OffWhileUpsc(ImageSpaceEffectTemporalAA* a_this)
	{
		auto& up = Upscaling::GetSingleton();
		const bool suppress = up.OwnsFrameState() && up.providerOutputLatched;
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
		up.seamRangeHookEntered = true;

		if (fullRange) {
			up.RunSeamForRange();
		}
		g_originalRenderEffectRange(a_this, a_p2, a_p3, a_p4, a_p5);
		up.ReinstateVatsMask();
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
}

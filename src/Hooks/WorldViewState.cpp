#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Hooks/Runtime.hpp"

namespace
{
	using namespace RE;
	using namespace RE::BSGraphics;
	using namespace F4R_Upscaling;

	using SetViewportDefaultFunc = void(RE::BSGraphics::RenderTargetManager*, bool);
	SetViewportDefaultFunc* g_originalViewportDefault = nullptr;

	void Hook_DrawWorldBegin_ViewportDefault(RE::BSGraphics::RenderTargetManager* a_this, bool a_enabled)
	{
		auto& up = Upscaling::GetSingleton();
		g_originalViewportDefault(a_this, up.upsclEnabled || a_enabled);
	}

	using UpdateTemporalDataFunc = void(RE::BSGraphics::State*);
	UpdateTemporalDataFunc* g_originalUpdateTemporalData = nullptr;

	void Hook_UpdateTemporalData(RE::BSGraphics::State* a_state)
	{
		auto& up = Upscaling::GetSingleton();
		if (up.nativeFallbackPending) {
			up.nativeFallbackPending = false;
			up.nativeFallbackLatched = true;
			up.ReleaseFrameStateToNative();
		}
		up.ConfigureTemporalState();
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
	void InstallDrawWorldBeginHooks()
	{
		const auto viewportCall = ResolveAddr(RE::ID::DrawWorld::Begin, 0x26, RE::ID::DrawWorld::Begin, 0x26);
		const auto viewportTarget = REL::Relocation{ RE::ID::BSGraphics::RenderTargetManager::SetUseDynamicResolutionViewportAsDefaultViewport }.GetAddress();
		if (CallsInto(viewportCall, viewportTarget)) {
			auto result = F4SE::GetTrampoline()->WriteCall5(viewportCall, reinterpret_cast<std::uintptr_t>(&Hook_DrawWorldBegin_ViewportDefault));
			g_originalViewportDefault = reinterpret_cast<SetViewportDefaultFunc*>(result);
			LogHookResult("DrawWorldBegin_ViewportDefault", result);
		}
		else {
			F4R_Upscaling::g_logger->LogWarning(
				"DrawWorldBegin_ViewportDefault: call site 0x{:X} does not target the expected function; skipping",
				viewportCall);
		}

		const auto temporalCall = ResolveAddr(RE::ID::DrawWorld::Begin, 0x3C1, RE::ID::DrawWorld::Begin, 0x38C);
		const auto temporalTarget = REL::Relocation{ RE::ID::BSGraphics::State::UpdateTemporalData }.GetAddress();
		if (CallsInto(temporalCall, temporalTarget)) {
			auto result = F4SE::GetTrampoline()->WriteCall5(temporalCall, reinterpret_cast<std::uintptr_t>(&Hook_UpdateTemporalData));
			g_originalUpdateTemporalData = reinterpret_cast<UpdateTemporalDataFunc*>(result);
			LogHookResult("DrawWorldBegin_UpdateTemporalData", result);
		}
		else {
			F4R_Upscaling::g_logger->LogWarning(
				"DrawWorldBegin_UpdateTemporalData: call site 0x{:X} does not target the expected function; skipping",
				temporalCall);
		}
	}
}

#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Hooks.hpp"

namespace
{
	using namespace F4R_Upscaling;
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
}

namespace F4R_Upscaling
{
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
}

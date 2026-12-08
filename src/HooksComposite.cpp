#include "PCH.hpp"
#include "Upscaling.hpp"
#include "HooksRuntime.hpp"

namespace
{
	using namespace RE;
	using namespace RE::BSGraphics;
	using namespace F4R_Upscaling;
	using Hook_DeferredCompositeFunc = void(void*, std::uint32_t, bool);
	Hook_DeferredCompositeFunc* g_originalDeferredCompositeRenderPass = nullptr;
	Hook_DeferredCompositeFunc* g_originalDeferredCompositeFogPass = nullptr;
	using DeferredCompositeEndFunc = void(void*);
	DeferredCompositeEndFunc* g_originalDeferredCompositeEnd = nullptr;

	void Hook_DeferredCompositeRenderPass(void* a_this, std::uint32_t a_p2, bool a_p3)
	{
		auto& up = Upscaling::GetSingleton();

		if (up.WillDeferredScatterRun()) {
			const bool entered = up.EnterFullExtentPass(Upscaling::ProxyPass::CompositeA,
				Upscaling::kProxyCompositeCopyIn, false);
			if (entered) {
				up.compositePassOpen = true;
				g_originalDeferredCompositeRenderPass(a_this, a_p2, a_p3);
				up.pendingObservedMask |= up.ObserveBoundProxySRVs(false);
				return;
			}
		}

		const bool entered = up.EnterFullExtentPass(Upscaling::ProxyPass::CompositeA,
			Upscaling::kProxyCompositeCopyIn, false);
		g_originalDeferredCompositeRenderPass(a_this, a_p2, a_p3);
		if (entered) {
			up.ExitFullExtentPass(Upscaling::ProxyPass::CompositeA, Upscaling::kProxyCompositeCopyOut);
		}
	}

	void Hook_DeferredCompositeFogPass(void* a_this, std::uint32_t a_p2, bool a_p3)
	{
		auto& up = Upscaling::GetSingleton();

		if (up.compositePassOpen) {
			up.ReapplyFullExtentOverride();
			g_originalDeferredCompositeFogPass(a_this, a_p2, a_p3);
			up.ExitFullExtentPass(Upscaling::ProxyPass::CompositeA, Upscaling::kProxyCompositeCopyOut);
			up.compositePassOpen = false;
			return;
		}

		const bool entered = up.EnterFullExtentPass(Upscaling::ProxyPass::CompositeB,
			Upscaling::kProxyCompositeCopyIn, false);
		g_originalDeferredCompositeFogPass(a_this, a_p2, a_p3);
		if (entered) {
			up.ExitFullExtentPass(Upscaling::ProxyPass::CompositeB, Upscaling::kProxyCompositeCopyOut);
		}
	}

	void Hook_DeferredCompositeEnd(void* a_desc)
	{
		auto& up = Upscaling::GetSingleton();
		if (up.compositePassOpen) {
			up.ExitFullExtentPass(Upscaling::ProxyPass::CompositeA, Upscaling::kProxyCompositeCopyOut);
			up.compositePassOpen = false;
		}
		g_originalDeferredCompositeEnd(a_desc);
	}
}

namespace F4R_Upscaling
{
	void InstallDeferredCompositeRenderPassHook()
	{
		{
			if (IsOG()) {
				auto addr = GetOGAddr(REL::Id<>{ 728427 }, 0x8DC);
				auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_DeferredCompositeRenderPass));
				g_originalDeferredCompositeRenderPass = reinterpret_cast<Hook_DeferredCompositeFunc*>(result);
				LogHookResult("Hook_DeferredCompositeRenderPass", result);
			}
		}
	}

	void InstallDeferredCompositeFogPassHook()
	{
		{
			if (IsOG()) {
				auto addr = GetOGAddr(REL::Id<>{ 728427 }, 0x989);
				auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_DeferredCompositeFogPass));
				g_originalDeferredCompositeFogPass = reinterpret_cast<Hook_DeferredCompositeFunc*>(result);
				LogHookResult("Hook_DeferredCompositeFogPass", result);
			}
		}
	}

	void InstallDeferredCompositeEndHook()
	{
		{
			if (IsOG()) {
				auto addr = GetOGAddr(REL::Id<>{ 728427 }, 0xA1E);
				bool hooked = false;
				if (*reinterpret_cast<std::uint8_t*>(addr) == 0xE8) {
					auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_DeferredCompositeEnd));
					g_originalDeferredCompositeEnd = reinterpret_cast<DeferredCompositeEndFunc*>(result);
					hooked = result != 0;
				}
				LogHookResult("Hook_DeferredCompositeEnd", hooked ? 1 : 0);
			}
		}
	}
}


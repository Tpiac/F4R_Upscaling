#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Hooks/Runtime.hpp"

namespace
{
	using namespace RE;
	using namespace RE::BSGraphics;
	using namespace F4R_Upscaling;
	using HBAO_RenderFunc = void(void*);
	HBAO_RenderFunc* g_originalHBAO_Render = nullptr;

	void Hook_HBAO_Render(void* a_this)
	{
		auto& up = Upscaling::GetSingleton();
		const bool entered = up.EnterHBAO();
		g_originalHBAO_Render(a_this);
		if (entered) {
			up.ExitHBAO();
		}
	}
}

namespace F4R_Upscaling
{
	void InstallHBAORenderHook()
	{
		{
			bool hbaoHooked = false;
			auto addr = ResolveAddr(REL::Id<>{ 984743 }, 0x1BA, REL::Id<>{ 0x235FF1 }, 0x397);
			if (*reinterpret_cast<std::uint8_t*>(addr) == kCallOpcode) {
				auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_HBAO_Render));
				g_originalHBAO_Render = reinterpret_cast<HBAO_RenderFunc*>(result);
				hbaoHooked = (result != 0);
			}
			LogHookResult("NVHBAO", hbaoHooked ? 1 : 0);
		}
	}
}

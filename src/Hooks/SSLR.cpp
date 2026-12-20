#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Hooks/Runtime.hpp"

namespace
{
	using namespace RE;
	using namespace RE::BSGraphics;
	using namespace F4R_Upscaling;
	using SSLR_SetCurrentRenderTargetFunc = void(RE::BSGraphics::RenderTargetManager*, std::int32_t, std::int32_t, RE::BSGraphics::SetRenderTargetMode);
	SSLR_SetCurrentRenderTargetFunc* g_originalSSLR_SetCurrentRenderTarget = nullptr;

	void Hook_SSLR_SetRayStart(RE::BSGraphics::RenderTargetManager* a_this, std::int32_t a_slot, std::int32_t a_logicalID, RE::BSGraphics::SetRenderTargetMode a_mode)
	{
		if (a_slot == 0 && a_logicalID == static_cast<std::int32_t>(RE::BSGraphics::RenderTargetID::kSSRPrepass)) {
			Upscaling::GetSingleton().BeginSSLRPass();
		}
		g_originalSSLR_SetCurrentRenderTarget(a_this, a_slot, a_logicalID, a_mode);
	}

	using SSLR_AcquireRenderTargetFunc = void(RE::BSGraphics::RenderTargetManager*, std::int32_t);
	SSLR_AcquireRenderTargetFunc* g_originalSSLR_AcquireRenderTarget = nullptr;

	void Hook_SSLR_AcquireBlurH(RE::BSGraphics::RenderTargetManager* a_this, std::int32_t a_logicalID)
	{
		g_originalSSLR_AcquireRenderTarget(a_this, a_logicalID);
		if (a_logicalID == static_cast<std::int32_t>(RE::BSGraphics::RenderTargetID::kSSRBlurred0)) {
			Upscaling::GetSingleton().AcquirePooledSSLRProxy();
		}
	}

	using SSLR_ReleaseRenderTargetFunc = void(RE::BSGraphics::RenderTargetManager*, std::int32_t);
	SSLR_ReleaseRenderTargetFunc* g_originalSSLR_ReleaseRenderTarget = nullptr;

	void Hook_SSLR_ReleaseBlurH(RE::BSGraphics::RenderTargetManager* a_this, std::int32_t a_logicalID)
	{
		auto& up = Upscaling::GetSingleton();
		if (a_logicalID == static_cast<std::int32_t>(RE::BSGraphics::RenderTargetID::kSSRBlurred0)) {
			up.ReleasePooledSSLRProxy();
			up.EndSSLRPass();
		}
		g_originalSSLR_ReleaseRenderTarget(a_this, a_logicalID);
	}
}

namespace F4R_Upscaling
{
	void InstallSSLRSetRayStartHook()
	{
		{
			bool hooked = false;
			auto addr = ResolveAddr(REL::Id<>{ 728427 }, 0x3D9, REL::Id<>{ 0x235FF2 }, -0x1F60 + 0x3EE);
			if (*reinterpret_cast<std::uint8_t*>(addr) == kCallOpcode) {
				auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_SSLR_SetRayStart));
				g_originalSSLR_SetCurrentRenderTarget = reinterpret_cast<SSLR_SetCurrentRenderTargetFunc*>(result);
				hooked = result != 0;
			}
			LogHookResult("SSLR_SetCurrentRenderTarget", hooked ? 1 : 0);
		}
	}

	void InstallSSRLAcquireBlurHHook()
	{
		{
			bool hooked = false;
			auto addr = ResolveAddr(REL::Id<>{ 728427 }, 0x5FB, REL::Id<>{ 0x235FF2 }, -0x1F60 + 0x60E);
			if (*reinterpret_cast<std::uint8_t*>(addr) == kCallOpcode) {
				auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_SSLR_AcquireBlurH));
				g_originalSSLR_AcquireRenderTarget = reinterpret_cast<SSLR_AcquireRenderTargetFunc*>(result);
				hooked = result != 0;
			}
			LogHookResult("SSLR_AcquireRenderTarget", hooked ? 1 : 0);
		}
	}

	void InstallSSRLReleaseBlurHHook()
	{
		{
			bool hooked = false;
			auto addr = ResolveAddr(REL::Id<>{ 728427 }, 0x6BA, REL::Id<>{ 0x235FF2 }, -0x1F60 + 0x6C3);
			if (*reinterpret_cast<std::uint8_t*>(addr) == kCallOpcode) {
				auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_SSLR_ReleaseBlurH));
				g_originalSSLR_ReleaseRenderTarget = reinterpret_cast<SSLR_ReleaseRenderTargetFunc*>(result);
				hooked = result != 0;
			}
			LogHookResult("SSLR_ReleaseRenderTarget", hooked ? 1 : 0);
		}
	}
}

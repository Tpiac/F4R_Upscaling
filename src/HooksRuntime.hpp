#pragma once

#include <detours/detours.h>

namespace
{
	using namespace RE;
	using namespace RE::BSGraphics;
	using namespace F4R_Upscaling;

	inline std::uintptr_t GetAEAddr(const REL::IId& a_aeId, std::ptrdiff_t a_aeSub = 0)
	{
		return REL::Relocation{ a_aeId, a_aeSub }.GetAddress();
	}

	inline std::uintptr_t GetOGAddr(const REL::IId& a_ogId, std::ptrdiff_t a_ogSub = 0)
	{
		return REL::Relocation{ a_ogId, a_ogSub }.GetAddress();
	}

	inline std::uintptr_t ResolveAddr(const REL::IId& a_ogId, std::ptrdiff_t a_ogSub,
	                                  const REL::IId& a_aeId, std::ptrdiff_t a_aeSub)
	{
		if (IsAE() || IsNG()) {
			return GetAEAddr(a_aeId, a_aeSub);
		}
		return GetOGAddr(a_ogId, a_ogSub);
	}

	inline void LogHookResult(std::string_view a_name, std::uintptr_t a_original)
	{
		if (!a_original) {
			F4R_Upscaling::g_logger->LogWarning("{} FAILED", a_name);
		}
	}

	inline LONG InstallDetour(void** a_func, void* a_thunk, const char* a_name)
	{
		LONG result = DetourTransactionBegin();
		if (result == NO_ERROR) {
			result = DetourUpdateThread(GetCurrentThread());
			if (result == NO_ERROR) {
				result = DetourAttach(a_func, a_thunk);
			}
			if (result == NO_ERROR) {
				result = DetourTransactionCommit();
			}
			else {
				DetourTransactionAbort();
			}
		}
		else {
			DetourTransactionAbort();
		}
		if (result != NO_ERROR && F4R_Upscaling::g_logger) {
			F4R_Upscaling::g_logger->LogError("Detours failed to hook {} (error {})", a_name, result);
		}
		return result;
	}
}

namespace F4R_Upscaling
{
	void EnsureFullScreenBlurHook();

	void InstallTAAOffWhileUpscHook();
	void InstallPreRenderUpdateUpscStateHook();
	void InstallPostRenderUpscThenRestoreFullResHook();
	void InstallSamplerStateOverrideMipBiasHook();
	void InstallSamplerStateRestoreMipBiasHook();
	void InstallEffectsPreserveJitterHook();
	void InstallDeferredCompositeRenderPassHook();
	void InstallDeferredCompositeFogPassHook();
	void InstallDeferredCompositeEndHook();
	void InstallLoadingResetDynamicResolutionHook();
	void InstallImageSpaceRestoreDynamicResolutionHook();
	void InstallLensFlareForceFullResDepthHook();
	void InstallVatsTargetSetPixelConstantHook();
	void InstallHBAORenderHook();
	void InstallSSLRSetRayStartHook();
	void InstallSSRLAcquireBlurHHook();
	void InstallSSRLReleaseBlurHHook();
	void InstallPipboyMenuRenderHook();
	void InstallInterface3DRendererCreateHook();
}

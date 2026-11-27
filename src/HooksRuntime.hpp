#pragma once

namespace
{
	using namespace RE;
	using namespace RE::BSGraphics;
	using namespace F4R_Upscaling;

	inline std::uintptr_t GetAEAddr(std::uintptr_t a_aeID, std::ptrdiff_t a_subOffset)
	{
		return REL::Relocation{ REL::Id<>{ a_aeID } }.GetAddress() + a_subOffset;
	}

	inline std::uintptr_t GetOGAddr(std::uintptr_t a_ogRVA)
	{
		return REL::Module::GetSingleton()->GetBaseAddress() + a_ogRVA;
	}

	inline std::uintptr_t ResolveAddr(std::uintptr_t a_ogRVA, std::uintptr_t a_aeID, std::ptrdiff_t a_aeSub)
	{
		if (IsAE() || IsNG()) {
			return GetAEAddr(a_aeID, a_aeSub);
		}
		return GetOGAddr(a_ogRVA);
	}

	inline void LogHookResult(std::string_view a_name, std::uintptr_t a_original)
	{
		if (!a_original) {
			REX::LogWarning("{} FAILED", a_name);
		}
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

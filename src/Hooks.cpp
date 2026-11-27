#include "PCH.hpp"
#include "HooksRuntime.hpp"
#include "Upscaling.hpp"

namespace F4R_Upscaling
{
	void Upscaling::InstallHooks()
	{
		InstallTAAOffWhileUpscHook();

		InstallPreRenderUpdateUpscStateHook();

		InstallPostRenderUpscThenRestoreFullResHook();

		InstallSamplerStateOverrideMipBiasHook();

		InstallSamplerStateRestoreMipBiasHook();

		InstallEffectsPreserveJitterHook();

		InstallDeferredCompositeRenderPassHook();

		InstallDeferredCompositeFogPassHook();

		InstallDeferredCompositeEndHook();

		InstallLoadingResetDynamicResolutionHook();

		InstallImageSpaceRestoreDynamicResolutionHook();

		InstallLensFlareForceFullResDepthHook();

		InstallVatsTargetSetPixelConstantHook();

		InstallHBAORenderHook();

		InstallSSLRSetRayStartHook();

		InstallSSRLAcquireBlurHHook();

		InstallSSRLReleaseBlurHHook();

		InstallPipboyMenuRenderHook();

		InstallInterface3DRendererCreateHook();
	}
}

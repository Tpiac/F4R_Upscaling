#include "PCH.hpp"
#include "Hooks/Runtime.hpp"
#include "Upscaling/Upscaling.hpp"

namespace F4R_Upscaling
{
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

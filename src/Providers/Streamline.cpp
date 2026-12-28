#include "Providers/Streamline.hpp"
#include "PCH.hpp"
#include "Platform.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Hooks.hpp"

#if F4R_HAS_STREAMLINE
#include <sl_matrix_helpers.h>

namespace F4R_Upscaling
{
	Streamline& Streamline::GetSingleton()
	{
		static Streamline instance;
		return instance;
	}

	namespace
	{
		constexpr std::uint32_t kNvidiaVendorId = 0x10DE;

		void BridgeStreamlineLog(sl::LogType a_type, const char* a_msg)
		{
			switch (a_type) {
				case sl::LogType::eError:
					F4R_Upscaling::g_logger->LogError("[SL]: {}", a_msg);
					break;
				case sl::LogType::eWarn:
					F4R_Upscaling::g_logger->LogWarning("[SL]: {}", a_msg);
					break;
				default:
					break;
			}
		}

		sl::float4x4 ToStreamlineMatrix(const float* a_mat)
		{
			sl::float4x4 result;
			for (int i = 0; i < 4; ++i) {
				const float* row = a_mat + i * 4;
				result[i] = sl::float4(row[0], row[1], row[2], row[3]);
			}
			return result;
		}

		sl::float3 ToStreamlineFloat3(const float* a_v)
		{
			return sl::float3(a_v[0], a_v[1], a_v[2]);
		}

		std::optional<sl::DLSSMode> MapQualityToDLSSMode(QualityMode a_qualityMode) noexcept
		{
			switch (a_qualityMode) {
				case QualityMode::Native:
					return sl::DLSSMode::eDLAA;
				case QualityMode::Quality:
					return sl::DLSSMode::eMaxQuality;
				case QualityMode::Balanced:
					return sl::DLSSMode::eBalanced;
				case QualityMode::Performance:
					return sl::DLSSMode::eMaxPerformance;
			}
			return std::nullopt;
		}

		using CreateDeviceAndSwapChainFunc = HRESULT(WINAPI*)(
			IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
			const D3D_FEATURE_LEVEL*, UINT, UINT,
			const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**,
			D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

		CreateDeviceAndSwapChainFunc g_originalCreateDeviceAndSwapChain = nullptr;

		bool CallsImportStub(std::uintptr_t a_site, std::uintptr_t a_target)
		{
			if (*reinterpret_cast<const std::uint8_t*>(a_site) != kCallOpcode) {
				return false;
			}
			const auto displacement = *reinterpret_cast<const std::int32_t*>(a_site + 1);
			return a_site + 5 + static_cast<std::ptrdiff_t>(displacement) == a_target;
		}

		HRESULT WINAPI Hook_CreateDeviceAndSwapChain(
			IDXGIAdapter* a_adapter, D3D_DRIVER_TYPE a_driverType, HMODULE a_software, UINT a_flags,
			const D3D_FEATURE_LEVEL* a_featureLevels, UINT a_featureLevelsCount, UINT a_sdkVersion,
			const DXGI_SWAP_CHAIN_DESC* a_swapChainDesc, IDXGISwapChain** a_swapChain, ID3D11Device** a_device,
			D3D_FEATURE_LEVEL* a_featureLevel, ID3D11DeviceContext** a_immediateContext)
		{
			HRESULT hr = g_originalCreateDeviceAndSwapChain(
				a_adapter, a_driverType, a_software, a_flags,
				a_featureLevels, a_featureLevelsCount, a_sdkVersion,
				a_swapChainDesc, a_swapChain, a_device,
				a_featureLevel, a_immediateContext);

			if (SUCCEEDED(hr)) {
				auto& streamline = Streamline::GetSingleton();
				if (streamline.interposer.IsValid()) {
					streamline.Initialize();

					if (!g_enbLoaded && a_swapChain) {
						slUpgradeInterface(reinterpret_cast<void**>(a_swapChain));
					}

					if (a_device && *a_device) {
						slSetD3DDevice(*a_device);
					}

					streamline.ProbeDLSSSupport(a_adapter);

					streamline.BindStreamlineFunctions();
				}
			}

			return hr;
		}
	}

	void Streamline::LoadStreamlineInterposer()
	{
		const auto interposerPath = Platform::ModuleDirectory() / L"Streamline" / L"sl.interposer.dll";
		if (!interposer.Load(interposerPath)) {
			F4R_Upscaling::g_logger->LogCritical("Interposer load failed ({}): error code {:#x}", interposerPath.generic_string(), Platform::LastErrorCode());
			return;
		}

		static constexpr std::array<const char*, 12> kRequiredExports = {
			"slInit", "slIsFeatureSupported", "slIsFeatureLoaded", "slSetFeatureLoaded",
			"slEvaluateFeature", "slSetTagForFrame", "slGetFeatureRequirements", "slUpgradeInterface",
			"slSetConstants", "slGetFeatureFunction", "slGetNewFrameToken", "slSetD3DDevice"
		};
		for (const char* name : kRequiredExports) {
			if (!interposer.Resolve<void*>(name)) {
				F4R_Upscaling::g_logger->LogCritical("Interposer load failed: required export {} missing", name);
				interposer.Unload();
				return;
			}
		}
	}

	void Streamline::Initialize()
	{
		F4R_Upscaling::g_logger->LogInformation("Streamline: Initializing");

		if (!interposer.IsValid()) {
			F4R_Upscaling::g_logger->LogCritical("Streamline: initialize failed interposer not loaded");
			return;
		}

		static const std::array<sl::Feature, 3> kFeatures = { sl::kFeatureDLSS, sl::kFeaturePCL, sl::kFeatureReflex };

		sl::Preferences pref{};
		pref.showConsole = false;
		pref.logLevel = sl::LogLevel::eOff;
		pref.pathsToPlugins = nullptr;
		pref.numPathsToPlugins = 0;
		pref.pathToLogsAndData = nullptr;
		pref.allocateCallback = nullptr;
		pref.releaseCallback = nullptr;
		pref.logMessageCallback = &BridgeStreamlineLog;
		pref.flags = sl::PreferenceFlags::eUseManualHooking |
					 sl::PreferenceFlags::eDisableCLStateTracking |
					 sl::PreferenceFlags::eUseFrameBasedResourceTagging;
		pref.featuresToLoad = kFeatures.data();
		pref.numFeaturesToLoad = static_cast<std::uint32_t>(kFeatures.size());
		pref.applicationId = 0;
		pref.engine = sl::EngineType::eCustom;
		pref.engineVersion = "1.0.0";
		pref.projectId = "4aa42191c0a946178e8a3318bc33ca24";
		pref.renderAPI = sl::RenderAPI::eD3D11;

		sl::Result result = slInit(pref, sl::kSDKVersion);
		if (result == sl::Result::eOk) {
			initialized = true;
			F4R_Upscaling::g_logger->LogInformation("Streamline: initialized");
		}
		else {
			F4R_Upscaling::g_logger->LogCritical("Streamline: slInit returned an error (result={})", static_cast<int>(result));
		}
	}

	void Streamline::ProbeDLSSSupport(IDXGIAdapter* a_adapter)
	{
		F4R_Upscaling::g_logger->LogInformation("DLSS: probing support");

		if (!a_adapter) {
			F4R_Upscaling::g_logger->LogWarning("ProbeDLSSSupport: adapter is null");
			return;
		}

		DXGI_ADAPTER_DESC desc{};
		a_adapter->GetDesc(&desc);

		sl::AdapterInfo adapterInfo{};
		adapterInfo.deviceLUID = reinterpret_cast<std::uint8_t*>(&desc.AdapterLuid);
		adapterInfo.deviceLUIDSizeInBytes = sizeof(desc.AdapterLuid);
		adapterInfo.vkPhysicalDevice = nullptr;

		featureReflex = false;
		nvidiaAdapter = desc.VendorId == kNvidiaVendorId;
		if (nvidiaAdapter) {
			sl::Result res = slSetFeatureLoaded(sl::kFeatureReflex, true);
			if (res != sl::Result::eOk) {
				F4R_Upscaling::g_logger->LogWarning("Could not request NVIDIA Reflex (result={})", static_cast<int>(res));
			}
		}

		featureDLSS = false;
		slIsFeatureLoaded(sl::kFeatureDLSS, featureDLSS);

		if (!featureDLSS) {
			F4R_Upscaling::g_logger->LogWarning("DLSS: feature is not loaded");

			sl::FeatureRequirements req{};
			sl::Result res = slGetFeatureRequirements(sl::kFeatureDLSS, req);
			if (res != sl::Result::eOk) {
				F4R_Upscaling::g_logger->LogError("slGetFeatureRequirements failed (result={})", static_cast<int>(res));
			}
			return;
		}

		F4R_Upscaling::g_logger->LogInformation("DLSS: feature loaded");

		sl::Result res = slIsFeatureSupported(sl::kFeatureDLSS, adapterInfo);
		featureDLSS = (res == sl::Result::eOk);
		if (!featureDLSS) {
			F4R_Upscaling::g_logger->LogError("DLSS is not supported (result={})", static_cast<int>(res));
			return;
		}

		F4R_Upscaling::g_logger->LogInformation("DLSS: ready to use");
	}

	void Streamline::BindStreamlineFunctions()
	{
		if (nvidiaAdapter) {
			void* function = nullptr;
			bool bound = slGetFeatureFunction(sl::kFeatureReflex, "slReflexSetOptions", function) == sl::Result::eOk;
			bound &= slGetFeatureFunction(sl::kFeatureReflex, "slReflexSleep", function) == sl::Result::eOk;
			featureReflex = bound;
			F4R_Upscaling::g_logger->LogInformation("Streamline: Reflex {}", featureReflex ? "initialized" : "not initialized");
		}
		else {
			F4R_Upscaling::g_logger->LogInformation("Streamline: Reflex is not available");
		}
	}

	void Streamline::InstallDeviceHook()
	{
		const std::uintptr_t siteOffset = IsOG() ? 0x419 : (IsNG() ? 0x411 : 0x410);
		const std::uintptr_t function = REL::Relocation{ RE::ID::BSGraphics::CreateD3DAndSwapChain }.GetAddress();
		const std::uintptr_t site = function + siteOffset;
		const std::uintptr_t target = REL::Relocation{ RE::ID::BSGraphics::D3D11CreateDeviceAndSwapChainImportStub }.GetAddress();

		if (!function || !target || !CallsImportStub(site, target)) {
			LogHookResult("CreateD3DAndSwapChain", 0);
			return;
		}

		const auto result = InstallCallHook(site, reinterpret_cast<void*>(&Hook_CreateDeviceAndSwapChain), "CreateD3DAndSwapChain", true);
		g_originalCreateDeviceAndSwapChain = reinterpret_cast<CreateDeviceAndSwapChainFunc>(result);
	}

	void Streamline::UpdateConstants(float a_jitterX, float a_jitterY)
	{
		sl::Constants constants{};

		auto& state = *RE::BSGraphics::State::GetSingleton();
		const auto& camView = state.cameraState.camViewData;

		sl::float4x4 viewMatrix = ToStreamlineMatrix(reinterpret_cast<const float*>(camView.viewMat.data()));
		sl::float4x4 invView;
		sl::matrixFullInvert(invView, viewMatrix);
		sl::float4x4 vpUnjittered = ToStreamlineMatrix(reinterpret_cast<const float*>(camView.viewProjUnjittered.data()));
		sl::matrixMul(constants.cameraViewToClip, invView, vpUnjittered);
		sl::matrixFullInvert(constants.clipToCameraView, constants.cameraViewToClip);

		sl::float4x4 currentVP = ToStreamlineMatrix(reinterpret_cast<const float*>(camView.currentViewProjUnjittered.data()));
		sl::float4x4 previousVP = ToStreamlineMatrix(reinterpret_cast<const float*>(camView.previousViewProjUnjittered.data()));
		sl::float4x4 invCurrentVP;
		sl::matrixFullInvert(invCurrentVP, currentVP);
		sl::matrixMul(constants.clipToPrevClip, invCurrentVP, previousVP);
		sl::matrixFullInvert(constants.prevClipToClip, constants.clipToPrevClip);

		const auto& camState = state.cameraState;
		constants.cameraPos = sl::float3(camState.posAdjust.x, camState.posAdjust.y, camState.posAdjust.z);
		constants.cameraUp = ToStreamlineFloat3(reinterpret_cast<const float*>(&camView.viewUp));
		constants.cameraRight = ToStreamlineFloat3(reinterpret_cast<const float*>(&camView.viewRight));
		constants.cameraFwd = ToStreamlineFloat3(reinterpret_cast<const float*>(&camView.viewDir));

		const auto [cameraNear, cameraFar] = GetCameraNearFar();
		constants.cameraNear = cameraNear;
		constants.cameraFar = cameraFar;
		constants.cameraAspectRatio = (state.screenHeight != 0) ? static_cast<float>(state.screenWidth) / static_cast<float>(state.screenHeight) : 1.0f;
		constants.cameraFOV = 2.0f * std::atan(1.0f / constants.cameraViewToClip[1].y);

		constants.cameraMotionIncluded = sl::Boolean::eTrue;
		constants.cameraPinholeOffset = { 0.0f, 0.0f };
		constants.depthInverted = sl::Boolean::eFalse;
		constants.motionVectors3D = sl::Boolean::eFalse;
		constants.reset = Upscaling::GetSingleton().runOutcome.IsResetHistoryRequested() ? sl::Boolean::eTrue : sl::Boolean::eFalse;
		constants.jitterOffset = { -a_jitterX, -a_jitterY };
		constants.mvecScale = { 1.0f, 1.0f };
		constants.motionVectorsDilated = sl::Boolean::eTrue;
		constants.motionVectorsJittered = sl::Boolean::eFalse;

		if (!AcquireFrameToken()) {
			if (ShouldLogOnce("streamline-token-failed-update-constants")) {
				F4R_Upscaling::g_logger->LogError("Frame token acquisition failed");
			}
			return;
		}

		sl::Result res = slSetConstants(constants, *frameToken, viewport);
		if (res != sl::Result::eOk) {
			if (ShouldLogOnce("streamline-set-constants-rejected")) {
				F4R_Upscaling::g_logger->LogError("slSetConstants rejected the frame constants (result={})", static_cast<int>(res));
			}
		}
	}

	bool Streamline::AcquireFrameToken()
	{
		auto& state = *RE::BSGraphics::State::GetSingleton();
		if (frameToken && frameTokenFrame == state.frameCount) {
			return true;
		}

		sl::Result res = slGetNewFrameToken(frameToken, nullptr);
		if (res != sl::Result::eOk) {
			frameToken = nullptr;
			frameTokenFrame = UINT64_MAX;
			return false;
		}

		frameTokenFrame = state.frameCount;
		return true;
	}

	void Streamline::UpdateLatency()
	{
		if (!initialized || !featureReflex) {
			return;
		}

		auto& aa = Upscaling::GetSingleton();

		sl::ReflexMode mode = sl::ReflexMode::eOff;
		std::uint32_t frameLimitUs = 0;

		if (aa.settings.enableReflex && aa.IsUpscalerEnabled()) {
			mode = aa.settings.reflexBoost ? sl::ReflexMode::eLowLatencyWithBoost : sl::ReflexMode::eLowLatency;
			if (aa.settings.reflexUseFPSLimit) {
				frameLimitUs = static_cast<std::uint32_t>(1000000.0f / aa.settings.reflexFPSLimit + 0.5f);
			}
		}

		if (!reflexOptionsValid || reflexMode != mode || reflexFrameLimitUs != frameLimitUs) {
			sl::ReflexOptions options{};
			options.mode = mode;
			options.frameLimitUs = frameLimitUs;
			if (slReflexSetOptions(options) != sl::Result::eOk) {
				F4R_Upscaling::g_logger->LogError("Could not set Reflex options");
				return;
			}
			reflexOptionsValid = true;
			reflexMode = mode;
			reflexFrameLimitUs = frameLimitUs;
		}

		if (mode == sl::ReflexMode::eOff && frameLimitUs == 0) {
			return;
		}

		auto& state = *RE::BSGraphics::State::GetSingleton();
		if (lastReflexFrame == state.frameCount) {
			return;
		}
		lastReflexFrame = state.frameCount;

		if (AcquireFrameToken()) {
			sl::Result res = slReflexSleep(*frameToken);
			if (res != sl::Result::eOk) {
				F4R_Upscaling::g_logger->LogWarning("Could not submit Reflex sleep (result={})", static_cast<int>(res));
			}
		}
	}

	bool Streamline::Evaluate(
		ID3D11Resource* a_colorResource,
		ID3D11Resource* a_colorOutResource,
		ID3D11Resource* a_motionVectorsResource,
		ID3D11Resource* a_depthResource,
		ID3D11Resource* a_transparencyResource,
		ID3D11Resource* a_reactiveResource,
		float a_jitterX,
		float a_jitterY,
		std::uint32_t a_renderWidth,
		std::uint32_t a_renderHeight,
		QualityMode a_qualityMode)
	{
		if (!AcquireFrameToken()) {
			if (ShouldLogOnce("streamline-token-failed-DLSS-evaluate")) {
				F4R_Upscaling::g_logger->LogError("Frame token acquisition failed");
			}
			return false;
		}

		UpdateConstants(a_jitterX, a_jitterY);

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto& state = *RE::BSGraphics::State::GetSingleton();

		auto* ctx = reinterpret_cast<ID3D11DeviceContext*>(rendererData->context);
		if (!ctx) {
			return false;
		}

		const auto mode = MapQualityToDLSSMode(a_qualityMode);
		if (!mode) {
			F4R_Upscaling::g_logger->LogError("DLSS: unsupported quality mode {}", static_cast<int>(a_qualityMode));
			return false;
		}

		sl::DLSSOptions options{};
		options.mode = *mode;
		options.outputWidth = state.screenWidth;
		options.outputHeight = state.screenHeight;
		options.colorBuffersHDR = sl::Boolean::eTrue;
		options.useAutoExposure = sl::Boolean::eTrue;

		static constexpr std::array<sl::DLSSPreset, 4> kDLSSPresetMap{
			sl::DLSSPreset::ePresetJ,
			sl::DLSSPreset::ePresetK,
			sl::DLSSPreset::ePresetL,
			sl::DLSSPreset::ePresetM
		};

		const sl::DLSSPreset preset = kDLSSPresetMap.at(
			static_cast<std::size_t>(Upscaling::GetSingleton().settings.DLSSPreset));

		options.dlaaPreset = options.qualityPreset = options.balancedPreset =
			options.performancePreset = options.ultraPerformancePreset =
				options.ultraQualityPreset = preset;

		sl::Result res = slDLSSSetOptions(viewport, options);
		if (res != sl::Result::eOk) {
			if (ShouldLogOnce("streamline-DLSS-options-rejected")) {
				F4R_Upscaling::g_logger->LogCritical("DLSS options were rejected (result={})", static_cast<int>(res));
			}
			return false;
		}

		sl::Resource colorIn(sl::ResourceType::eTex2d, a_colorResource);
		sl::Resource colorOut(sl::ResourceType::eTex2d, a_colorOutResource ? a_colorOutResource : a_colorResource);
		void* depthTexture = a_depthResource ? reinterpret_cast<void*>(a_depthResource) : nullptr;
		if (!depthTexture) {
			depthTexture = reinterpret_cast<void*>(rendererData->depthStencilTargets[ResolveDepthStencilID(RE::BSGraphics::DepthStencilTargetID::kMain)].texture);
		}
		sl::Resource depth(sl::ResourceType::eTex2d, depthTexture);
		sl::Resource motionVectors(sl::ResourceType::eTex2d, a_motionVectorsResource);
		sl::Resource transparency(sl::ResourceType::eTex2d, a_transparencyResource);
		sl::Resource reactive(sl::ResourceType::eTex2d, a_reactiveResource);

		const sl::Extent inputExtent{ 0, 0, a_renderWidth, a_renderHeight };
		const sl::Extent outputExtent{ 0, 0, state.screenWidth, state.screenHeight };

		std::array<sl::ResourceTag, 6> tags{};
		std::uint32_t tagCount = 0;
		tags[tagCount++] = sl::ResourceTag(&colorIn, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &inputExtent);
		tags[tagCount++] = sl::ResourceTag(&colorOut, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &outputExtent);
		tags[tagCount++] = sl::ResourceTag(&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilEvaluate, &inputExtent);
		tags[tagCount++] = sl::ResourceTag(&motionVectors, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilEvaluate, &inputExtent);
		if (a_transparencyResource) {
			tags[tagCount++] = sl::ResourceTag(&transparency, sl::kBufferTypeTransparencyHint, sl::ResourceLifecycle::eValidUntilEvaluate, &inputExtent);
		}
		if (a_reactiveResource) {
			tags[tagCount++] = sl::ResourceTag(&reactive, sl::kBufferTypeBiasCurrentColorHint, sl::ResourceLifecycle::eValidUntilEvaluate, &inputExtent);
		}

		res = slSetTagForFrame(*frameToken, viewport, tags.data(), tagCount, ctx);
		if (res != sl::Result::eOk) {
			if (ShouldLogOnce("streamline-set-tag-failed")) {
				F4R_Upscaling::g_logger->LogError("slSetTagForFrame failed (result={})", static_cast<int>(res));
			}
			return false;
		}

		std::array<const sl::BaseStructure*, 1> inputs = { &viewport };
		res = slEvaluateFeature(sl::kFeatureDLSS, *frameToken, inputs.data(), static_cast<std::uint32_t>(inputs.size()), ctx);
		if (res != sl::Result::eOk) {
			if (ShouldLogOnce("streamline-evaluate-failed")) {
				F4R_Upscaling::g_logger->LogError("slEvaluateFeature failed (result={})", static_cast<int>(res));
			}
			return false;
		}

		UnbindComputePipeline(ctx, 16, 8, 1);
		return true;
	}
}
#endif

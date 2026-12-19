#include "Streamline.hpp"
#include "PCH.hpp"
#include "Upscaling.hpp"

#include <cmath>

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

		std::optional<sl::DLSSMode> MapQualityToDlssMode(QualityMode a_qualityMode) noexcept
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
	}

	void Streamline::LoadStreamlineInterposer()
	{
		if (!interposer.Load(L"Data/F4SE/Plugins/Streamline/sl.interposer.dll")) {
			F4R_Upscaling::g_logger->LogCritical("Interposer load failed: error code {0:x}", Platform::LastErrorCode());
		}
	}

	void Streamline::Initialize()
	{
		F4R_Upscaling::g_logger->LogInformation("Streamline: Initializing");

		if (!interposer.IsValid()) {
			F4R_Upscaling::g_logger->LogCritical("Streamline: initialize failed interposer not loaded");
			return;
		}

		slInit = interposer.Resolve<PFun_slInit*>("slInit");
		slIsFeatureSupported = interposer.Resolve<PFun_slIsFeatureSupported*>("slIsFeatureSupported");
		slIsFeatureLoaded = interposer.Resolve<PFun_slIsFeatureLoaded*>("slIsFeatureLoaded");
		slSetFeatureLoaded = interposer.Resolve<PFun_slSetFeatureLoaded*>("slSetFeatureLoaded");
		slEvaluateFeature = interposer.Resolve<PFun_slEvaluateFeature*>("slEvaluateFeature");
		slSetTagForFrame = interposer.Resolve<PFun_slSetTagForFrame*>("slSetTagForFrame");
		slGetFeatureRequirements = interposer.Resolve<PFun_slGetFeatureRequirements*>("slGetFeatureRequirements");
		slUpgradeInterface = interposer.Resolve<PFun_slUpgradeInterface*>("slUpgradeInterface");
		slSetConstants = interposer.Resolve<PFun_slSetConstants*>("slSetConstants");
		slGetFeatureFunction = interposer.Resolve<PFun_slGetFeatureFunction*>("slGetFeatureFunction");
		slGetNewFrameToken = interposer.Resolve<PFun_slGetNewFrameToken*>("slGetNewFrameToken");
		slSetD3DDevice = interposer.Resolve<PFun_slSetD3DDevice*>("slSetD3DDevice");

		if (!slInit) {
			F4R_Upscaling::g_logger->LogCritical("interposer does not export slInit");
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

	void Streamline::ProbeDlssSupport(IDXGIAdapter* a_adapter)
	{
		F4R_Upscaling::g_logger->LogInformation("DLSS: probing feature support");

		if (!a_adapter) {
			F4R_Upscaling::g_logger->LogWarning("ProbeDlssSupport: adapter is null");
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
		if (nvidiaAdapter && slSetFeatureLoaded) {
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
		if (featureDLSS) {
			const bool dlssBound =
				slGetFeatureFunction(sl::kFeatureDLSS, "slDLSSSetOptions", reinterpret_cast<void*&>(slDLSSSetOptions)) == sl::Result::eOk;
			if (!dlssBound) {
				F4R_Upscaling::g_logger->LogWarning("Streamline: slDLSSSetOptions not resolved, DLSS dispatch unavailable");
			}
		}

		if (nvidiaAdapter) {
			bool bound = slGetFeatureFunction(sl::kFeatureReflex, "slReflexSetOptions", reinterpret_cast<void*&>(slReflexSetOptions)) == sl::Result::eOk;
			bound &= slGetFeatureFunction(sl::kFeatureReflex, "slReflexSleep", reinterpret_cast<void*&>(slReflexSleep)) == sl::Result::eOk;
			featureReflex = bound && slReflexSetOptions && slReflexSleep;
			F4R_Upscaling::g_logger->LogInformation("Streamline: Reflex {}", featureReflex ? "initialized" : "not initialized");
		}
		else {
			F4R_Upscaling::g_logger->LogInformation("Streamline: Reflex is not available");
		}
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
		constants.reset = Upscaling::GetSingleton().resetHistory ? sl::Boolean::eTrue : sl::Boolean::eFalse;
		constants.jitterOffset = { -a_jitterX, -a_jitterY };
		constants.mvecScale = { 1.0f, 1.0f };
		constants.motionVectorsJittered = sl::Boolean::eFalse;

		if (!AcquireFrameToken()) {
			static bool tokenLogged = false;
			if (!tokenLogged) {
				tokenLogged = true;
				F4R_Upscaling::g_logger->LogError("Frame token acquisition failed");
			}
			return;
		}

		sl::Result res = slSetConstants(constants, *frameToken, viewport);
		if (res != sl::Result::eOk) {
			static bool constantsLogged = false;
			if (!constantsLogged) {
				constantsLogged = true;
				F4R_Upscaling::g_logger->LogError("slSetConstants rejected the frame constants (result={})", static_cast<int>(res));
			}
		}
	}

	bool Streamline::AcquireFrameToken()
	{
		if (!slGetNewFrameToken) {
			return false;
		}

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
		if (!initialized || !featureReflex || !slReflexSetOptions || !slReflexSleep) {
			return;
		}

		auto& aa = Upscaling::GetSingleton();

		sl::ReflexMode mode = sl::ReflexMode::eOff;
		std::uint32_t frameLimitUs = 0;

		if (aa.settings.enableReflex && aa.upsclEnabled) {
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
			static bool tokenLogged = false;
			if (!tokenLogged) {
				tokenLogged = true;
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

		const auto mode = MapQualityToDlssMode(a_qualityMode);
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
			static_cast<std::size_t>(Upscaling::GetSingleton().settings.dlssPreset));

		options.dlaaPreset = options.qualityPreset = options.balancedPreset =
			options.performancePreset = options.ultraPerformancePreset =
			options.ultraQualityPreset = preset;

		if (!slDLSSSetOptions) {
			F4R_Upscaling::g_logger->LogError("DLSS: slDLSSSetOptions is unavailable");
			return false;
		}
		sl::Result res = slDLSSSetOptions(viewport, options);
		if (res != sl::Result::eOk) {
			static bool optionsLogged = false;
			if (!optionsLogged) {
				optionsLogged = true;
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

		if (!slSetTagForFrame) {
			F4R_Upscaling::g_logger->LogError("slSetTagForFrame not found in interposer");
			return false;
		}

		res = slSetTagForFrame(*frameToken, viewport, tags.data(), tagCount, ctx);
		if (res != sl::Result::eOk) {
			static bool tagLogged = false;
			if (!tagLogged) {
				tagLogged = true;
				F4R_Upscaling::g_logger->LogError("slSetTagForFrame failed (result={})", static_cast<int>(res));
			}
			return false;
		}

		std::array<const sl::BaseStructure*, 1> inputs = { &viewport };
		res = slEvaluateFeature(sl::kFeatureDLSS, *frameToken, inputs.data(), static_cast<std::uint32_t>(inputs.size()), ctx);
		if (res != sl::Result::eOk) {
			static bool evalLogged = false;
			if (!evalLogged) {
				evalLogged = true;
				F4R_Upscaling::g_logger->LogError("slEvaluateFeature failed (result={})", static_cast<int>(res));
			}
			return false;
		}

		ID3D11Buffer* nullCB = nullptr;
		std::array<ID3D11UnorderedAccessView*, 8> nullUAVs{};
		std::array<ID3D11ShaderResourceView*, 16> nullSRVs{};
		ctx->CSSetConstantBuffers(0, 1, &nullCB);
		ctx->CSSetUnorderedAccessViews(0, static_cast<UINT>(nullUAVs.size()), nullUAVs.data(), nullptr);
		ctx->CSSetShaderResources(0, static_cast<UINT>(nullSRVs.size()), nullSRVs.data());
		ctx->CSSetShader(nullptr, nullptr, 0);
		return true;
	}
}
#endif

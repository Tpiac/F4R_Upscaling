#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"
#include "PCH.hpp"
#if F4R_HAS_STREAMLINE
#include "Streamline.hpp"
#endif
#if F4R_HAS_XESS
#include "XeSS.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <string>
#include <string_view>

#include <DirectXMath.h>

namespace F4R_Upscaling
{
	namespace
	{
		constexpr float kCameraJumpDistance = 2000.0f;
		constexpr float kHaltonPhaseCountBase = 8.0f;
		constexpr float kXeSSHaltonPhaseCountBase = 16.0f;

		[[nodiscard]] float RatioRoundTripExact(std::uint32_t a_snapExtent, std::uint32_t a_screenExtent, float a_ratio) noexcept
		{
			while (static_cast<std::uint32_t>(static_cast<float>(a_screenExtent) * a_ratio) < a_snapExtent) {
				a_ratio = std::nextafter(a_ratio, std::numeric_limits<float>::infinity());
			}
			while (static_cast<std::uint32_t>(static_cast<float>(a_screenExtent) * a_ratio) > a_snapExtent) {
				a_ratio = std::nextafter(a_ratio, 0.0f);
			}
			return a_ratio;
		}

		bool AllFinite(const std::array<__m128, 4>& a_matrix) noexcept
		{
			for (const auto& row : a_matrix) {
				float values[4];
				_mm_storeu_ps(values, row);
				for (const float value : values) {
					if (!std::isfinite(value)) {
						return false;
					}
				}
			}
			return true;
		}

		float Halton(std::int32_t a_index, std::int32_t a_base)
		{
			float f = 1.0f, result = 0.0f;
			for (std::int32_t currentIndex = a_index; currentIndex > 0;) {
				f /= static_cast<float>(a_base);
				result = result + f * static_cast<float>(currentIndex % a_base);
				currentIndex = static_cast<std::uint32_t>(floorf(static_cast<float>(currentIndex) / static_cast<float>(a_base)));
			}
			return result;
		}

		std::int32_t GetJitterPhaseCount(std::int32_t a_renderWidth, std::int32_t a_displayWidth, float a_basePhaseCount)
		{
			const std::int32_t jitterPhaseCount =
				std::int32_t(a_basePhaseCount * pow(static_cast<float>(a_displayWidth) / static_cast<float>(a_renderWidth), 2.0f));
			return jitterPhaseCount;
		}

		void GetJitterOffset(float* a_outX, float* a_outY, std::int32_t a_index, std::int32_t a_phaseCount)
		{
			const float x = Halton((a_index % a_phaseCount) + 1, 2) - 0.5f;
			const float y = Halton((a_index % a_phaseCount) + 1, 3) - 0.5f;
			*a_outX = x;
			*a_outY = y;
		}

		DirectX::XMFLOAT3 WorldOriginOf(const DirectX::XMFLOAT4X4& a_inverseViewRows, const RE::NiPoint3& a_positionAdjust) noexcept
		{
			return DirectX::XMFLOAT3{
				a_inverseViewRows.m[0][3] + a_positionAdjust.x,
				a_inverseViewRows.m[1][3] + a_positionAdjust.y,
				a_inverseViewRows.m[2][3] + a_positionAdjust.z
			};
		}

	}

	Upscaling& Upscaling::GetSingleton()
	{
		static Upscaling instance;
		return instance;
	}

	Upscaling::~Upscaling()
	{
		for (std::uint32_t i = 0; i < kSamplerCount; i++) {
			SafeRelease(biasedSamplerStates[i]);
			SafeRelease(originalSamplerStates[i]);
		}
		SafeRelease(mvFixShader);
		SafeRelease(rcasShader);
		SafeRelease(rcasCB);
		ReleaseSeamResources();
		SafeRelease(fullExtentDepthShader);
		SafeRelease(linearDepthShader);
		SafeRelease(linearDepthCB);
		for (std::uint32_t i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
			SafeRelease(savedPassRTVs[i]);
		}
		SafeRelease(savedPassDSV);
		SafeRelease(fullExtentDepthBackup);
		ReleaseProxyTargets();
		fullExtentDepthTexture.reset();
	}

	void Upscaling::Init()
	{
		if (initialized) {
			F4R_Upscaling::g_logger->LogWarning("Init called twice: ignoring (hooks already installed)");
			return;
		}
		initialized = true;

		InstallHooks();
		UpdateGameSettings();
	}

	void Upscaling::Update()
	{
		auto* main = RE::Main::GetSingleton();
		const bool prevEnabled = wasUpsclEnabled;
		if (main && main->gameActive) {
			PollRuntimeSettings();
			if (startupFrameGuard < kStartupGuardFrames) {
				++startupFrameGuard;
			}
		}

auto method = settings.method;
		upsclEnabled = false;
		if (method == Method::Off) {
			if (wasUpsclEnabled || fxaaStateSaved || samplerBiasActive) {
				ReturnToVanilla();
			}
			currentScale = 1.0f;
			return;
		}

#if F4R_HAS_DLSS
		if (method == Method::DLSS) {
			auto& streamline = Streamline::GetSingleton();
			if (streamline.initialized && !streamline.featureDLSS) {
				if (!dlssUnsupportedLogged) {
					settings.method = lastWorkingMethod;
					F4R_Upscaling::g_logger->LogInformation("Settings updated: method=Unsupported, falling back to {}", detail::MethodName(lastWorkingMethod));
					dlssUnsupportedLogged = true;
method = settings.method;
					resetHistory = true;
				}
			}
			else {
				dlssUnsupportedLogged = false;
			}
			if (method == Method::DLSS) {
				upsclEnabled = streamline.initialized && streamline.featureDLSS;
			}
		}
#endif
		if constexpr (kHasFSR3) {
			if (method == Method::FSR3) {
				upsclEnabled = true;
			}
		}
#if F4R_HAS_XESS
		if (method == Method::XeSS) {
			upsclEnabled = !XeSS::GetSingleton().disabled;
		}
#endif

		if (method != Method::Off && upsclEnabled) {
			lastWorkingMethod = method;
		}

		if (nativeFallbackLatched) {
			upsclEnabled = false;
		}

		if (main && !main->gameActive) {
			upsclEnabled = false;
		}
		if (!prevEnabled && upsclEnabled) {
			resetHistory = true;
		}
		wasUpsclEnabled = upsclEnabled;

#if F4R_HAS_STREAMLINE
		Streamline::GetSingleton().UpdateLatency();
#endif

		if ((method == Method::FSR3 || method == Method::XeSS) && g_enbLoaded && !g_realDevice && !g_enbExtractionFailed) {
			ExtractRealD3D11();
		}

		auto& state = *RE::BSGraphics::State::GetSingleton();

		if (state.screenWidth != lastScreenWidth || state.screenHeight != lastScreenHeight) {
			if (nativeFallbackLatched && lastScreenWidth != 0 && lastScreenHeight != 0) {
				nativeFallbackLatched = false;
				resetHistory = true;
			}
			lastScreenWidth = state.screenWidth;
			lastScreenHeight = state.screenHeight;
		}

		float desiredScale = 1.0f;
		if (upsclEnabled && !g_enbLoaded) {
			if (settings.qualityMode == QualityMode::Quality) {
				desiredScale = settings.qualityScale;
			}
			else if (settings.qualityMode == QualityMode::Balanced) {
				desiredScale = settings.balancedScale;
			}
			else if (settings.qualityMode == QualityMode::Performance) {
				desiredScale = settings.performanceScale;
			}
		}
		currentScale = desiredScale;

		if (IsScaledScale(currentScale) && startupFrameGuard < kStartupGuardFrames) {
			desiredScale = 1.0f;
			currentScale = 1.0f;
		}

		CommitDynamicResolution();

		{
			const bool wantSamplerBias = upsclEnabled;
			const bool scaled = IsScaledScale(desiredScale);
			const float scaleCompensation = scaled ? std::log2(desiredScale) : 0.0f;
			const float samplerBias = scaleCompensation + settings.anisotropicMipBias;
			samplerBiasActive = wantSamplerBias && (samplerBias != 0.0f);

			auto* samplerStates = samplerBiasActive ? GetGlobalSamplers() : nullptr;
			if (samplerStates) {
				RefreshSamplerCache(samplerStates, samplerBias);
			}
		}

		if (prevScale != desiredScale) {
			resetHistory = true;
			prevScale = desiredScale;
		}

		UpdateGameSettings();
		EnsureUpscalerResources();
		RefreshHBAOCache();
	}

	void Upscaling::CommitDynamicResolution()
	{
		auto& state = *RE::BSGraphics::State::GetSingleton();
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();

		{
			std::int32_t displayWidth = static_cast<std::int32_t>(state.screenWidth);
			std::int32_t renderWidth = static_cast<std::int32_t>(static_cast<float>(displayWidth) * currentScale);
			if (renderWidth < 1) {
				renderWidth = 1;
			}
			if (upsclEnabled) {
#if F4R_HAS_FSR3
				if (settings.method == Method::FSR3) {
					std::int32_t phaseCount = ffxFsr3GetJitterPhaseCount(renderWidth, displayWidth);
					ffxFsr3GetJitterOffset(&jitterX, &jitterY, state.frameCount, phaseCount);
				}
				else
#endif
				{
					float basePhaseCount = kHaltonPhaseCountBase;
					if constexpr (kHasXeSS) {
						if (settings.method == Method::XeSS) {
							basePhaseCount = kXeSSHaltonPhaseCountBase;
						}
					}
					std::int32_t phaseCount = GetJitterPhaseCount(renderWidth, displayWidth, basePhaseCount);
					GetJitterOffset(&jitterX, &jitterY, state.frameCount, phaseCount);
				}

				state.offsetX = (jitterX * -2.0f) / static_cast<float>(state.screenWidth);
				state.offsetY = (jitterY * 2.0f) / static_cast<float>(state.screenHeight);
			}
		}

		if (!upsclEnabled || IsFullExtentScale(currentScale)) {
			RebuildScaledProxies(1.0f, 1.0f);
			DropDynamicResolutionToFullExtent(rtMgr);
		}
		else if (state.screenWidth >= 1 && state.screenHeight >= 1) {
			std::uint32_t snapW = static_cast<std::uint32_t>(static_cast<float>(state.screenWidth) * currentScale);
			std::uint32_t snapH = static_cast<std::uint32_t>(static_cast<float>(state.screenHeight) * currentScale);
			if (snapW < 1) {
				snapW = 1;
			}
			if (snapH < 1) {
				snapH = 1;
			}
			float widthRatio = static_cast<float>(snapW) / static_cast<float>(state.screenWidth);
			float heightRatio = static_cast<float>(snapH) / static_cast<float>(state.screenHeight);
			widthRatio = RatioRoundTripExact(snapW, state.screenWidth, widthRatio);
			heightRatio = RatioRoundTripExact(snapH, state.screenHeight, heightRatio);
			RebuildScaledProxies(widthRatio, heightRatio);
			rtMgr.SetDynamicResolutionState(widthRatio, heightRatio, widthRatio != 1.0f || heightRatio != 1.0f);
		}
		else {
			RebuildScaledProxies(currentScale, currentScale);
			rtMgr.SetDynamicResolutionState(currentScale, currentScale, currentScale != 1.0f);
		}
	}

	void Upscaling::LatchWorldCamera()
	{
		auto* state = RE::BSGraphics::State::GetSingleton();
		if (!state) {
			return;
		}
		const std::uint32_t frame = state->frameCount;
		if (worldFrameValid && worldFrameCount == frame) {
			return;
		}

		const RE::BSGraphics::CameraStateData* entry = nullptr;
		if (auto* camera = RE::Main::WorldRootCamera()) {
			for (const auto& candidate : state->cameraDataCache) {
				if (candidate.referenceCamera == camera && candidate.useJitter) {
					entry = &candidate;
					break;
				}
			}
		}

		worldFrameCount = frame;
		worldFrameValid = false;
		if (!entry) {
			return;
		}
		if (!AllFinite(entry->camViewData.viewProjUnjittered) || !AllFinite(entry->camViewData.projMat)) {
			return;
		}
		worldFrameValid = true;

		DirectX::XMFLOAT4X4 view{};
		for (std::size_t row = 0; row < 4; ++row) {
			_mm_storeu_ps(view.m[row], entry->camViewData.viewMat[row]);
		}
		const auto inverseView = DirectX::XMMatrixInverse(nullptr, DirectX::XMLoadFloat4x4(&view));
		DirectX::XMFLOAT4X4 inverseRows{};
		DirectX::XMStoreFloat4x4(&inverseRows, DirectX::XMMatrixTranspose(inverseView));

		const DirectX::XMFLOAT3 origin = WorldOriginOf(inverseRows, entry->posAdjust);

		if (previousWorldOriginValid && frame == previousWorldOriginFrame + 1) {
			const float deltaX = origin.x - previousWorldOrigin[0];
			const float deltaY = origin.y - previousWorldOrigin[1];
			const float deltaZ = origin.z - previousWorldOrigin[2];
			if (deltaX * deltaX + deltaY * deltaY + deltaZ * deltaZ > kCameraJumpDistance * kCameraJumpDistance) {
				resetHistory = true;
			}
		}
		previousWorldOrigin = { origin.x, origin.y, origin.z };
		previousWorldOriginFrame = frame;
		previousWorldOriginValid = true;
	}

	bool Upscaling::OwnWorldFrame(std::uint32_t a_frame)
	{
		if (!worldFrameValid || worldFrameCount != a_frame || claimedWorldFrame == a_frame) {
			return false;
		}
		claimedWorldFrame = a_frame;
		return true;
	}

	void Upscaling::DiscardWorldFrame()
	{
		resetHistory = true;
	}

	void Upscaling::EnterUiScope()
	{
		uiFullEffectsPath = RE::DrawWorld::GetEndOfFrameImagespaceEffectsEnabled();
		seamRanThisScope = false;
		inImageSpaceScope = true;
		runUpscalerThisFrame = false;
		uiResolveExpected = OwnsFrameState();
	}

	void Upscaling::LeaveUiScope()
	{
		auto* state = RE::BSGraphics::State::GetSingleton();
		if (!state) {
			inImageSpaceScope = false;
			return;
		}
		auto* rtMgr = RE::BSGraphics::RenderTargetManager::GetSingleton();

		const bool capturedNow = worldFrameValid && worldFrameCount == state->frameCount;
		if (!capturedNow) {
			DiscardWorldFrame();
		}

		if (capturedNow && uiResolveExpected && uiFullEffectsPath && !seamRanThisScope) {
			QueueNativeFallback();
			F4R_Upscaling::g_logger->LogWarning(
				"SeamEntryMissed frame={} scale={:.3f} ratio={:.3f}/{:.3f}: pre-UI resolve never ran",
				state->frameCount, currentScale,
				rtMgr ? GetDynamicWidthRatio(*rtMgr) : 1.0f,
				rtMgr ? GetDynamicHeightRatio(*rtMgr) : 1.0f);
		}
		if (capturedNow && !uiFullEffectsPath && seamRanThisScope) {
			F4R_Upscaling::g_logger->LogWarning(
				"SeamPathMismatch frame={} scale={:.3f}: resolve happened while imagespace effects are gamma-only",
				state->frameCount, currentScale);
		}

		ReinstateVatsMask();
		if (OwnsFrameState()) {
			state->SetTAAState(RE::BSGraphics::TAA_STATE::Disabled);
			ReturnChainToFullExtent();
		}
		inImageSpaceScope = false;
	}

	void Upscaling::QueueNativeFallback()
	{
		nativeFallbackPending = true;
	}

	void Upscaling::ReleaseFrameStateToNative()
	{
		auto* state = RE::BSGraphics::State::GetSingleton();
		auto* rtMgr = RE::BSGraphics::RenderTargetManager::GetSingleton();
		if (state) {
			ResetJitterOffsets(*state);
		}
		providerOutputLatched = false;
		if (rtMgr) {
			const bool activated = IsDynamicResolutionActivated(*rtMgr);
			rtMgr->SetDynamicResolutionState(1.0f, 1.0f, activated);
			rtMgr->SetCurrentViewportForceToRenderTargetDimensions();
		}
		samplerBiasActive = false;
		resetHistory = true;
	}

}

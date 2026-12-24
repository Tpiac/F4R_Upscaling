#include "Upscaling/Upscaling.hpp"
#include "Upscaling/D3DResources.hpp"
#include "PCH.hpp"
#if F4R_HAS_STREAMLINE
#include "Providers/Streamline.hpp"
#endif
#if F4R_HAS_XESS
#include "Providers/XeSS.hpp"
#endif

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
		sampler.Release();
		SafeRelease(provider.MVFixShader);
		SafeRelease(provider.RCASShader);
		SafeRelease(provider.RCASCB);
		ReleaseSeamResources();
		depthStaging.ReleaseShaders();
		for (std::uint32_t i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
			SafeRelease(extent.savedRTVs[i]);
		}
		SafeRelease(extent.savedDSV);
		SafeRelease(depthStaging.backupView);
		extent.ReleaseProxyTargets();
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
			if (wasUpsclEnabled || FXAAStateSaved || sampler.IsActive()) {
				ReturnToVanilla();
			}
			currentScale = 1.0f;
			return;
		}

#if F4R_HAS_DLSS
		if (method == Method::DLSS) {
			auto& streamline = Streamline::GetSingleton();
			if (streamline.initialized && !streamline.featureDLSS) {
				if (!provider.DLSSUnsupportedLogged) {
					settings.method = provider.lastWorkingMethod;
					F4R_Upscaling::g_logger->LogInformation("Settings updated: method=Unsupported, falling back to {}", detail::MethodName(provider.lastWorkingMethod));
					provider.DLSSUnsupportedLogged = true;
					method = settings.method;
					runOutcome.resetHistory = true;
				}
			}
			else {
				provider.DLSSUnsupportedLogged = false;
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
			provider.lastWorkingMethod = method;
		}

		if (runOutcome.nativeFallbackLatched) {
			upsclEnabled = false;
		}

		if (main && !main->gameActive) {
			upsclEnabled = false;
		}
		if (!prevEnabled && upsclEnabled) {
			runOutcome.resetHistory = true;
		}
		wasUpsclEnabled = upsclEnabled;

#if F4R_HAS_STREAMLINE
		Streamline::GetSingleton().UpdateLatency();
#endif

		if ((method == Method::FSR3 || method == Method::XeSS) && g_enbLoaded && !g_realDevice && !g_enbExtractionFailed) {
			ExtractRealD3D11();
		}

		auto& state = *RE::BSGraphics::State::GetSingleton();

		if (state.screenWidth != world.screenWidth || state.screenHeight != world.screenHeight) {
			if (runOutcome.IsNativeFallbackLatched() && world.screenWidth != 0 && world.screenHeight != 0) {
				runOutcome.InvalidateFrameHistory();
			}
			world.screenWidth = state.screenWidth;
			world.screenHeight = state.screenHeight;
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

		sampler.Update(upsclEnabled, currentScale, settings.anisotropicMipBias);

		if (prevScale != desiredScale) {
			runOutcome.resetHistory = true;
			prevScale = desiredScale;
		}

		UpdateGameSettings();
		provider.Ensure(*this);
		HBAO.Refresh(*this);
	}

	void Upscaling::CommitDynamicResolution()
	{
		auto& state = *RE::BSGraphics::State::GetSingleton();
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();

		{
			std::int32_t displayWidth = static_cast<std::int32_t>(state.screenWidth);
			std::int32_t renderWidth = static_cast<std::int32_t>(ScaledExtent(state.screenWidth, currentScale));
			if (renderWidth < 1) {
				renderWidth = 1;
			}
			if (upsclEnabled) {
#if F4R_HAS_FSR3
				if (settings.method == Method::FSR3) {
					std::int32_t phaseCount = ffxFsr3GetJitterPhaseCount(renderWidth, displayWidth);
					ffxFsr3GetJitterOffset(&world.jitterX, &world.jitterY, state.frameCount, phaseCount);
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
					GetJitterOffset(&world.jitterX, &world.jitterY, state.frameCount, phaseCount);
				}

				state.offsetX = (world.jitterX * -2.0f) / static_cast<float>(state.screenWidth);
				state.offsetY = (world.jitterY * 2.0f) / static_cast<float>(state.screenHeight);
			}
		}

		if (!upsclEnabled || IsFullExtentScale(currentScale)) {
			RebuildScaledProxies(1.0f, 1.0f);
			DropDynamicResolutionToFullExtent(rtMgr);
		}
		else if (state.screenWidth >= 1 && state.screenHeight >= 1) {
			std::uint32_t snapW = ScaledExtent(state.screenWidth, currentScale);
			std::uint32_t snapH = ScaledExtent(state.screenHeight, currentScale);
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

	void Upscaling::SamplerBiasCache::Update(bool a_enabled, float a_scale, float a_iniBias)
	{
		const float bias = IsScaledScale(a_scale) ? std::log2(a_scale) + a_iniBias : a_iniBias;
		active = a_enabled && (bias != 0.0f);

		auto* samplerStates = active ? GetGlobalSamplers() : nullptr;
		if (samplerStates) {
			Refresh(samplerStates, bias);
		}
	}

	void Upscaling::SamplerBiasCache::Refresh(SamplerStates* a_states, float a_bias)
	{
		if (!a_states) {
			return;
		}

		for (std::uint32_t i = 0; i < kSamplerCount; i++) {
			if (original[i] != a_states->a[i]) {
				if (original[i]) {
					original[i]->Release();
				}
				original[i] = a_states->a[i];
				if (original[i]) {
					original[i]->AddRef();
				}
				cacheValid = false;
			}
		}

		if (!cacheValid || cachedBias != a_bias) {
			Rebuild(a_bias);
		}
	}

	void Upscaling::SamplerBiasCache::Rebuild(float a_bias)
	{
		auto* device = GetRenderer();

		for (std::uint32_t i = 0; i < kSamplerCount; i++) {
			if (biased[i]) {
				biased[i]->Release();
				biased[i] = nullptr;
			}

			ID3D11SamplerState* src = original[i];
			if (src && device) {
				D3D11_SAMPLER_DESC desc;
				src->GetDesc(&desc);
				if (desc.Filter == D3D11_FILTER_ANISOTROPIC) {
					desc.MipLODBias = a_bias;
					HRESULT hr = device->CreateSamplerState(&desc, &biased[i]);
					if (FAILED(hr)) {
						biased[i] = nullptr;
					}
				}
			}
		}

		cachedBias = a_bias;
		cacheValid = true;
	}

	void Upscaling::SamplerBiasCache::Override(Upscaling& a_owner)
	{
		if (!a_owner.IsUpscalerEnabled() || !active) {
			return;
		}

		auto* samplerStates = GetGlobalSamplers();
		if (!samplerStates) {
			return;
		}

		for (std::uint32_t i = 0; i < kSamplerCount; i++) {
			if (biased[i]) {
				samplerStates->a[i] = biased[i];
			}
		}
	}

	void Upscaling::SamplerBiasCache::Reset(Upscaling& a_owner)
	{
		if (!a_owner.IsUpscalerEnabled() || !active) {
			return;
		}

		auto* samplerStates = GetGlobalSamplers();
		if (!samplerStates) {
			return;
		}

		for (std::uint32_t i = 0; i < kSamplerCount; i++) {
			samplerStates->a[i] = original[i];
		}
	}

	void Upscaling::SamplerBiasCache::Invalidate()
	{
		active = false;
		cacheValid = false;
	}

	void Upscaling::SamplerBiasCache::InvalidateCache()
	{
		cacheValid = false;
	}

	void Upscaling::SamplerBiasCache::Release()
	{
		for (std::uint32_t i = 0; i < kSamplerCount; i++) {
			SafeRelease(biased[i]);
			SafeRelease(original[i]);
		}
	}

	void Upscaling::WorldFrameLatch::LatchCamera(Upscaling& a_owner)
	{
		auto* state = RE::BSGraphics::State::GetSingleton();
		if (!state) {
			return;
		}
		const std::uint32_t frameCount = state->frameCount;
		if (valid && count == frameCount) {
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

		count = frameCount;
		valid = false;
		if (!entry) {
			return;
		}
		if (!AllFinite(entry->camViewData.viewProjUnjittered) || !AllFinite(entry->camViewData.projMat)) {
			return;
		}
		valid = true;

		DirectX::XMFLOAT4X4 view{};
		for (std::size_t row = 0; row < 4; ++row) {
			_mm_storeu_ps(view.m[row], entry->camViewData.viewMat[row]);
		}
		const auto inverseView = DirectX::XMMatrixInverse(nullptr, DirectX::XMLoadFloat4x4(&view));
		DirectX::XMFLOAT4X4 inverseRows{};
		DirectX::XMStoreFloat4x4(&inverseRows, DirectX::XMMatrixTranspose(inverseView));

		const DirectX::XMFLOAT3 origin = WorldOriginOf(inverseRows, entry->posAdjust);

		if (previousOriginValid && frameCount == previousOriginFrame + 1) {
			const float deltaX = origin.x - previousOrigin[0];
			const float deltaY = origin.y - previousOrigin[1];
			const float deltaZ = origin.z - previousOrigin[2];
			if (deltaX * deltaX + deltaY * deltaY + deltaZ * deltaZ > kCameraJumpDistance * kCameraJumpDistance) {
				a_owner.runOutcome.RequestResetHistory();
			}
		}
		previousOrigin = { origin.x, origin.y, origin.z };
		previousOriginFrame = frameCount;
		previousOriginValid = true;
	}

	bool Upscaling::WorldFrameLatch::Own(std::uint32_t a_frame)
	{
		if (!valid || count != a_frame || claimed == a_frame) {
			return false;
		}
		claimed = a_frame;
		return true;
	}

	void Upscaling::WorldFrameLatch::Discard(Upscaling& a_owner)
	{
		a_owner.runOutcome.RequestResetHistory();
	}

	void Upscaling::FrameScope::EnterUi(Upscaling& a_owner)
	{
		fullEffectsPath = RE::DrawWorld::GetEndOfFrameImagespaceEffectsEnabled();
		seamRangeEntered = false;
		inImageSpaceScope = true;
		runUpscaler = false;
		resolveExpected = a_owner.OwnsFrameState();
	}

	void Upscaling::FrameScope::LeaveUi(Upscaling& a_owner)
	{
		auto* state = RE::BSGraphics::State::GetSingleton();
		if (!state) {
			inImageSpaceScope = false;
			return;
		}
		auto* rtMgr = RE::BSGraphics::RenderTargetManager::GetSingleton();

		const bool capturedNow = a_owner.world.IsValid() && a_owner.world.FrameCount() == state->frameCount;
		if (!capturedNow) {
			a_owner.world.Discard(a_owner);
		}

		if (capturedNow && resolveExpected && fullEffectsPath && !seamRangeEntered) {
			a_owner.runOutcome.QueueNativeFallback();
			F4R_Upscaling::g_logger->LogWarning(
				"SeamEntryMissed frame={}, scale={:.3f}, ratio={:.3f}/{:.3f}: pre-UI resolve never ran",
				state->frameCount, a_owner.currentScale,
				rtMgr ? GetDynamicWidthRatio(*rtMgr) : 1.0f,
				rtMgr ? GetDynamicHeightRatio(*rtMgr) : 1.0f);
		}
		if (capturedNow && !fullEffectsPath && seamRangeEntered) {
			F4R_Upscaling::g_logger->LogWarning(
				"SeamPathMismatch frame={}, scale={:.3f}: resolve happened while imagespace effects are gamma-only",
				state->frameCount, a_owner.currentScale);
		}

		a_owner.VATS.Reinstate();
		if (a_owner.OwnsFrameState()) {
			state->SetTAAState(RE::BSGraphics::TAA_STATE::Disabled);
			a_owner.triangle.ReturnChainToFullExtent();
		}
		inImageSpaceScope = false;
	}

	void Upscaling::FrameScope::MarkSeamRangeEntered()
	{
		seamRangeEntered = true;
	}

	void Upscaling::RunOutcome::QueueNativeFallback()
	{
		nativeFallbackPending = true;
	}

	void Upscaling::RunOutcome::ReleaseFrameStateToNative(Upscaling& a_owner)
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
		a_owner.sampler.Deactivate();
		resetHistory = true;
	}

	bool Upscaling::IsProxyPassOpen() const
	{
		return extent.overridden || SSLR.passOpen || compositePassOpen;
	}

	bool Upscaling::StageDepthForFlare()
	{
		return upsclEnabled && IsScaledScale(currentScale) && !IsProxyPassOpen() && depthStaging.Stage(extent.widthRatio, extent.heightRatio);
	}

	void Upscaling::UnstageDepthForFlare()
	{
		depthStaging.Unstage();
	}

	void Upscaling::CancelProxyPasses()
	{
		if (extent.overridden) {
			CancelExtentPhase();
		}
	}

	void Upscaling::ExitHBAOIfActive()
	{
		if (HBAO.active) {
			HBAO.Exit(*this);
		}
	}

	void Upscaling::ConsumeNativeFallback()
	{
		if (runOutcome.nativeFallbackPending) {
			runOutcome.nativeFallbackPending = false;
			runOutcome.nativeFallbackLatched = true;
			runOutcome.ReleaseFrameStateToNative(*this);
		}
	}

	bool Upscaling::BeginCompositePass(ExtentOverride::ExtentPhase a_phase)
	{
		return extent.Open(*this, a_phase, ExtentOverride::kProxyCompositeCopyIn, false);
	}

	void Upscaling::HoldCompositePass()
	{
		compositePassOpen = true;
	}

	bool Upscaling::IsCompositePassHeld() const
	{
		return compositePassOpen;
	}

	void Upscaling::ReassertCompositeOverride()
	{
		if (compositePassOpen) {
			extent.Reassert();
		}
	}

	void Upscaling::EndCompositePass()
	{
		if (compositePassOpen || extent.overridden) {
			extent.Close(*this, ExtentOverride::kProxyCompositeCopyOut);
			compositePassOpen = false;
		}
	}

}

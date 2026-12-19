#include "PCH.hpp"
#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"
#include "Config.hpp"

#if F4R_HAS_STREAMLINE
#include "Streamline.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <string_view>

namespace F4R_Upscaling
{
	namespace
	{
		constexpr float kSharpnessMin = 0.0f;
		constexpr float kSharpnessMax = 1.0f;
		constexpr float kQualityScaleMin = 0.60f;
		constexpr float kQualityScaleMax = 0.67f;
		constexpr float kBalancedScaleMin = 0.55f;
		constexpr float kBalancedScaleMax = 0.62f;
		constexpr float kPerformanceScaleMin = 0.50f;
		constexpr float kPerformanceScaleMax = 0.55f;
		constexpr float kMipBiasMin = -2.0f;
		constexpr float kMipBiasMax = 0.0f;
		constexpr float kReflexFPSLimitMin = 20.0f;
		constexpr float kReflexFPSLimitMax = 240.0f;
		constexpr std::size_t kFxaaEffectIndex = static_cast<std::size_t>(RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_SHADER_FXAA);
	}

	void Upscaling::LoadSettings()
	{
		auto& config = Config::GetSingleton();

		if constexpr (kSoleBackend != Method::Off) {
			settings.method = kSoleBackend;
		}
		else {
			const auto rawMethod = config.GetInt("Settings", "iMethod", static_cast<std::int32_t>(settings.method));
			if (rawMethod >= static_cast<std::int32_t>(Method::Off) && rawMethod <= static_cast<std::int32_t>(Method::XeSS)) {
				settings.method = static_cast<Method>(rawMethod);
			}
		}

		settings.sharpness = std::clamp(config.GetFloat("Settings", "fSharpness", settings.sharpness), kSharpnessMin, kSharpnessMax);
		const auto rawQuality = config.GetInt("Settings", "iQualityMode", static_cast<std::int32_t>(settings.qualityMode));
	if (rawQuality >= 0 && rawQuality <= 3) {
		settings.qualityMode = static_cast<QualityMode>(rawQuality);
	}

settings.qualityScale = std::clamp(config.GetFloat("Settings", "fQualityScale", settings.qualityScale), kQualityScaleMin, kQualityScaleMax);
	settings.balancedScale = std::clamp(config.GetFloat("Settings", "fBalancedScale", settings.balancedScale), kBalancedScaleMin, kBalancedScaleMax);
	settings.performanceScale = std::clamp(config.GetFloat("Settings", "fPerformanceScale", settings.performanceScale), kPerformanceScaleMin, kPerformanceScaleMax);

		settings.anisotropicMipBias = std::clamp(config.GetFloat("Settings", "fAnisotropicMipBias", settings.anisotropicMipBias), kMipBiasMin, kMipBiasMax);

if constexpr (kHasDLSS) {
		settings.enableReflex = config.GetBool("Settings", "bEnableReflex", settings.enableReflex);
		settings.reflexBoost = config.GetBool("Settings", "bReflexBoost", settings.reflexBoost);
		settings.reflexUseFPSLimit = config.GetBool("Settings", "bReflexUseFPSLimit", settings.reflexUseFPSLimit);
		settings.reflexFPSLimit = std::clamp(config.GetFloat("Settings", "fReflexFPSLimit", settings.reflexFPSLimit), kReflexFPSLimitMin, kReflexFPSLimitMax);

			const auto rawPreset = config.GetInt("Settings", "iDLSSPreset", static_cast<std::int32_t>(settings.dlssPreset));
			if (rawPreset >= 0 && rawPreset <= 3) {
				settings.dlssPreset = static_cast<DLSSPresetChoice>(rawPreset);
			}
		}

		std::string_view methodName = detail::MethodName(settings.method);
		std::string_view qname = detail::QualityName(settings.qualityMode);

		if (settings.method == Method::Off) {
			F4R_Upscaling::g_logger->LogInformation("Settings loaded: method=Off");
		}
		else {
			if constexpr (kHasDLSS) {
				if (settings.method == Method::DLSS) {
					F4R_Upscaling::g_logger->LogInformation("Settings loaded: method={} mode={} dlssPreset={} sharpness={} reflex={} mipBias={}",
						methodName, qname,
						detail::kDLSSPresetLetters.at(static_cast<std::size_t>(settings.dlssPreset)),
						settings.sharpness, settings.enableReflex ? "enabled" : "disabled",
						settings.anisotropicMipBias);
				} else {
					F4R_Upscaling::g_logger->LogInformation("Settings loaded: method={} mode={} sharpness={} reflex={} mipBias={}",
						methodName, qname, settings.sharpness, settings.enableReflex ? "enabled" : "disabled",
						settings.anisotropicMipBias);
				}
			}
			else {
				F4R_Upscaling::g_logger->LogInformation("Settings loaded: method={} mode={} sharpness={} mipBias={}",
					methodName, qname, settings.sharpness, settings.anisotropicMipBias);
			}
		}

		PollRuntimeSettings();
	}

	void Upscaling::PollRuntimeSettings()
	{
		auto& config = Config::GetSingleton();
		if (!config.IsLoaded()) {
			return;
		}

		const auto writeTime = GetFileWriteTime(config.Path());
		if (!writeTime) {
			return;
		}
		if (!settingsIniHasTime) {
			settingsIniHasTime = true;
			settingsIniWriteTime = *writeTime;
			return;
		}
		if (*writeTime == settingsIniWriteTime) {
			return;
		}
		settingsIniWriteTime = *writeTime;

		if (!config.Reload()) {
			return;
		}

		const auto previousDlssPreset = settings.dlssPreset;

		if constexpr (kHasDLSS) {
			const auto rawPreset = config.GetInt("Settings", "iDLSSPreset", static_cast<std::int32_t>(settings.dlssPreset));
			if (rawPreset >= 0 && rawPreset <= 3) {
				settings.dlssPreset = static_cast<DLSSPresetChoice>(rawPreset);
			}
		}

		bool switchedToDLSS = false;

if constexpr (kBackendCount > 1) {
		const auto requestedRaw = config.GetInt("Settings", "iMethod", static_cast<std::int32_t>(settings.method));
		if (requestedRaw >= static_cast<std::int32_t>(Method::Off) && requestedRaw <= static_cast<std::int32_t>(Method::XeSS)) {
			const Method requested = static_cast<Method>(requestedRaw);
			if (requested != settings.method) {
				dlssUnsupportedLogged = false;
#if F4R_HAS_DLSS
				auto& streamline = Streamline::GetSingleton();
				if (requested == Method::DLSS && streamline.initialized && !streamline.featureDLSS) {
					settings.method = lastWorkingMethod;
					F4R_Upscaling::g_logger->LogInformation("Settings updated: method=Unsupported, falling back to {}", detail::MethodName(lastWorkingMethod));
					dlssUnsupportedLogged = true;
					resetHistory = true;
					nativeFallbackLatched = false;
				}
				else
#endif
				{
					settings.method = requested;
					if (requested == Method::Off) {
						F4R_Upscaling::g_logger->LogInformation("Settings updated: method=Off");
					}
					else if (requested == Method::DLSS) {
						switchedToDLSS = true;
						F4R_Upscaling::g_logger->LogInformation("Settings updated: method=DLSS dlssPreset={}",
							detail::kDLSSPresetLetters.at(static_cast<std::size_t>(settings.dlssPreset)));
					}
					else {
						F4R_Upscaling::g_logger->LogInformation("Settings updated: method={}", detail::MethodName(requested));
					}
					resetHistory = true;
					nativeFallbackLatched = false;
				}
			}
		}
	}

		bool qualityChanged = false;
		bool sharpnessChanged = false;
		bool reflexChanged = false;
		bool mipBiasChanged = false;
		bool scalesChanged = false;
		std::string reflexDesc;
		std::string scalesDesc;

const float sharpness = std::clamp(config.GetFloat("Settings", "fSharpness", settings.sharpness), kSharpnessMin, kSharpnessMax);
	if (sharpness != settings.sharpness) {
		settings.sharpness = sharpness;
		sharpnessChanged = true;
	}

	const auto rawQualityMode = config.GetInt("Settings", "iQualityMode", static_cast<std::int32_t>(settings.qualityMode));
	QualityMode qualityMode = settings.qualityMode;
	if (rawQualityMode >= 0 && rawQualityMode <= 3) {
		qualityMode = static_cast<QualityMode>(rawQualityMode);
	}
	if (qualityMode != settings.qualityMode) {
		settings.qualityMode = qualityMode;
		qualityChanged = true;
	}

const float qualityScale = std::clamp(config.GetFloat("Settings", "fQualityScale", settings.qualityScale), kQualityScaleMin, kQualityScaleMax);
	if (qualityScale != settings.qualityScale) {
		settings.qualityScale = qualityScale;
		scalesChanged = true;
	}

	const float balancedScale = std::clamp(config.GetFloat("Settings", "fBalancedScale", settings.balancedScale), kBalancedScaleMin, kBalancedScaleMax);
	if (balancedScale != settings.balancedScale) {
		settings.balancedScale = balancedScale;
		scalesChanged = true;
	}

	const float performanceScale = std::clamp(config.GetFloat("Settings", "fPerformanceScale", settings.performanceScale), kPerformanceScaleMin, kPerformanceScaleMax);
	if (performanceScale != settings.performanceScale) {
		settings.performanceScale = performanceScale;
		scalesChanged = true;
	}

		if (scalesChanged) {
			scalesDesc = std::format(" scales={:.2f}/{:.2f}/{:.2f}",
				settings.qualityScale,
				settings.balancedScale,
				settings.performanceScale);
		}

const bool reflexEnabled = config.GetBool("Settings", "bEnableReflex", settings.enableReflex);
	const bool reflexBoost = config.GetBool("Settings", "bReflexBoost", settings.reflexBoost);
	const bool reflexUseLimit = config.GetBool("Settings", "bReflexUseFPSLimit", settings.reflexUseFPSLimit);
	const float reflexFPSLimit = std::clamp(config.GetFloat("Settings", "fReflexFPSLimit", settings.reflexFPSLimit), kReflexFPSLimitMin, kReflexFPSLimitMax);

	reflexChanged = (reflexEnabled != settings.enableReflex) ||
					(reflexBoost != settings.reflexBoost) ||
					(reflexUseLimit != settings.reflexUseFPSLimit) ||
					(reflexFPSLimit != settings.reflexFPSLimit);

	settings.enableReflex = reflexEnabled;
	settings.reflexBoost = reflexBoost;
	settings.reflexUseFPSLimit = reflexUseLimit;
	settings.reflexFPSLimit = reflexFPSLimit;

		if (reflexChanged) {
			reflexDesc = std::format(" reflex={}{}{}",
				settings.enableReflex ? "enabled" : "disabled",
				settings.reflexBoost ? "+boost" : "",
				settings.reflexUseFPSLimit ? " limit" : "");
		}

		if constexpr (kHasDLSS) {
			if (previousDlssPreset != settings.dlssPreset &&
				settings.method == Method::DLSS &&
				!switchedToDLSS) {
				F4R_Upscaling::g_logger->LogInformation("Settings updated: dlssPreset={}",
					detail::kDLSSPresetLetters.at(static_cast<std::size_t>(settings.dlssPreset)));
			}
		}

const float mipBias = std::clamp(config.GetFloat("Settings", "fAnisotropicMipBias", settings.anisotropicMipBias), kMipBiasMin, kMipBiasMax);
	if (mipBias != settings.anisotropicMipBias) {
		settings.anisotropicMipBias = mipBias;
			mipBiasChanged = true;
			samplerCacheValid = false;
		}

		if (qualityChanged || sharpnessChanged || reflexChanged || mipBiasChanged || scalesChanged) {
			std::string line = "Settings updated:";
			if (qualityChanged) {
				line += " mode=";
				line += detail::QualityName(settings.qualityMode);
			}
			if (sharpnessChanged) {
				line += " sharpness=";
				line += std::format("{:.1f}", settings.sharpness);
			}
			if (reflexChanged) {
				line += reflexDesc;
			}
			if (scalesChanged) {
				line += scalesDesc;
			}
			if (mipBiasChanged) {
				std::string value = std::format("{:.4f}", settings.anisotropicMipBias);
				const std::size_t dot = value.find('.');
				if (dot != std::string::npos) {
					std::size_t end = value.size();
					while (end > dot + 2 && value[end - 1] == '0') {
						--end;
					}
					value.resize(end);
				}
				line += " mipBias=";
				line += value;
			}
			F4R_Upscaling::g_logger->LogInformation("{}", line);
			if (nativeFallbackLatched) {
				nativeFallbackLatched = false;
				resetHistory = true;
			}
		}
	}

	void Upscaling::RequestReset()
	{
		resetHistory = true;
	}


	void Upscaling::UpdateGameSettings()
	{
		auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
		if (imageSpaceManager && imageSpaceManager->effectList.size() > kFxaaEffectIndex && imageSpaceManager->effectList[kFxaaEffectIndex]) {
			if (upsclEnabled) {
				if (!fxaaStateSaved) {
					fxaaOriginalActive = imageSpaceManager->effectList[kFxaaEffectIndex]->isActive;
					fxaaStateSaved = true;
				}
				imageSpaceManager->effectList[kFxaaEffectIndex]->isActive = false;
			}
		}
	}

	bool Upscaling::IsStartupGuardPassed() const noexcept
	{
		return startupFrameGuard >= kStartupGuardFrames;
	}

	bool Upscaling::OwnsFrameState() const noexcept
	{
		return upsclEnabled && IsStartupGuardPassed() && settings.method != Method::Off && !nativeFallbackLatched;
	}

	void Upscaling::ConfigureTemporalState()
	{
		auto* state = RE::BSGraphics::State::GetSingleton();
		if (!state) {
			return;
		}
		if (settings.method == Method::Off) {
			return;
		}
		const bool enabled = upsclEnabled || nativeFallbackLatched;
		state->SetTAAState(enabled ? RE::BSGraphics::TAA_STATE::Enabled : RE::BSGraphics::TAA_STATE::Disabled);
	}

	void Upscaling::RestoreAASettings()
	{
		auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
		if (fxaaStateSaved && imageSpaceManager && imageSpaceManager->effectList.size() > kFxaaEffectIndex && imageSpaceManager->effectList[kFxaaEffectIndex]) {
			imageSpaceManager->effectList[kFxaaEffectIndex]->isActive = fxaaOriginalActive;
			fxaaStateSaved = false;
		}
	}

	void Upscaling::ReturnToVanilla()
	{
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		DropDynamicResolutionToFullExtent(rtMgr);

		auto& state = *RE::BSGraphics::State::GetSingleton();
		ResetJitterOffsets(state);

		samplerBiasActive = false;
		samplerCacheValid = false;

		ReleaseHBAOCache();
		ReleaseScaledTargets();
		RestoreAASettings();

		state.SetTAAState(RE::BSGraphics::TAA_STATE::Enabled);
		providerOutputLatched = false;

		currentScale = 1.0f;
		wasUpsclEnabled = false;
		resetHistory = true;
	}
}

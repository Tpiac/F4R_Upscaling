#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/Device.hpp"
#include "Config.hpp"

#if F4R_HAS_STREAMLINE
#include "Providers/Streamline.hpp"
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
		constexpr float kBalancedScaleMax = 0.60f;
		constexpr float kPerformanceScaleMin = 0.50f;
		constexpr float kPerformanceScaleMax = 0.55f;
		constexpr float kMipBiasMin = -2.0f;
		constexpr float kMipBiasMax = 0.0f;
		constexpr float kReflexFPSLimitMin = 20.0f;
		constexpr float kReflexFPSLimitMax = 240.0f;
		constexpr std::size_t kFxaaEffectIndex = static_cast<std::size_t>(RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_SHADER_FXAA);

		struct ParsedSettings
		{
			Method method = Method::Off;
			DLSSPresetChoice dlssPreset = DLSSPresetChoice::K;
			QualityMode qualityMode = QualityMode::Native;
			float sharpness = 0.0f;
			float qualityScale = 0.0f;
			float balancedScale = 0.0f;
			float performanceScale = 0.0f;
			float anisotropicMipBias = 0.0f;
			bool enableReflex = false;
			bool reflexBoost = false;
			bool reflexUseFPSLimit = false;
			float reflexFPSLimit = 0.0f;
		};

		ParsedSettings ParseSettings(const Config& a_config, const Settings& a_current)
		{
			ParsedSettings parsed{};

			const auto rawMethod = a_config.GetInt("Settings", "iMethod", static_cast<std::int32_t>(a_current.method));
			parsed.method = (rawMethod >= static_cast<std::int32_t>(Method::Off) && rawMethod <= static_cast<std::int32_t>(Method::XeSS)) ? static_cast<Method>(rawMethod) : a_current.method;

			const auto rawPreset = a_config.GetInt("Settings", "iDLSSPreset", static_cast<std::int32_t>(a_current.dlssPreset));
			parsed.dlssPreset = (rawPreset >= 0 && rawPreset <= 3) ? static_cast<DLSSPresetChoice>(rawPreset) : a_current.dlssPreset;

			const auto rawQuality = a_config.GetInt("Settings", "iQualityMode", static_cast<std::int32_t>(a_current.qualityMode));
			parsed.qualityMode = (rawQuality >= 0 && rawQuality <= 3) ? static_cast<QualityMode>(rawQuality) : a_current.qualityMode;

			parsed.sharpness = std::clamp(a_config.GetFloat("Settings", "fSharpness", a_current.sharpness), kSharpnessMin, kSharpnessMax);
			parsed.qualityScale = std::clamp(a_config.GetFloat("Settings", "fQualityScale", a_current.qualityScale), kQualityScaleMin, kQualityScaleMax);
			parsed.balancedScale = std::clamp(a_config.GetFloat("Settings", "fBalancedScale", a_current.balancedScale), kBalancedScaleMin, kBalancedScaleMax);
			parsed.performanceScale = std::clamp(a_config.GetFloat("Settings", "fPerformanceScale", a_current.performanceScale), kPerformanceScaleMin, kPerformanceScaleMax);
			parsed.anisotropicMipBias = std::clamp(a_config.GetFloat("Settings", "fAnisotropicMipBias", a_current.anisotropicMipBias), kMipBiasMin, kMipBiasMax);
			parsed.enableReflex = a_config.GetBool("Settings", "bEnableReflex", a_current.enableReflex);
			parsed.reflexBoost = a_config.GetBool("Settings", "bReflexBoost", a_current.reflexBoost);
			parsed.reflexUseFPSLimit = a_config.GetBool("Settings", "bReflexUseFPSLimit", a_current.reflexUseFPSLimit);
			parsed.reflexFPSLimit = std::clamp(a_config.GetFloat("Settings", "fReflexFPSLimit", a_current.reflexFPSLimit), kReflexFPSLimitMin, kReflexFPSLimitMax);

			return parsed;
		}
	}

	void Upscaling::LoadSettings()
	{
		auto& config = Config::GetSingleton();

		const auto parsed = ParseSettings(config, settings);

		if constexpr (kSoleBackend != Method::Off) {
			settings.method = kSoleBackend;
		}
		else {
			settings.method = parsed.method;
		}

		settings.sharpness = parsed.sharpness;
		settings.qualityMode = parsed.qualityMode;
		settings.qualityScale = parsed.qualityScale;
		settings.balancedScale = parsed.balancedScale;
		settings.performanceScale = parsed.performanceScale;
		settings.anisotropicMipBias = parsed.anisotropicMipBias;

		if constexpr (kHasDLSS) {
			settings.enableReflex = parsed.enableReflex;
			settings.reflexBoost = parsed.reflexBoost;
			settings.reflexUseFPSLimit = parsed.reflexUseFPSLimit;
			settings.reflexFPSLimit = parsed.reflexFPSLimit;
			settings.dlssPreset = parsed.dlssPreset;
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
				}
				else {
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
		bool recovered = false;
		if (!config.IsLoaded()) {
			if (!config.Reload()) {
				return;
			}
			recovered = true;
		}

		const auto writeTime = GetFileWriteTime(config.Path());
		if (!writeTime) {
			return;
		}
		if (!settingsIniHasTime) {
			settingsIniHasTime = true;
			settingsIniWriteTime = *writeTime;
			if (!recovered) {
				return;
			}
		}
		else if (!recovered && *writeTime == settingsIniWriteTime) {
			return;
		}

		if (!recovered && !config.Reload()) {
			return;
		}
		settingsIniWriteTime = *writeTime;

		const auto previousDlssPreset = settings.dlssPreset;
		const auto parsed = ParseSettings(config, settings);

		if constexpr (kHasDLSS) {
			settings.dlssPreset = parsed.dlssPreset;
		}

		bool switchedToDLSS = false;

		if constexpr (kBackendCount > 1) {
			const Method requested = parsed.method;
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

		bool qualityChanged = false;
		bool sharpnessChanged = false;
		bool reflexChanged = false;
		bool mipBiasChanged = false;
		bool scalesChanged = false;
		std::string reflexDesc;
		std::string scalesDesc;

		if (parsed.sharpness != settings.sharpness) {
			settings.sharpness = parsed.sharpness;
			sharpnessChanged = true;
		}

		if (parsed.qualityMode != settings.qualityMode) {
			settings.qualityMode = parsed.qualityMode;
			qualityChanged = true;
		}

		if (parsed.qualityScale != settings.qualityScale) {
			settings.qualityScale = parsed.qualityScale;
			scalesChanged = true;
		}

		if (parsed.balancedScale != settings.balancedScale) {
			settings.balancedScale = parsed.balancedScale;
			scalesChanged = true;
		}

		if (parsed.performanceScale != settings.performanceScale) {
			settings.performanceScale = parsed.performanceScale;
			scalesChanged = true;
		}

		if (scalesChanged) {
			scalesDesc = std::format(" scales={:.7g}/{:.7g}/{:.7g}",
				settings.qualityScale,
				settings.balancedScale,
				settings.performanceScale);
		}

		reflexChanged = (parsed.enableReflex != settings.enableReflex) ||
						(parsed.reflexBoost != settings.reflexBoost) ||
						(parsed.reflexUseFPSLimit != settings.reflexUseFPSLimit) ||
						(parsed.reflexFPSLimit != settings.reflexFPSLimit);

		settings.enableReflex = parsed.enableReflex;
		settings.reflexBoost = parsed.reflexBoost;
		settings.reflexUseFPSLimit = parsed.reflexUseFPSLimit;
		settings.reflexFPSLimit = parsed.reflexFPSLimit;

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

		if (parsed.anisotropicMipBias != settings.anisotropicMipBias) {
			settings.anisotropicMipBias = parsed.anisotropicMipBias;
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

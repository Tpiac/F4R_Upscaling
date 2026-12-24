#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/D3DResources.hpp"
#include "Config.hpp"

#if F4R_HAS_STREAMLINE
#include "Providers/Streamline.hpp"
#endif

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
		constexpr std::size_t kFXAAEffectIndex = static_cast<std::size_t>(RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_SHADER_FXAA);
		inline constexpr std::array<std::string_view, 4> kDLSSPresetLetters{
			"J", "K", "L", "M"
		};

		template <class T>
		bool AssignIfChanged(T& a_destination, const T& a_source)
		{
			if (a_destination == a_source) {
				return false;
			}
			a_destination = a_source;
			return true;
		}

		std::string FormatLogBias(float a_value)
		{
			std::string value = std::format("{:.4f}", a_value);
			const std::size_t dot = value.find('.');
			if (dot != std::string::npos) {
				std::size_t end = value.size();
				while (end > dot + 2 && value[end - 1] == '0') {
					--end;
				}
				value.resize(end);
			}
			return value;
		}

		Settings ParseSettings(const Config& a_config, const Settings& a_current)
		{
			Settings parsed = a_current;

			const auto rawMethod = a_config.GetInt("Settings", "iMethod", static_cast<std::int32_t>(a_current.method));
			parsed.method = (rawMethod >= static_cast<std::int32_t>(Method::Off) && rawMethod <= static_cast<std::int32_t>(Method::XeSS)) ? static_cast<Method>(rawMethod) : a_current.method;

			const auto rawPreset = a_config.GetInt("Settings", "iDLSSPreset", static_cast<std::int32_t>(a_current.DLSSPreset));
			parsed.DLSSPreset = (rawPreset >= 0 && rawPreset <= 3) ? static_cast<DLSSPresetChoice>(rawPreset) : a_current.DLSSPreset;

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

		settings = ParseSettings(config, settings);

		if constexpr (kSoleBackend != Method::Off) {
			settings.method = kSoleBackend;
		}

		std::string_view methodName = detail::MethodName(settings.method);
		std::string_view qname = detail::QualityName(settings.qualityMode);

		if (settings.method == Method::Off) {
			F4R_Upscaling::g_logger->LogInformation("Settings loaded: method=Off");
		}
		else {
			if constexpr (kHasDLSS) {
				if (settings.method == Method::DLSS) {
					F4R_Upscaling::g_logger->LogInformation("Settings loaded: method={}, mode={}, DLSSPreset={}, sharpness={}, reflex={}, AnisoMipBias={}",
						methodName, qname,
						kDLSSPresetLetters.at(static_cast<std::size_t>(settings.DLSSPreset)),
						settings.sharpness, settings.enableReflex ? "enabled" : "disabled",
						FormatLogBias(settings.anisotropicMipBias));
				}
				else {
					F4R_Upscaling::g_logger->LogInformation("Settings loaded: method={}, mode={}, sharpness={}, reflex={}, AnisoMipBias={}",
						methodName, qname, settings.sharpness, settings.enableReflex ? "enabled" : "disabled",
						FormatLogBias(settings.anisotropicMipBias));
				}
			}
			else {
				F4R_Upscaling::g_logger->LogInformation("Settings loaded: method={}, mode={}, sharpness={}, AnisoMipBias={}",
					methodName, qname, settings.sharpness, FormatLogBias(settings.anisotropicMipBias));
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

		const Settings parsed = ParseSettings(config, settings);

		bool DLSSPresetChanged = false;
		if constexpr (kHasDLSS) {
			DLSSPresetChanged = AssignIfChanged(settings.DLSSPreset, parsed.DLSSPreset);
		}

		bool switchedToDLSS = false;

		if constexpr (kBackendCount > 1) {
			const Method requested = parsed.method;
			if (requested != settings.method) {
				provider.DLSSUnsupportedLogged = false;
#if F4R_HAS_DLSS
				auto& streamline = Streamline::GetSingleton();
				if (requested == Method::DLSS && streamline.initialized && !streamline.featureDLSS) {
					settings.method = provider.lastWorkingMethod;
					F4R_Upscaling::g_logger->LogInformation("Settings updated: method=Unsupported, falling back to {}", detail::MethodName(provider.lastWorkingMethod));
					provider.DLSSUnsupportedLogged = true;
					runOutcome.InvalidateFrameHistory();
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
						F4R_Upscaling::g_logger->LogInformation("Settings updated: method=DLSS, DLSSPreset={}",
							kDLSSPresetLetters.at(static_cast<std::size_t>(settings.DLSSPreset)));
					}
					else {
						F4R_Upscaling::g_logger->LogInformation("Settings updated: method={}", detail::MethodName(requested));
					}
					runOutcome.InvalidateFrameHistory();
				}
			}
		}

		std::string reflexDesc;
		std::string scalesDesc;

		bool sharpnessChanged = AssignIfChanged(settings.sharpness, parsed.sharpness);
		bool qualityChanged = AssignIfChanged(settings.qualityMode, parsed.qualityMode);

		bool scalesChanged = AssignIfChanged(settings.qualityScale, parsed.qualityScale);
		scalesChanged |= AssignIfChanged(settings.balancedScale, parsed.balancedScale);
		scalesChanged |= AssignIfChanged(settings.performanceScale, parsed.performanceScale);

		if (scalesChanged) {
			scalesDesc = std::format(", scales={:.7g}/{:.7g}/{:.7g}",
				settings.qualityScale,
				settings.balancedScale,
				settings.performanceScale);
		}

		bool reflexChanged = AssignIfChanged(settings.enableReflex, parsed.enableReflex);
		reflexChanged |= AssignIfChanged(settings.reflexBoost, parsed.reflexBoost);
		reflexChanged |= AssignIfChanged(settings.reflexUseFPSLimit, parsed.reflexUseFPSLimit);
		reflexChanged |= AssignIfChanged(settings.reflexFPSLimit, parsed.reflexFPSLimit);

		if (reflexChanged) {
			reflexDesc = std::format(", reflex={}{}{}",
				settings.enableReflex ? "enabled" : "disabled",
				settings.reflexBoost ? "+boost" : "",
				settings.reflexUseFPSLimit ? "+FPSLimit" : "");
		}

		if constexpr (kHasDLSS) {
			if (DLSSPresetChanged &&
				settings.method == Method::DLSS &&
				!switchedToDLSS) {
				F4R_Upscaling::g_logger->LogInformation("Settings updated: DLSSPreset={}",
					kDLSSPresetLetters.at(static_cast<std::size_t>(settings.DLSSPreset)));
			}
		}

		const bool mipBiasChanged = AssignIfChanged(settings.anisotropicMipBias, parsed.anisotropicMipBias);
		if (mipBiasChanged) {
			sampler.InvalidateCache();
		}

		if (qualityChanged || sharpnessChanged || reflexChanged || mipBiasChanged || scalesChanged) {
			std::string line = "Settings updated:";
			if (qualityChanged) {
				line += ", mode=";
				line += detail::QualityName(settings.qualityMode);
			}
			if (sharpnessChanged) {
				line += ", sharpness=";
				line += std::format("{:.1f}", settings.sharpness);
			}
			if (reflexChanged) {
				line += reflexDesc;
			}
			if (scalesChanged) {
				line += scalesDesc;
			}
			if (mipBiasChanged) {
				line += ", AnisoMipBias=";
				line += FormatLogBias(settings.anisotropicMipBias);
			}
			line.erase(std::string_view{ "Settings updated:" }.size(), 1);
			F4R_Upscaling::g_logger->LogInformation("{}", line);
			if (runOutcome.IsNativeFallbackLatched()) {
				runOutcome.InvalidateFrameHistory();
			}
		}
	}

	void Upscaling::RequestReset()
	{
		runOutcome.resetHistory = true;
	}

	void Upscaling::UpdateGameSettings()
	{
		auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
		if (imageSpaceManager && imageSpaceManager->effectList.size() > kFXAAEffectIndex && imageSpaceManager->effectList[kFXAAEffectIndex]) {
			if (upsclEnabled) {
				if (!FXAAStateSaved) {
					FXAAOriginalActive = imageSpaceManager->effectList[kFXAAEffectIndex]->isActive;
					FXAAStateSaved = true;
				}
				imageSpaceManager->effectList[kFXAAEffectIndex]->isActive = false;
			}
		}
	}

	bool Upscaling::IsStartupGuardPassed() const noexcept
	{
		return startupFrameGuard >= kStartupGuardFrames;
	}

	bool Upscaling::OwnsFrameState() const noexcept
	{
		return upsclEnabled && IsStartupGuardPassed() && settings.method != Method::Off && !runOutcome.nativeFallbackLatched;
	}

	void Upscaling::RunOutcome::ConfigureTemporalState(Upscaling& a_owner)
	{
		auto* state = RE::BSGraphics::State::GetSingleton();
		if (!state) {
			return;
		}
		if (a_owner.settings.method == Method::Off) {
			return;
		}
		const bool enabled = a_owner.upsclEnabled || nativeFallbackLatched;
		state->SetTAAState(enabled ? RE::BSGraphics::TAA_STATE::Enabled : RE::BSGraphics::TAA_STATE::Disabled);
	}

	void Upscaling::RestoreAASettings()
	{
		auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
		if (FXAAStateSaved && imageSpaceManager && imageSpaceManager->effectList.size() > kFXAAEffectIndex && imageSpaceManager->effectList[kFXAAEffectIndex]) {
			imageSpaceManager->effectList[kFXAAEffectIndex]->isActive = FXAAOriginalActive;
			FXAAStateSaved = false;
		}
	}

	void Upscaling::ReturnToVanilla()
	{
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		DropDynamicResolutionToFullExtent(rtMgr);

		auto& state = *RE::BSGraphics::State::GetSingleton();
		ResetJitterOffsets(state);

		sampler.Invalidate();

		HBAO.Release(*this);
		ReleaseScaledTargets();
		RestoreAASettings();

		state.SetTAAState(RE::BSGraphics::TAA_STATE::Enabled);
		runOutcome.providerOutputLatched = false;

		currentScale = 1.0f;
		wasUpsclEnabled = false;
		runOutcome.resetHistory = true;
	}
}

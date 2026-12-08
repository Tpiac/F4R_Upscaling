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
	void Upscaling::LoadSettings()
	{
		auto& config = Config::GetSingleton();

const auto rawMethod = config.GetInt("Settings", "iMethod", static_cast<std::int32_t>(settings.method));
	if constexpr (kSoleBackend != Method::Off) {
		settings.method = kSoleBackend;
	} else {
		if (rawMethod >= static_cast<std::int32_t>(Method::Off) && rawMethod <= static_cast<std::int32_t>(Method::XeSS)) {
			settings.method = static_cast<Method>(rawMethod);
		}
	}

		settings.sharpness = std::clamp(config.GetFloat("Settings", "fSharpness", settings.sharpness), 0.0f, 1.0f);
		const auto rawQuality = config.GetInt("Settings", "iQualityMode", static_cast<std::int32_t>(settings.qualityMode));
	if (rawQuality >= 0 && rawQuality <= 3) {
		settings.qualityMode = static_cast<QualityMode>(rawQuality);
	}

settings.qualityScale = std::clamp(config.GetFloat("Settings", "fQualityScale", settings.qualityScale), 0.60f, 0.67f);
	settings.balancedScale = std::clamp(config.GetFloat("Settings", "fBalancedScale", settings.balancedScale), 0.55f, 0.62f);
	settings.performanceScale = std::clamp(config.GetFloat("Settings", "fPerformanceScale", settings.performanceScale), 0.50f, 0.55f);

		settings.anisotropicMipBias = std::clamp(config.GetFloat("Settings", "fAnisotropicMipBias", settings.anisotropicMipBias), -2.0f, 0.0f);

settings.bPipboyMenu = config.GetBool("Settings", "bPipboyMenu", settings.bPipboyMenu);
settings.bExamineMenu = config.GetBool("Settings", "bExamineMenu", settings.bExamineMenu);
settings.bPauseMenu = config.GetBool("Settings", "bPauseMenu", settings.bPauseMenu);

if constexpr (kHasDLSS) {
		settings.enableReflex = config.GetBool("Settings", "bEnableReflex", settings.enableReflex);
		settings.reflexBoost = config.GetBool("Settings", "bReflexBoost", settings.reflexBoost);
		settings.reflexUseFPSLimit = config.GetBool("Settings", "bReflexUseFPSLimit", settings.reflexUseFPSLimit);
		settings.reflexFPSLimit = std::clamp(config.GetFloat("Settings", "fReflexFPSLimit", settings.reflexFPSLimit), 20.0f, 240.0f);

			const auto rawPreset = config.GetInt("Settings", "iDLSSPreset", static_cast<std::int32_t>(settings.dlssPreset));
			if (rawPreset >= 0 && rawPreset <= 3) {
				settings.dlssPreset = static_cast<DLSSPresetChoice>(rawPreset);
			}
		}

		std::string_view methodName = detail::MethodName(settings.method);
		std::string_view qname = detail::QualityName(settings.qualityMode);

		if (settings.method == Method::Off) {
			F4R_Upscaling::g_logger->LogInformation("Settings loaded: method=Off PipboyMenu={} ExamineMenu={} PauseMenu={}",
				settings.bPipboyMenu, settings.bExamineMenu, settings.bPauseMenu);
		}
		else {
			if constexpr (kHasDLSS) {
				if (settings.method == Method::DLSS) {
					F4R_Upscaling::g_logger->LogInformation("Settings loaded: method={} mode={} dlssPreset={} sharpness={} reflex={} mipBias={} PipboyMenu={} ExamineMenu={} PauseMenu={}",
						methodName, qname,
						detail::kDLSSPresetLetters.at(static_cast<std::size_t>(settings.dlssPreset)),
						settings.sharpness, settings.enableReflex ? "enabled" : "disabled",
						settings.anisotropicMipBias,
						settings.bPipboyMenu, settings.bExamineMenu, settings.bPauseMenu);
				} else {
					F4R_Upscaling::g_logger->LogInformation("Settings loaded: method={} mode={} sharpness={} reflex={} mipBias={} PipboyMenu={} ExamineMenu={} PauseMenu={}",
						methodName, qname, settings.sharpness, settings.enableReflex ? "enabled" : "disabled",
						settings.anisotropicMipBias,
						settings.bPipboyMenu, settings.bExamineMenu, settings.bPauseMenu);
				}
			}
			else {
				F4R_Upscaling::g_logger->LogInformation("Settings loaded: method={} mode={} sharpness={} mipBias={} PipboyMenu={} ExamineMenu={} PauseMenu={}",
					methodName, qname, settings.sharpness, settings.anisotropicMipBias,
					settings.bPipboyMenu, settings.bExamineMenu, settings.bPauseMenu);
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
				}
			}
		}
	}

		bool qualityChanged = false;
		bool sharpnessChanged = false;
		bool reflexChanged = false;
		bool mipBiasChanged = false;
		bool scalesChanged = false;
		bool pipboyMenuChanged = false;
		bool examineMenuChanged = false;
		bool pauseMenuChanged = false;
		std::string reflexDesc;
		std::string scalesDesc;

const float sharpness = std::clamp(config.GetFloat("Settings", "fSharpness", settings.sharpness), 0.0f, 1.0f);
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

const float qualityScale = std::clamp(config.GetFloat("Settings", "fQualityScale", settings.qualityScale), 0.60f, 0.67f);
	if (qualityScale != settings.qualityScale) {
		settings.qualityScale = qualityScale;
		scalesChanged = true;
	}

	const float balancedScale = std::clamp(config.GetFloat("Settings", "fBalancedScale", settings.balancedScale), 0.55f, 0.62f);
	if (balancedScale != settings.balancedScale) {
		settings.balancedScale = balancedScale;
		scalesChanged = true;
	}

	const float performanceScale = std::clamp(config.GetFloat("Settings", "fPerformanceScale", settings.performanceScale), 0.50f, 0.55f);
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
	const float reflexFPSLimit = std::clamp(config.GetFloat("Settings", "fReflexFPSLimit", settings.reflexFPSLimit), 20.0f, 240.0f);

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

const float mipBias = std::clamp(config.GetFloat("Settings", "fAnisotropicMipBias", settings.anisotropicMipBias), -2.0f, 0.0f);
	if (mipBias != settings.anisotropicMipBias) {
		settings.anisotropicMipBias = mipBias;
			mipBiasChanged = true;
			samplerCacheValid = false;
		}

		const bool pipboyMenu = config.GetBool("Settings", "bPipboyMenu", settings.bPipboyMenu);
		const bool examineMenu = config.GetBool("Settings", "bExamineMenu", settings.bExamineMenu);
		const bool pauseMenu = config.GetBool("Settings", "bPauseMenu", settings.bPauseMenu);
		pipboyMenuChanged = (pipboyMenu != settings.bPipboyMenu);
		examineMenuChanged = (examineMenu != settings.bExamineMenu);
		pauseMenuChanged = (pauseMenu != settings.bPauseMenu);
		settings.bPipboyMenu = pipboyMenu;
		settings.bExamineMenu = examineMenu;
		settings.bPauseMenu = pauseMenu;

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
		}

		if (pipboyMenuChanged || examineMenuChanged || pauseMenuChanged) {
			std::string line = "Settings updated:";
			if (pipboyMenuChanged)  line += settings.bPipboyMenu  ? " PipboyMenu=true"  : " PipboyMenu=false";
			if (examineMenuChanged) line += settings.bExamineMenu ? " ExamineMenu=true" : " ExamineMenu=false";
			if (pauseMenuChanged)   line += settings.bPauseMenu   ? " PauseMenu=true"   : " PauseMenu=false";
			F4R_Upscaling::g_logger->LogInformation("{}", line);
		}
	}

	void Upscaling::RequestReset()
	{
		resetHistory = true;
	}


	void Upscaling::UpdateGameSettings()
	{
		auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
		if (imageSpaceManager && imageSpaceManager->effectList.size() > 0x11 && imageSpaceManager->effectList[0x11]) {
			if (upsclEnabled) {
				if (!fxaaStateSaved) {
					fxaaOriginalActive = imageSpaceManager->effectList[0x11]->isActive;
					fxaaStateSaved = true;
				}
				imageSpaceManager->effectList[0x11]->isActive = false;
			}
		}

		if (upsclEnabled) {
			auto enableTAAReloc = IsAE() || IsNG() ? REL::Relocation<std::uintptr_t>{ REL::Id<>{ 0x294512 } } : REL::Relocation<std::uintptr_t>{ REL::Id<>{ 0x70681 } };
			auto* taaFlag = reinterpret_cast<bool*>(enableTAAReloc.GetAddress());
			if (!taaFlagSaved) {
				taaFlagOriginal = *taaFlag;
				taaFlagSaved = true;
			}
			*taaFlag = true;
		}
	}

	void Upscaling::RestoreAASettings()
	{
		auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
		if (fxaaStateSaved && imageSpaceManager && imageSpaceManager->effectList.size() > 0x11 && imageSpaceManager->effectList[0x11]) {
			imageSpaceManager->effectList[0x11]->isActive = fxaaOriginalActive;
			fxaaStateSaved = false;
		}

		if (taaFlagSaved) {
			auto enableTAAReloc = IsAE() || IsNG() ? REL::Relocation<std::uintptr_t>{ REL::Id<>{ 0x294512 } } : REL::Relocation<std::uintptr_t>{ REL::Id<>{ 0x70681 } };
			*reinterpret_cast<bool*>(enableTAAReloc.GetAddress()) = taaFlagOriginal;
			taaFlagSaved = false;
		}
	}

	void Upscaling::ReturnToVanilla()
	{
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		SetGlobalDynamicRatio(rtMgr, 1.0f, 1.0f);

		auto& state = *RE::BSGraphics::State::GetSingleton();
		state.offsetX = 0.0f;
		state.offsetY = 0.0f;

		samplerBiasActive = false;
		samplerCacheValid = false;

		InvalidateFlareDepth();
		ReleaseHBAOCache();
		ReleaseScaledTargets();
		RestoreAASettings();

		currentScale = 1.0f;
		wasUpsclEnabled = false;
		resetHistory = true;
	}
}

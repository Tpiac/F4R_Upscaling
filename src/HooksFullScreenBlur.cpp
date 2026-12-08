#include "PCH.hpp"
#include "Upscaling.hpp"
#include "HooksRuntime.hpp"

#include <optional>

#include "REL/Hooks/Vft.hpp"

namespace
{
	using namespace RE;
	using namespace RE::BSGraphics;
	using namespace F4R_Upscaling;
	constexpr std::uint32_t kEffectFullScreenBlur = static_cast<std::uint32_t>(
		RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_FULLSCREEN_BLUR);
	using FullScreenBlur_UpdateParamsFunc = bool(void*, void*);
	FullScreenBlur_UpdateParamsFunc* g_originalFullScreenBlur_UpdateParams = nullptr;
	std::optional<REL::Hooks::Vft<FullScreenBlur_UpdateParamsFunc>> g_vftFullScreenBlur_UpdateParams;
	bool g_fullScreenBlurHookInstalled = false;
	bool g_fullScreenBlurHookFailed = false;

	bool Hook_FullScreenBlur_UpdateParams(void* a_this, void* a_param)
	{
		auto& up = Upscaling::GetSingleton();
		auto* ism = RE::ImageSpaceManager::GetSingleton();

		const bool compensate = up.upsclEnabled && up.currentScale < 0.999f &&
			up.currentScale > 0.001f && up.scaledTargetsOverridden && ism != nullptr;

		float savedBlurRadius = 0.0f;
		if (compensate) {
			savedBlurRadius = ism->currentEOFData.modData.blurRadius;
			ism->currentEOFData.modData.blurRadius = savedBlurRadius * up.currentScale;
		}

		const bool result = g_originalFullScreenBlur_UpdateParams(a_this, a_param);

		if (compensate) {
			ism->currentEOFData.modData.blurRadius = savedBlurRadius;
		}

		return result;
	}
}

namespace F4R_Upscaling
{
	void EnsureFullScreenBlurHook()
	{
		if (g_fullScreenBlurHookInstalled || g_fullScreenBlurHookFailed) {
			return;
		}

		auto* ism = RE::ImageSpaceManager::GetSingleton();
		if (!ism) {
			return;
		}

		using Index = decltype(ism->effectList)::size_type;
		const auto index = static_cast<Index>(kEffectFullScreenBlur);
		if (index >= ism->effectList.size()) {
			return;
		}

		auto* effect = ism->effectList[index];
		if (!effect) {
			return;
		}

		auto** vtable = *reinterpret_cast<void***>(effect);
		if (!vtable) {
			return;
		}

		static bool s_vtableCompared = false;
		if (!s_vtableCompared) {
			s_vtableCompared = true;
			const auto live = *reinterpret_cast<std::uintptr_t*>(effect);
			const auto stat = RE::VTABLE::ImageSpaceEffectFullScreenBlur[0].GetAddress();
			if (live != stat) {
				F4R_Upscaling::g_logger->LogError("FullScreenBlur vtable mismatch: live=0x{:X} static=0x{:X}; hook not installed", live, stat);
				g_fullScreenBlurHookFailed = true;
				return;
			}
		}

		if (!g_vftFullScreenBlur_UpdateParams) {
			g_vftFullScreenBlur_UpdateParams.emplace(
				"ImageSpaceEffectFullScreenBlur",
				RE::VTABLE::ImageSpaceEffectFullScreenBlur[0],
				9,
				&Hook_FullScreenBlur_UpdateParams,
				F4R_Upscaling::g_logger);
			g_vftFullScreenBlur_UpdateParams->Setup(**F4SE::GetTrampoline());
			g_vftFullScreenBlur_UpdateParams->Enable();
			g_originalFullScreenBlur_UpdateParams = g_vftFullScreenBlur_UpdateParams->get();
			g_fullScreenBlurHookInstalled = g_vftFullScreenBlur_UpdateParams->GetIsEnabled();
			if (!g_fullScreenBlurHookInstalled) {
				g_fullScreenBlurHookFailed = true;
				LogHookResult("FullScreenBlur_UpdateParams", 0);
			}
		}
	}
}


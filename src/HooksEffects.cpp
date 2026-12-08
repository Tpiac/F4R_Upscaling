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
	using TAA_OffWhileUpscFunc = bool(ImageSpaceEffectTemporalAA*);

	TAA_OffWhileUpscFunc* g_originalTAA_OffWhileUpsc = nullptr;
	std::optional<REL::Hooks::Vft<TAA_OffWhileUpscFunc>> g_vftTAA_OffWhileUpsc;

	bool Hook_TAA_OffWhileUpsc(ImageSpaceEffectTemporalAA* a_this)
	{
		auto& up = Upscaling::GetSingleton();
		if (up.upsclEnabled) {
			return false;
		}
		return g_originalTAA_OffWhileUpsc(a_this);
	}

	struct VatsSettleGate
	{
		std::uint32_t fx12Stable = 0;
	};

	VatsSettleGate g_vatsSettle;

	inline bool VatsSplitDeferred(VatsSettleGate& a_gate)
	{
		bool vats = false;
		if (auto* ui = RE::UI::GetSingleton()) {
			static const RE::BSFixedString vatsMenu("VATSMenu");
			vats = ui->IsMenuOpen(vatsMenu).value_or(false);
		}

		constexpr auto fxVatsTarget = static_cast<std::size_t>(
			RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_VATS_TARGET);
		constexpr std::uint32_t kVatsStableFrames = 20;

		bool deferred = false;
		if (vats) {
			bool fx12 = false;
			if (auto* ism = RE::ImageSpaceManager::GetSingleton()) {
				if (ism->effectList.size() > fxVatsTarget && ism->effectList[fxVatsTarget]) {
					fx12 = ism->effectList[fxVatsTarget]->isActive;
				}
			}
			a_gate.fx12Stable = fx12 ?
									(a_gate.fx12Stable < kVatsStableFrames ? a_gate.fx12Stable + 1 : kVatsStableFrames) :
									0;
			deferred = a_gate.fx12Stable < kVatsStableFrames;
		}
		else {
			a_gate.fx12Stable = 0;
			deferred = false;
		}

		return deferred;
	}

	constexpr std::uint32_t kEffectHdrCs = static_cast<std::uint32_t>(
		RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_HDR_CS);
	constexpr std::uint32_t kEffectRefraction = static_cast<std::uint32_t>(
		RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_REFRACTION);
	constexpr std::uint32_t kEffectDepthOfField = static_cast<std::uint32_t>(
		RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_DEPTH_OF_FIELD);
	constexpr std::uint32_t kEffectDepthOfFieldSplitScreen = static_cast<std::uint32_t>(
		RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_DEPTH_OF_FIELD_SPLIT_SCREEN);
	constexpr std::uint32_t kEffectFullScreenColor = static_cast<std::uint32_t>(
		RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_FULLSCREEN_COLOR);

	inline RE::ImageSpaceEffect* GetImageSpaceEffect(std::uint32_t a_index)
	{
		auto* ism = RE::ImageSpaceManager::GetSingleton();
		if (!ism) {
			return nullptr;
		}
		using Index = decltype(ism->effectList)::size_type;
		const auto index = static_cast<Index>(a_index);
		if (index >= ism->effectList.size()) {
			return nullptr;
		}
		return ism->effectList[index];
	}

	inline bool IsEffectActive(RE::ImageSpaceEffect* a_effect)
	{
		if (!a_effect) {
			return false;
		}
		return a_effect->IsActive();
	}

	using Effects_PreserveJitterFunc = void(void*, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);
	Effects_PreserveJitterFunc* g_originalEffects_PreserveJitter = nullptr;

	void Hook_Effects_PreserveJitter(void* a_this, std::uint32_t a_p2, std::uint32_t a_p3, std::uint32_t a_p4, std::uint32_t a_p5)
	{
		auto& up = Upscaling::GetSingleton();
		auto& state = *State::GetSingleton();
		float savedX = state.offsetX;
		float savedY = state.offsetY;

		if (!up.upsclEnabled || a_p2 != 0 || a_p3 != 13 || !up.HasScaledTargets() || VatsSplitDeferred(g_vatsSettle)) {
			g_originalEffects_PreserveJitter(a_this, a_p2, a_p3, a_p4, a_p5);
			state.offsetX = savedX;
			state.offsetY = savedY;
			return;
		}

		g_originalEffects_PreserveJitter(a_this, 0, kEffectHdrCs - 1, a_p4, a_p5);

		bool entered = up.EnterFullExtentPass(Upscaling::ProxyPass::IsFirst, Upscaling::kProxyCopyIn, true);
		g_originalEffects_PreserveJitter(a_this, kEffectHdrCs, kEffectRefraction, a_p4, a_p5);
		if (entered) {
			up.ExitFullExtentPass(Upscaling::ProxyPass::IsFirst, Upscaling::kProxyMainTempOut);
		}

		if (IsEffectActive(GetImageSpaceEffect(kEffectDepthOfField))) {
			g_originalEffects_PreserveJitter(a_this, kEffectDepthOfField, kEffectDepthOfField, a_p4, a_p5);
		}

		entered = up.EnterFullExtentPass(Upscaling::ProxyPass::IsSecond, Upscaling::kProxyCopyIn, false);
		g_originalEffects_PreserveJitter(a_this, kEffectDepthOfFieldSplitScreen, kEffectFullScreenColor, a_p4, a_p5);
		if (entered) {
			up.ExitFullExtentPass(Upscaling::ProxyPass::IsSecond, Upscaling::kProxyMainTempOut);
		}

		state.offsetX = savedX;
		state.offsetY = savedY;
	}

	using VatsTarget_SetPixelConstantFunc = void(void*, std::uint32_t, float, float);
	VatsTarget_SetPixelConstantFunc* g_originalVatsTarget_SetPixelConstant = nullptr;

	void Hook_VatsTarget_SetPixelConstant(void* a_param, std::uint32_t a_slot, float a_f3, float a_f4)
	{
		auto& up = Upscaling::GetSingleton();
		if (up.upsclEnabled && up.currentScale < 0.999f && up.currentScale > 0.001f) {
			a_f3 *= up.currentScale;
			a_f4 *= up.currentScale;
		}
		g_originalVatsTarget_SetPixelConstant(a_param, a_slot, a_f3, a_f4);
	}
}

namespace F4R_Upscaling
{
	void InstallTAAOffWhileUpscHook()
	{
		{
			if (!g_vftTAA_OffWhileUpsc) {
				g_vftTAA_OffWhileUpsc.emplace(
					"ImageSpaceEffectTemporalAA",
					RE::VTABLE::ImageSpaceEffectTemporalAA[0],
					8,
					&Hook_TAA_OffWhileUpsc,
					F4R_Upscaling::g_logger);
				g_vftTAA_OffWhileUpsc->Setup(**F4SE::GetTrampoline());
				g_vftTAA_OffWhileUpsc->Enable();
				g_originalTAA_OffWhileUpsc = g_vftTAA_OffWhileUpsc->get();
				if (!g_vftTAA_OffWhileUpsc->GetIsEnabled()) {
					LogHookResult("TAA_OffWhileUpsc", 0);
				}
			}
		}
	}

	void InstallEffectsPreserveJitterHook()
	{
		{
			
			auto addr = ResolveAddr(REL::Id<>{ 587723 }, 0x9F, REL::Id<>{ 0x235FF2 }, 0x83);
			
			auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_Effects_PreserveJitter));
			
			g_originalEffects_PreserveJitter = reinterpret_cast<Effects_PreserveJitterFunc*>(result);
			
			LogHookResult("Effects_PreserveJitter", result);
		}
	}

	void InstallVatsTargetSetPixelConstantHook()
	{
		{
			bool vatsHooked = false;
			if (IsAE() || IsNG()) {
				auto addr = REL::Relocation{ REL::Id<>{ 0x235E9F } }.GetAddress() + 0x110;
				if (*reinterpret_cast<std::uint8_t*>(addr) == 0xE8) {
					auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_VatsTarget_SetPixelConstant));
					g_originalVatsTarget_SetPixelConstant = reinterpret_cast<VatsTarget_SetPixelConstantFunc*>(result);
					vatsHooked = (result != 0);
				}
			}
			else {
				auto addr = REL::Relocation{ REL::Id<>{ 0xFE897 } }.GetAddress() + 0xBB;
				if (*reinterpret_cast<std::uint8_t*>(addr) == 0xE8) {
					auto result = F4SE::GetTrampoline()->WriteCall5(addr, reinterpret_cast<std::uintptr_t>(&Hook_VatsTarget_SetPixelConstant));
					g_originalVatsTarget_SetPixelConstant = reinterpret_cast<VatsTarget_SetPixelConstantFunc*>(result);
					vatsHooked = (result != 0);
				}
			}
			LogHookResult("VatsTargetOutline", vatsHooked ? 1 : 0);
		}
	}
}


#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <d3d12.h>

#if !defined(F4R_HAS_DLSS) || !defined(F4R_HAS_FSR3) || !defined(F4R_HAS_XESS) || !defined(F4R_HAS_STREAMLINE) || !defined(F4R_DEFAULT_METHOD)
#error "Build configuration is missing: F4R_HAS_DLSS/F4R_HAS_FSR3/F4R_HAS_XESS/F4R_HAS_STREAMLINE/F4R_DEFAULT_METHOD (see xmake.lua)"
#endif

#if F4R_HAS_DLSS && !F4R_HAS_STREAMLINE
#error "The DLSS backend requires Streamline"
#endif

namespace RE::BSGraphics
{
	class RenderTargetManager;
	class State;
}

namespace REX::Logging
{
	class ILogger;
}

namespace F4R_Upscaling
{
	inline std::shared_ptr<REX::Logging::ILogger> g_logger;

	template <class T>
	inline void SafeRelease(T*& a_ptr) noexcept
	{
		if (a_ptr) {
			a_ptr->Release();
			a_ptr = nullptr;
		}
	}

	inline constexpr std::array<float, 4> kClearZero{ 0.0f, 0.0f, 0.0f, 0.0f };

	inline void UnbindComputePipeline(ID3D11DeviceContext* a_context, std::uint32_t a_numSRVs, std::uint32_t a_numUAVs, std::uint32_t a_numCBs)
	{
		if (!a_context) {
			return;
		}
		ID3D11ShaderResourceView* nullSRVs[16] = {};
		ID3D11UnorderedAccessView* nullUAVs[8] = {};
		ID3D11Buffer* nullCBs[2] = {};
		a_numSRVs = std::min(a_numSRVs, static_cast<std::uint32_t>(std::size(nullSRVs)));
		a_numUAVs = std::min(a_numUAVs, static_cast<std::uint32_t>(std::size(nullUAVs)));
		a_numCBs = std::min(a_numCBs, static_cast<std::uint32_t>(std::size(nullCBs)));
		a_context->CSSetShaderResources(0, a_numSRVs, nullSRVs);
		a_context->CSSetUnorderedAccessViews(0, a_numUAVs, nullUAVs, nullptr);
		a_context->CSSetConstantBuffers(0, a_numCBs, nullCBs);
		a_context->CSSetShader(nullptr, nullptr, 0);
	}

	inline bool ShouldLogOnce(std::string_view a_key)
	{
		static std::mutex loggedMutex;
		static std::set<std::string, std::less<>> loggedKeys;
		std::scoped_lock lock(loggedMutex);
		if (loggedKeys.find(a_key) != loggedKeys.end()) {
			return false;
		}
		loggedKeys.emplace(a_key);
		return true;
	}

	[[nodiscard]] inline std::uint32_t ScaledExtent(std::uint32_t a_extent, float a_scale) noexcept
	{
		if (!std::isfinite(a_scale) || a_scale <= 0.0f) {
			return 0;
		}
		return static_cast<std::uint32_t>(static_cast<float>(a_extent) * a_scale);
	}

	inline bool IsAE()
	{
		return F4SE::IsRuntimeOnlyAE();
	}

	inline bool IsNG()
	{
		return F4SE::IsRuntimeOnlyNG();
	}

	inline bool IsOG()
	{
		return !IsAE() && !IsNG();
	}

	[[nodiscard]] inline std::pair<float, float> GetCameraNearFar() noexcept
	{
		std::pair<float, float> nearFar{ 0.0f, 1.0f };
		if (IsOG()) {
			nearFar.first = *reinterpret_cast<float*>(
				REL::Relocation<std::uintptr_t>{ REL::Id<>{ 0xE281 } }.GetAddress());
			nearFar.second = *reinterpret_cast<float*>(
				REL::Relocation<std::uintptr_t>{ REL::Id<>{ 0xEA19D } }.GetAddress());
		}
		else {
			nearFar.first = *reinterpret_cast<float*>(
				REL::Relocation<std::uintptr_t>{ REL::Id<>{ 0x296532 } }.GetAddress());
			nearFar.second = *reinterpret_cast<float*>(
				REL::Relocation<std::uintptr_t>{ REL::Id<>{ 0x296533 } }.GetAddress());
		}
		return nearFar;
	}

	constexpr std::uint32_t ToRenderTargetIndex(RE::BSGraphics::RenderTargetID a_id) noexcept
	{
		return static_cast<std::uint32_t>(a_id);
	}

	inline std::uint32_t ResolveRenderTargetID(RE::BSGraphics::RenderTargetID a_id)
	{
		auto* manager = RE::BSGraphics::RenderTargetManager::GetSingleton();
		return manager ? manager->GetRenderTargetPlatformID(static_cast<std::size_t>(a_id)) : 0;
	}

	inline std::uint32_t ResolveRenderTargetID(std::uint32_t a_logicalID)
	{
		auto* manager = RE::BSGraphics::RenderTargetManager::GetSingleton();
		return manager ? manager->GetRenderTargetPlatformID(a_logicalID) : 0;
	}

	inline std::uint32_t ResolveDepthStencilID(RE::BSGraphics::DepthStencilTargetID a_id)
	{
		auto* manager = RE::BSGraphics::RenderTargetManager::GetSingleton();
		return manager ? manager->GetDepthStencilTargetPlatformID(static_cast<std::size_t>(a_id)) : 0;
	}

	inline float GetDynamicWidthRatio(RE::BSGraphics::RenderTargetManager& a_rtMgr)
	{
		return a_rtMgr.GetDynamicWidthRatio();
	}

	inline float GetDynamicHeightRatio(RE::BSGraphics::RenderTargetManager& a_rtMgr)
	{
		return a_rtMgr.GetDynamicHeightRatio();
	}

	inline constexpr float kScaleEpsilon = 0.999f;
	inline constexpr float kMinValidScale = 0.001f;

	inline constexpr std::uint32_t kDispatchGroupSize = 8;
	inline constexpr std::uint8_t kCallOpcode = 0xE8;
	inline constexpr std::uint32_t kStartupGuardFrames = 5;

	[[nodiscard]] inline bool IsFullExtentScale(float a_scale) noexcept
	{
		return a_scale >= kScaleEpsilon;
	}

	[[nodiscard]] inline bool IsScaledScale(float a_scale) noexcept
	{
		return a_scale < kScaleEpsilon;
	}

	inline bool IsDynamicResolutionActivated(RE::BSGraphics::RenderTargetManager& a_rtMgr)
	{
		return a_rtMgr.IsDynamicResolutionCurrentlyActivated();
	}

	inline void DropDynamicResolutionToFullExtent(RE::BSGraphics::RenderTargetManager& a_rtMgr)
	{
		a_rtMgr.SetDynamicResolutionState(1.0f, 1.0f, false);
	}

	inline bool IsDynamicViewportDefault(RE::BSGraphics::RenderTargetManager& a_rtMgr)
	{
		return a_rtMgr.IsUsingDynamicResolutionViewportAsDefaultViewport();
	}

	inline void SetDynamicViewportDefault(RE::BSGraphics::RenderTargetManager& a_rtMgr, bool a_useDynamicViewport)
	{
		a_rtMgr.SetUseDynamicResolutionViewportAsDefaultViewport(a_useDynamicViewport);
	}

	inline void ResetJitterOffsets(RE::BSGraphics::State& a_state) noexcept
	{
		a_state.offsetX = 0.0f;
		a_state.offsetY = 0.0f;
	}

	using SetCurrentViewportDefaultFunc = void(RE::BSGraphics::RenderTargetManager*);

	inline SetCurrentViewportDefaultFunc* GetSetCurrentViewportDefault()
	{
		const std::uintptr_t id = IsOG() ? 158420ull : 2277192ull;
		return reinterpret_cast<SetCurrentViewportDefaultFunc*>(
			REL::Relocation{ REL::Id<>{ id } }.GetAddress());
	}

	enum class Method : std::int32_t
	{
		Off = 0,
		FSR3 = 1,
		DLSS = 2,
		XeSS = 3
	};

	inline constexpr bool kHasDLSS = F4R_HAS_DLSS != 0;
	inline constexpr bool kHasFSR3 = F4R_HAS_FSR3 != 0;
	inline constexpr bool kHasXeSS = F4R_HAS_XESS != 0;
	inline constexpr std::int32_t kBackendCount = (kHasDLSS ? 1 : 0) + (kHasFSR3 ? 1 : 0) + (kHasXeSS ? 1 : 0);
	inline constexpr Method kSoleBackend = kBackendCount == 1 ? (kHasDLSS ? Method::DLSS : (kHasFSR3 ? Method::FSR3 : Method::XeSS)) : Method::Off;
	inline constexpr Method kDefaultMethod = static_cast<Method>(F4R_DEFAULT_METHOD);

	enum class DLSSPresetChoice : std::int32_t
	{
		J = 0,
		K = 1,
		L = 2,
		M = 3
	};

	enum class QualityMode : std::int32_t
	{
		Native = 0,
		Quality = 1,
		Balanced = 2,
		Performance = 3
	};

	namespace detail
	{
		inline std::string_view MethodName(Method a_method)
		{
			switch (a_method) {
				case Method::FSR3:
					return "FSR3";
				case Method::DLSS:
					return "DLSS";
				case Method::XeSS:
					return "XeSS";
				case Method::Off:
					return "Off";
			}
			return "Off";
		}

		inline std::string_view QualityName(QualityMode a_qualityMode)
		{
			switch (a_qualityMode) {
				case QualityMode::Quality:
					return "Quality";
				case QualityMode::Balanced:
					return "Balanced";
				case QualityMode::Performance:
					return "Performance";
				case QualityMode::Native:
				default:
					return "Native";
			}
		}
	}

	struct Settings
	{
		Method method = kDefaultMethod;

		float sharpness = 0.5f;
		float anisotropicMipBias = 0.0f;
		QualityMode qualityMode = QualityMode::Native;

		float qualityScale = 0.6666667f;
		float balancedScale = 0.5882353f;
		float performanceScale = 0.5f;

		bool enableReflex = false;
		bool reflexBoost = false;
		bool reflexUseFPSLimit = false;
		float reflexFPSLimit = 60.0f;

		DLSSPresetChoice DLSSPreset = DLSSPresetChoice::K;
	};

	struct Texture2D
	{
		ID3D11Texture2D* resource = nullptr;
		ID3D11ShaderResourceView* srv = nullptr;
		ID3D11UnorderedAccessView* uav = nullptr;
		ID3D11RenderTargetView* rtv = nullptr;

		~Texture2D()
		{
			SafeRelease(uav);
			SafeRelease(srv);
			SafeRelease(rtv);
			SafeRelease(resource);
		}
	};

	inline constexpr std::uint32_t kSamplerCount = 320;

	struct SamplerStates
	{
		std::array<ID3D11SamplerState*, kSamplerCount> a{};
	};

	struct SharedTexture2D
	{
		ID3D11Texture2D* resource = nullptr;
		ID3D11ShaderResourceView* srv = nullptr;
		ID3D11UnorderedAccessView* uav = nullptr;
		ID3D12Resource* resource12 = nullptr;

		~SharedTexture2D()
		{
			SafeRelease(uav);
			SafeRelease(srv);
			SafeRelease(resource);
			SafeRelease(resource12);
		}
	};
}

#include "ENB.hpp"

namespace F4R_Upscaling
{
	inline std::optional<std::filesystem::file_time_type> GetFileWriteTime(const std::filesystem::path& a_path)
	{
		std::error_code ec;
		const auto writeTime = std::filesystem::last_write_time(a_path, ec);
		if (ec) {
			return std::nullopt;
		}

		return writeTime;
	}

	inline SamplerStates* GetGlobalSamplers()
	{
		std::uintptr_t id = IsOG() ? 0xAD18ull : 0x294447ull;
		return reinterpret_cast<SamplerStates*>(
			REL::Relocation<std::uintptr_t>{ REL::Id<>{ id } }.GetAddress());
	}

	inline ID3D11Device* GetRenderer()
	{
		auto* rd = RE::BSGraphics::RendererData::GetSingleton();
		if (!rd) {
			return nullptr;
		}
		return (g_enbLoaded && g_realDevice) ? g_realDevice : reinterpret_cast<ID3D11Device*>(rd->device);
	}

	inline ID3D11DeviceContext* GetImmediateContext()
	{
		auto* rd = RE::BSGraphics::RendererData::GetSingleton();
		if (!rd) {
			return nullptr;
		}
		return (g_enbLoaded && g_realContext) ? g_realContext : reinterpret_cast<ID3D11DeviceContext*>(rd->context);
	}

	[[nodiscard]] inline DXGI_FORMAT ToUnormFormat(DXGI_FORMAT a_format) noexcept
	{
		return a_format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? DXGI_FORMAT_R8G8B8A8_UNORM : a_format;
	}

	[[nodiscard]] inline std::string DxgiFormatName(DXGI_FORMAT a_format)
	{
		switch (a_format) {
			case DXGI_FORMAT_UNKNOWN:
				return "UNKNOWN";
			case DXGI_FORMAT_R32G32B32A32_FLOAT:
				return "R32G32B32A32_FLOAT";
			case DXGI_FORMAT_R16G16B16A16_TYPELESS:
				return "R16G16B16A16_TYPELESS";
			case DXGI_FORMAT_R16G16B16A16_FLOAT:
				return "R16G16B16A16_FLOAT";
			case DXGI_FORMAT_R10G10B10A2_UNORM:
				return "R10G10B10A2_UNORM";
			case DXGI_FORMAT_R11G11B10_FLOAT:
				return "R11G11B10_FLOAT";
			case DXGI_FORMAT_R8G8B8A8_UNORM:
				return "R8G8B8A8_UNORM";
			case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
				return "R8G8B8A8_UNORM_SRGB";
			default:
				break;
		}
		return std::format("Unknown({})", static_cast<std::uint32_t>(a_format));
	}

	struct UnscaledPassState
	{
		float widthScale = 1.0f;
		float heightScale = 1.0f;
		bool active = false;
		bool viewportDefault = false;
		float offsetX = 0.0f;
		float offsetY = 0.0f;

		[[nodiscard]] static UnscaledPassState Capture(
			RE::BSGraphics::RenderTargetManager* a_manager,
			RE::BSGraphics::State* a_state) noexcept
		{
			UnscaledPassState captured{};
			if (a_manager) {
				captured.widthScale = GetDynamicWidthRatio(*a_manager);
				captured.heightScale = GetDynamicHeightRatio(*a_manager);
				captured.active = IsDynamicResolutionActivated(*a_manager);
				captured.viewportDefault = IsDynamicViewportDefault(*a_manager);
			}
			if (a_state) {
				captured.offsetX = a_state->offsetX;
				captured.offsetY = a_state->offsetY;
			}
			return captured;
		}

		void Apply(
			RE::BSGraphics::RenderTargetManager* a_manager,
			RE::BSGraphics::State* a_state) const noexcept
		{
			if (a_manager) {
				a_manager->SetDynamicResolutionState(widthScale, heightScale, active);
				SetDynamicViewportDefault(*a_manager, viewportDefault);
				GetSetCurrentViewportDefault()(a_manager);
			}
			if (a_state) {
				a_state->offsetX = offsetX;
				a_state->offsetY = offsetY;
			}
		}
	};

	struct FullResRenderScope
	{
		explicit FullResRenderScope(bool a_active) noexcept
			: manager(a_active ? RE::BSGraphics::RenderTargetManager::GetSingleton() : nullptr),
			  state(a_active ? RE::BSGraphics::State::GetSingleton() : nullptr)
		{
			saved = UnscaledPassState::Capture(manager, state);
			UnscaledPassState{}.Apply(manager, state);
		}

		~FullResRenderScope() noexcept
		{
			saved.Apply(manager, state);
		}

		FullResRenderScope(const FullResRenderScope&) = delete;
		FullResRenderScope(FullResRenderScope&&) = delete;
		FullResRenderScope& operator=(const FullResRenderScope&) = delete;
		FullResRenderScope& operator=(FullResRenderScope&&) = delete;

	private:
		RE::BSGraphics::RenderTargetManager* manager = nullptr;
		RE::BSGraphics::State* state = nullptr;
		UnscaledPassState saved{};
	};

	inline bool IsPipboyRenderTarget(const RE::Interface3D::Renderer& a_renderer) noexcept
	{
		if (a_renderer.customRenderTarget != -1) {
			const auto target = static_cast<std::uint32_t>(a_renderer.customRenderTarget);
			return target == ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kPipboy) ||
				   target == ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kPipboySwap);
		}
		if (a_renderer.postfx == RE::Interface3D::PostEffect::HUDGlass ||
			a_renderer.postfx == RE::Interface3D::PostEffect::HUDGlassWithMod) {
			return false;
		}
		return a_renderer.omsize == RE::Interface3D::OffscreenMenuSize::Pipboy;
	}
}

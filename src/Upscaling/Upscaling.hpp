#pragma once

#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <tuple>

#include "Common.hpp"
#include "Providers/UpscalingProvider.hpp"

namespace F4R_Upscaling
{
	class Upscaling
	{
	public:
		enum class ExtentPhase : std::uint8_t
		{
			SSLR = 0,
			CompositePrimary,
			CompositeSecondary,
			Count
		};

		[[nodiscard]] static Upscaling& GetSingleton();

		Upscaling(const Upscaling&) = delete;
		Upscaling(Upscaling&&) = delete;
		Upscaling& operator=(const Upscaling&) = delete;
		Upscaling& operator=(Upscaling&&) = delete;
		~Upscaling();

		void Init();
		void LoadSettings();

		void InstallHooks();

		void Update();
		void CommitDynamicResolution();

		void OverrideSamplerStates();
		void ResetSamplerStates();

		void RefreshSamplerCache(SamplerStates* a_states, float a_bias);
		void RebuildSamplerCache(float a_bias);

		void UpdateGameSettings();
		void RestoreAASettings();
		void ReturnToVanilla();
		void EnsureUpscalerResources();
		void PollRuntimeSettings();
		void RequestReset();
		void QueueNativeFallback();
		void ReleaseFrameStateToNative();

		void RefreshHBAOCache();
		void ReleaseHBAOCache();
		void EnsureSharpenResources(
			ID3D11Device* a_device,
			std::uint32_t a_width,
			std::uint32_t a_height,
			DXGI_FORMAT a_textureFormat,
			DXGI_FORMAT a_srvFormat);
		void EnsureMotionVectorFixResources(ID3D11Device* a_device);
		void EnsureSeamResources(
			ID3D11Device* a_device,
			std::uint32_t a_width,
			std::uint32_t a_height,
			DXGI_FORMAT a_colorTextureFormat,
			DXGI_FORMAT a_colorSrvFormat);
		void EnsureChainInputResources(ID3D11Device* a_device);
		bool DispatchInputPrepare(std::uint32_t a_width, std::uint32_t a_height);
		bool PrepareMVFixInputs(std::uint32_t a_width, std::uint32_t a_height);
		bool PrepareProviderInputs(std::uint32_t a_width, std::uint32_t a_height, Method a_method);
		void RestoreChainBuffers(std::uint32_t a_width, std::uint32_t a_height);
		bool RunSpatialRecovery(std::uint32_t a_renderWidth, std::uint32_t a_renderHeight);
		bool RunSeamForRange();
		void ConfigureTemporalState();
		[[nodiscard]] bool IsStartupGuardPassed() const noexcept;
		[[nodiscard]] bool OwnsFrameState() const noexcept;
		void LatchWorldCamera();
		bool OwnWorldFrame(std::uint32_t a_frame);
		void DiscardWorldFrame();
		void EnterUiScope();
		void LeaveUiScope();
		void ReturnChainToFullExtent();
		void OverrideVATSMask();
		void ReinstateVATSMask();
		void FinishSeamBeforeUI();
		void ReleaseHeldChainTriangle();
		void ReleaseSeamResources();
		bool EnterHBAO();
		void ExitHBAO();

		void RebuildScaledProxies(float a_widthRatio, float a_heightRatio);
		bool OpenExtentPhase(ExtentPhase a_pass, std::span<const std::uint32_t> a_copyIn,
			bool a_clearProxies);
		void CloseExtentPhase(std::span<const std::uint32_t> a_copyOut);
		void CancelExtentPhase();
		bool StageExtentDepth();
		void UnstageExtentDepth();
		void ReassertFullExtentOverride();
		[[nodiscard]] bool WillDeferredScatterRun() const;
		void AcquirePooledSSLRProxy();
		void ReleasePooledSSLRProxy();
		void BeginSSLRPass();
		void EndSSLRPass();
		void PushUnitScreenTriangle();
		void PopUnitScreenTriangle();
		void ReleaseScaledTargets();

		Settings settings;

		bool upsclEnabled = false;
		bool wasUpsclEnabled = false;
		bool resetHistory = false;
		bool samplerBiasActive = false;

		ID3D11ComputeShader* MVFixShader = nullptr;
		ID3D11ComputeShader* RCASShader = nullptr;
		ID3D11Buffer* RCASCB = nullptr;

		std::unique_ptr<Texture2D> seamColor;
		std::unique_ptr<Texture2D> seamDepth;
		std::unique_ptr<Texture2D> seamMotion;
		std::unique_ptr<Texture2D> seamTransparency;
		std::unique_ptr<Texture2D> reactiveMaskHint;
		std::unique_ptr<Texture2D> seamSharpenTexture;
		std::unique_ptr<Texture2D> edgeClampTexture;
		ID3D11ComputeShader* seamPrepareShader = nullptr;
		ID3D11Buffer* seamPrepareCB = nullptr;
		ID3D11Buffer* seamMVFixCB = nullptr;
		ID3D11Buffer* seamViewDepthCB = nullptr;
		ID3D11VertexShader* fullscreenTriangleVS = nullptr;
		ID3D11PixelShader* depthRefractionShader = nullptr;
		ID3D11PixelShader* aboveWaterStencilShader = nullptr;
		ID3D11PixelShader* chainTargetsShader = nullptr;
		ID3D11PixelShader* edgeClampShader = nullptr;
		ID3D11Buffer* seamResolveCB = nullptr;
		ID3D11Buffer* seamNearestCB = nullptr;
		ID3D11Buffer* edgeClampCB = nullptr;
		ID3D11SamplerState* seamLinearClamp = nullptr;
		ID3D11RasterizerState* seamRasterizer = nullptr;
		ID3D11BlendState* seamBlend = nullptr;
		ID3D11DepthStencilState* seamDepthWriteState = nullptr;
		ID3D11DepthStencilState* seamStencilWriteState = nullptr;
		std::unique_ptr<Texture2D> chainDepthCopy;
		std::unique_ptr<Texture2D> chainRefractionCopy;
		std::unique_ptr<Texture2D> chainMotionCopy;
		std::unique_ptr<Texture2D> chainMaterialCopy;
		ID3D11ShaderResourceView* chainStencilSRV = nullptr;
		std::unique_ptr<Texture2D> VATSMaskTarget;
		RE::BSGraphics::RenderTarget VATSMaskOriginal{};
		bool VATSMaskOverridden = false;
		bool VATSMaskWritten = false;
		RE::NiPointer<RE::BSTriShape> chainTriangleOriginal;
		bool chainTriangleAtUnit = false;
		bool providerOutputLatched = false;
		std::uint32_t spatialRecoveryRun = 0;

		bool inImageSpaceScope = false;
		bool uiFullEffectsPath = false;
		bool uiResolveExpected = false;
		bool seamRangeHookEntered = false;
		bool runUpscalerThisFrame = false;
		bool nativeFallbackPending = false;
		bool nativeFallbackLatched = false;
		bool worldFrameValid = false;
		std::uint32_t worldFrameCount = UINT32_MAX;
		std::uint32_t claimedWorldFrame = UINT32_MAX;
		bool previousWorldOriginValid = false;
		std::uint32_t previousWorldOriginFrame = UINT32_MAX;
		std::array<float, 3> previousWorldOrigin{};
		std::uint32_t lastScreenWidth = 0;
		std::uint32_t lastScreenHeight = 0;

		static constexpr std::uint32_t kScaledTargetSpan = static_cast<std::uint32_t>(std::tuple_size_v<decltype(RE::BSGraphics::RendererData::renderTargets)>);

		struct HBAOSlot
		{
			ID3D11Texture2D* texture = nullptr;
			ID3D11Texture2D* copyTexture = nullptr;
			ID3D11RenderTargetView* rtView = nullptr;
			ID3D11ShaderResourceView* srView = nullptr;
			ID3D11ShaderResourceView* copySRView = nullptr;
			ID3D11UnorderedAccessView* uaView = nullptr;
		};

		static constexpr std::uint32_t kHBAOProxyTargetCount = 2;
		static constexpr std::array<std::uint32_t, kHBAOProxyTargetCount> kHBAOProxyTargets = { ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferNormal), ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kAmbientOcclusion) };

		struct HBAOProxySlots
		{
			std::uint32_t GBufferNormal = 0;
			std::uint32_t SSAOFinal = 0;

			[[nodiscard]] std::array<std::uint32_t, kHBAOProxyTargetCount> Targets() const noexcept { return { GBufferNormal, SSAOFinal }; }
		};

		std::array<std::unique_ptr<Texture2D>, kScaledTargetSpan> HBAOTargets{};
		std::array<HBAOSlot, kScaledTargetSpan> HBAOBackedUp{};
		std::array<bool, kScaledTargetSpan> HBAOMapped{};
		std::array<D3D11_TEXTURE2D_DESC, kScaledTargetSpan> HBAOFullDesc{};
		bool HBAOActive = false;
		float HBAOCachedWidthRatio = 0.0f;
		float HBAOCachedHeightRatio = 0.0f;
		bool HBAOCacheValid = false;
		UnscaledPassState HBAOSavedResolution{};
		HBAOProxySlots HBAOBoundSlots{};
		HBAOProxySlots HBAOCachedSlots{};

		std::array<ID3D11SamplerState*, kSamplerCount> biasedSamplerStates{};
		std::array<ID3D11SamplerState*, kSamplerCount> originalSamplerStates{};
		float cachedSamplerBias = 0.0f;
		bool samplerCacheValid = false;

		static constexpr std::uint32_t kProxyTargetCount = 20;
		static constexpr std::uint32_t kProxySRVSlotCount = 16;
		static constexpr std::uint32_t kProxyTargetMetaCount = static_cast<std::uint32_t>(RE::BSGraphics::RenderTargetID::kCount);
		static_assert(kProxyTargetMetaCount == std::tuple_size_v<decltype(RE::BSGraphics::RenderTargetManager::renderTargetDataArray)>);
		static constexpr std::array<std::uint32_t, kProxyTargetCount> kProxyTargets = {
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferNormal),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferEnvironment),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferAmbient),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kAmbientOcclusion),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferEmissive),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kDiffuseLight),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kDiffuseSpecular),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kAmbientOcclusionHalf),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kMainCopy),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kSSRBlurred1),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kDiffuseLightTiled),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kDiffuseSpecularTiled),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kMain),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferMotionVectors),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kRefractionNormals),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferAlbedoSpecular),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kSSRPrepass),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kSSRDepth),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kSSR),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kMenuBackground),
		};
		static constexpr std::array<std::uint32_t, 2> kProxyCompositeCopyOut = {
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kMain),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kMainCopy),
		};
		static constexpr std::array<std::uint32_t, 12> kProxyCompositeCopyIn = {
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferNormal),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kAmbientOcclusion),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferEnvironment),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferAmbient),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferEmissive),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kDiffuseLight),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kDiffuseSpecular),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kMainCopy),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kDiffuseLightTiled),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kDiffuseSpecularTiled),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kAmbientOcclusionHalf),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferAlbedoSpecular),
		};
		static constexpr std::array<std::uint32_t, 3> kProxySSLRCopyIn = {
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferNormal),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kGBufferEnvironment),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kMainCopy),
		};
		static constexpr std::array<std::uint32_t, 2> kProxySSLRCopyOut = {
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kSSR),
			ToRenderTargetIndex(RE::BSGraphics::RenderTargetID::kSSRBlurred1),
		};

		std::array<RE::BSGraphics::RenderTarget, kProxyTargetCount> fullScaledTargets{};
		std::array<RE::BSGraphics::RenderTarget, kProxyTargetCount> scaledProxies{};
		std::array<RE::BSGraphics::RenderTargetProperties, kProxyTargetMetaCount> fullRenderTargetMeta{};
		ID3D11RenderTargetView* savedPassRTVs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
		ID3D11DepthStencilView* savedPassDSV = nullptr;
		bool scaledTargetsOverridden = false;
		bool scaledTargetsValid = false;
		float scaledTargetWidthRatio = 0.0f;
		float scaledTargetHeightRatio = 0.0f;
		std::uint32_t scaledTargetScreenWidth = 0;
		std::uint32_t scaledTargetScreenHeight = 0;
		UnscaledPassState extentSavedResolution{};

		std::unique_ptr<Texture2D> fullExtentDepthTexture;
		ID3D11ComputeShader* fullExtentDepthShader = nullptr;
		ID3D11ShaderResourceView* fullExtentDepthBackup = nullptr;
		ID3D11ComputeShader* linearDepthShader = nullptr;
		ID3D11Buffer* linearDepthCB = nullptr;

		RE::NiPointer<RE::BSTriShape> unitScreenTriangle;
		bool SSLRPassOpen = false;

		RE::BSGraphics::RenderTarget pooledProxySaved{};
		std::unique_ptr<Texture2D> pooledProxyTexture;
		std::uint32_t pooledProxySlot = 0;
		std::uint32_t pooledProxyWidth = 0;
		std::uint32_t pooledProxyHeight = 0;
		DXGI_FORMAT pooledProxyFormat = DXGI_FORMAT_UNKNOWN;
		bool pooledProxyActive = false;

		float jitterX = 0.0f;
		float jitterY = 0.0f;

		float currentScale = 1.0f;

		std::uint32_t fullExtentDepthFrame = 0;

		bool compositePassOpen = false;
		std::unique_ptr<IUpscalingProvider> activeProvider;

	private:
		bool CopyToMainRenderTarget(ID3D11Resource* a_source);
		void RestoreHBAOState();
		void ResolveDepthRefraction(std::uint32_t a_width, std::uint32_t a_height,
			RE::BSGraphics::DepthStencilTarget& a_depthTarget,
			RE::BSGraphics::RenderTarget& a_refractionTarget);
		void WriteAboveWaterStencil(RE::BSGraphics::DepthStencilTarget& a_depthTarget);
		void ResolveMotionAndMasks(std::uint32_t a_width, std::uint32_t a_height,
			RE::BSGraphics::RenderTarget& a_motionTarget,
			RE::BSGraphics::RenderTarget& a_materialTarget,
			std::uint32_t a_VATSSlot);
		void ApplyScaledTargetMetadata(const UnscaledPassState& a_snapshot, bool a_takeSnapshot);
		void ApplyExtentOverride(bool a_takeMetadataSnapshot);
		void SwapBoundPSResources(ID3D11DeviceContext* a_ctx, const std::function<ID3D11ShaderResourceView*(ID3D11ShaderResourceView*)>& a_resolve);
		void ReleaseProxyTargets();
		void ReleasePooledSSLRTexture();
		void RestoreFullRenderTargetMetadata();

		Upscaling() = default;

		std::filesystem::file_time_type settingsIniWriteTime{};
		bool settingsIniHasTime = false;
		bool FXAAStateSaved = false;
		bool FXAAOriginalActive = false;
		bool resourcesCreated = false;
		std::uint32_t cachedWidth = 0;
		std::uint32_t cachedHeight = 0;
		DXGI_FORMAT cachedFormat = DXGI_FORMAT_UNKNOWN;
		std::optional<Method> cachedMethod;

		std::uint32_t startupFrameGuard = 0;
		bool initialized = false;
		float prevScale = 1.0f;
		Method lastWorkingMethod = kSoleBackend != Method::Off ? kSoleBackend : Method::FSR3;
		bool DLSSUnsupportedLogged = false;
	};
}

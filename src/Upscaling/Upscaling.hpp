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
		struct ExtentOverride
		{
			enum class ExtentPhase : std::uint8_t
			{
				SSLR = 0,
				CompositePrimary,
				CompositeSecondary,
				Count
			};

			bool Open(Upscaling& a_owner, ExtentPhase a_pass, std::span<const std::uint32_t> a_copyIn, bool a_clearProxies);
			void Close(Upscaling& a_owner, std::span<const std::uint32_t> a_copyOut);
			void Reassert();
			[[nodiscard]] bool WillDeferredScatterRun() const;
			void Release(Upscaling& a_owner);
			void ReleaseProxyTargets();
			void ApplyScaledTargetMetadata(const UnscaledPassState& a_snapshot, bool a_takeSnapshot);
			void RestoreFullRenderTargetMetadata();
			void SwapBoundPSResources(ID3D11DeviceContext* a_ctx, const std::function<ID3D11ShaderResourceView*(ID3D11ShaderResourceView*)>& a_resolve);
			void ApplyExtentOverride(bool a_takeMetadataSnapshot);
			[[nodiscard]] bool IsOverridden() const { return overridden; }
			[[nodiscard]] float WidthRatio() const { return widthRatio; }
			[[nodiscard]] float HeightRatio() const { return heightRatio; }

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

		private:
			friend class Upscaling;

			std::array<RE::BSGraphics::RenderTarget, kProxyTargetCount> fullTargets{};
			std::array<RE::BSGraphics::RenderTarget, kProxyTargetCount> proxies{};
			std::array<RE::BSGraphics::RenderTargetProperties, kProxyTargetMetaCount> fullMeta{};
			ID3D11RenderTargetView* savedRTVs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
			ID3D11DepthStencilView* savedDSV = nullptr;
			bool overridden = false;
			bool valid = false;
			std::uint32_t swappedMask = 0;
			float widthRatio = 0.0f;
			float heightRatio = 0.0f;
			std::uint32_t screenWidth = 0;
			std::uint32_t screenHeight = 0;
			UnscaledPassState savedResolution{};
		};

		struct DepthStaging
		{
			bool Stage(float a_widthRatio, float a_heightRatio);
			void Unstage();
			void ReleaseShaders();
			void ReleaseTexture();

		private:
			friend class Upscaling;

			std::unique_ptr<Texture2D> texture;
			ID3D11ComputeShader* mirrorShader = nullptr;
			ID3D11ShaderResourceView* backupView = nullptr;
			ID3D11ComputeShader* linearizeShader = nullptr;
			ID3D11Buffer* linearizeCB = nullptr;
			std::uint32_t frameStamp = 0;
		};

		struct VATSLatch
		{
			void Override();
			void Reinstate();
			void Release();

		private:
			friend class Upscaling;

			std::unique_ptr<Texture2D> maskTarget;
			RE::BSGraphics::RenderTarget maskOriginal{};
			bool overridden = false;
			bool written = false;
		};

		struct ChainTriangleHold
		{
			void ReturnChainToFullExtent();
			void ReleaseHeldChainTriangle();
			void PushUnitScreenTriangle();
			void PopUnitScreenTriangle();

		private:
			friend class Upscaling;

			RE::NiPointer<RE::BSTriShape> chainOriginal;
			bool chainAtUnit = false;
			RE::NiPointer<RE::BSTriShape> unitOriginal;
		};

		struct HBAOScope
		{
			bool Enter(Upscaling& a_owner);
			void Exit(Upscaling& a_owner);
			void Refresh(Upscaling& a_owner);
			void Release(Upscaling& a_owner);
			void Restore(Upscaling& a_owner);
			[[nodiscard]] bool IsActive() const { return active; }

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

			static constexpr std::uint32_t kTargetSpan = static_cast<std::uint32_t>(std::tuple_size_v<decltype(RE::BSGraphics::RendererData::renderTargets)>);

		private:
			friend class Upscaling;

			std::array<std::unique_ptr<Texture2D>, kTargetSpan> targets{};
			std::array<HBAOSlot, kTargetSpan> backedUp{};
			std::array<bool, kTargetSpan> mapped{};
			std::array<D3D11_TEXTURE2D_DESC, kTargetSpan> fullDesc{};
			bool active = false;
			float cachedWidthRatio = 0.0f;
			float cachedHeightRatio = 0.0f;
			bool cacheValid = false;
			UnscaledPassState savedResolution{};
			HBAOProxySlots boundSlots{};
			HBAOProxySlots cachedSlots{};
		};

		struct SSLRPool
		{
			void Acquire(Upscaling& a_owner);
			void Release();
			void ReleaseTexture();

		private:
			friend class Upscaling;

			bool passOpen = false;
			RE::BSGraphics::RenderTarget pooledSaved{};
			std::unique_ptr<Texture2D> pooledTexture;
			std::uint32_t pooledSlot = 0;
			std::uint32_t pooledWidth = 0;
			std::uint32_t pooledHeight = 0;
			DXGI_FORMAT pooledFormat = DXGI_FORMAT_UNKNOWN;
			bool pooledActive = false;
		};

		struct ProviderSession
		{
			void Ensure(Upscaling& a_owner);
			void EnsureSharpen(
				Upscaling& a_owner,
				ID3D11Device* a_device,
				std::uint32_t a_width,
				std::uint32_t a_height,
				DXGI_FORMAT a_textureFormat,
				DXGI_FORMAT a_srvFormat);
			void EnsureMotionVectorFix(ID3D11Device* a_device);

		private:
			friend class Upscaling;

			std::unique_ptr<IUpscalingProvider> active;
			bool resourcesCreated = false;
			std::uint32_t cachedWidth = 0;
			std::uint32_t cachedHeight = 0;
			DXGI_FORMAT cachedFormat = DXGI_FORMAT_UNKNOWN;
			std::optional<Method> cachedMethod;
			Method lastWorkingMethod = kSoleBackend != Method::Off ? kSoleBackend : Method::FSR3;
			bool DLSSUnsupportedLogged = false;
			ID3D11ComputeShader* RCASShader = nullptr;
			ID3D11Buffer* RCASCB = nullptr;
			ID3D11ComputeShader* MVFixShader = nullptr;
			std::unique_ptr<Texture2D> sharpenTexture;
		};

		struct FrameScope
		{
			void EnterUi(Upscaling& a_owner);
			void LeaveUi(Upscaling& a_owner);
			void MarkSeamRangeEntered();
			[[nodiscard]] bool IsInImageSpaceScope() const { return inImageSpaceScope; }
			[[nodiscard]] bool RunsUpscaler() const { return runUpscaler; }

		private:
			friend class Upscaling;

			bool inImageSpaceScope = false;
			bool fullEffectsPath = false;
			bool resolveExpected = false;
			bool seamRangeEntered = false;
			bool runUpscaler = false;
		};

		struct WorldFrameLatch
		{
			void LatchCamera(Upscaling& a_owner);
			bool Own(std::uint32_t a_frame);
			void Discard(Upscaling& a_owner);
			[[nodiscard]] bool IsValid() const { return valid; }
			[[nodiscard]] std::uint32_t FrameCount() const { return count; }

		private:
			friend class Upscaling;

			bool valid = false;
			std::uint32_t count = UINT32_MAX;
			std::uint32_t claimed = UINT32_MAX;
			bool previousOriginValid = false;
			std::uint32_t previousOriginFrame = UINT32_MAX;
			std::array<float, 3> previousOrigin{};
			std::uint32_t screenWidth = 0;
			std::uint32_t screenHeight = 0;
			float jitterX = 0.0f;
			float jitterY = 0.0f;
		};

		struct RunOutcome
		{
			void QueueNativeFallback();
			void ReleaseFrameStateToNative(Upscaling& a_owner);
			void ConfigureTemporalState(Upscaling& a_owner);
			void FinishSeamBeforeUI(Upscaling& a_owner);
			[[nodiscard]] bool IsProviderOutputLatched() const { return providerOutputLatched; }
			[[nodiscard]] bool IsNativeFallbackLatched() const { return nativeFallbackLatched; }
			[[nodiscard]] bool IsResetHistoryRequested() const { return resetHistory; }
			void RequestResetHistory() { resetHistory = true; }
			void InvalidateFrameHistory()
			{
				nativeFallbackLatched = false;
				resetHistory = true;
			}

		private:
			friend class Upscaling;

			bool providerOutputLatched = false;
			std::uint32_t spatialRecoveryRun = 0;
			bool nativeFallbackPending = false;
			bool nativeFallbackLatched = false;
			bool resetHistory = false;
		};

		struct SamplerBiasCache
		{
			void Update(bool a_enabled, float a_scale, float a_iniBias);
			void Override(Upscaling& a_owner);
			void Reset(Upscaling& a_owner);
			void Invalidate();
			void Deactivate() { active = false; }
			void InvalidateCache();
			void Release();
			[[nodiscard]] bool IsActive() const { return active; }

		private:
			friend class Upscaling;

			void Refresh(SamplerStates* a_states, float a_bias);
			void Rebuild(float a_bias);

			std::array<ID3D11SamplerState*, kSamplerCount> biased{};
			std::array<ID3D11SamplerState*, kSamplerCount> original{};
			float cachedBias = 0.0f;
			bool cacheValid = false;
			bool active = false;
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

		void UpdateGameSettings();
		void RestoreAASettings();
		void ReturnToVanilla();
		void PollRuntimeSettings();
		void RequestReset();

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
		[[nodiscard]] bool IsStartupGuardPassed() const noexcept;
		[[nodiscard]] bool OwnsFrameState() const noexcept;
		void ReleaseSeamResources();

		void RebuildScaledProxies(float a_widthRatio, float a_heightRatio);
		void CancelExtentPhase();
		void BeginSSLRPass();
		void EndSSLRPass();
		void ReleaseScaledTargets();

		[[nodiscard]] bool IsProxyPassOpen() const;
		[[nodiscard]] bool IsUpscalerEnabled() const { return upsclEnabled; }
		[[nodiscard]] float CurrentScale() const { return currentScale; }
		[[nodiscard]] bool StageDepthForFlare();
		void UnstageDepthForFlare();
		void CancelProxyPasses();
		void ExitHBAOIfActive();
		void ConsumeNativeFallback();
		bool BeginCompositePass(ExtentOverride::ExtentPhase a_phase);
		void HoldCompositePass();
		[[nodiscard]] bool IsCompositePassHeld() const;
		void ReassertCompositeOverride();
		void EndCompositePass();

		Settings settings;

		std::unique_ptr<Texture2D> seamColor;
		std::unique_ptr<Texture2D> seamDepth;
		std::unique_ptr<Texture2D> seamMotion;
		std::unique_ptr<Texture2D> seamTransparency;
		std::unique_ptr<Texture2D> reactiveMaskHint;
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
		VATSLatch VATS;
		ChainTriangleHold triangle;

		FrameScope frame;
		WorldFrameLatch world;
		RunOutcome runOutcome;

		HBAOScope HBAO;

		SamplerBiasCache sampler;

		ExtentOverride extent;

		DepthStaging depthStaging;

		SSLRPool SSLR;

		ProviderSession provider;

	private:
		bool CopyToMainRenderTarget(ID3D11Resource* a_source);
		void ResolveDepthRefraction(std::uint32_t a_width, std::uint32_t a_height,
			RE::BSGraphics::DepthStencilTarget& a_depthTarget,
			RE::BSGraphics::RenderTarget& a_refractionTarget);
		void WriteAboveWaterStencil(RE::BSGraphics::DepthStencilTarget& a_depthTarget);
		void ResolveMotionAndMasks(std::uint32_t a_width, std::uint32_t a_height,
			RE::BSGraphics::RenderTarget& a_motionTarget,
			RE::BSGraphics::RenderTarget& a_materialTarget,
			std::uint32_t a_VATSSlot);

		Upscaling() = default;

		std::filesystem::file_time_type settingsIniWriteTime{};
		bool settingsIniHasTime = false;
		bool FXAAStateSaved = false;
		bool FXAAOriginalActive = false;

		std::uint32_t startupFrameGuard = 0;
		bool initialized = false;
		float prevScale = 1.0f;
		bool upsclEnabled = false;
		bool wasUpsclEnabled = false;
		float currentScale = 1.0f;
		bool compositePassOpen = false;
	};
}

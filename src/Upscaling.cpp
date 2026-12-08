#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"
#include "PCH.hpp"
#if F4R_HAS_STREAMLINE
#include "Streamline.hpp"
#endif
#if F4R_HAS_XESS
#include "XeSS.hpp"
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

	}

	Upscaling& Upscaling::GetSingleton()
	{
		static Upscaling instance;
		return instance;
	}

	Upscaling::~Upscaling()
	{
		for (int i = 0; i < 320; i++) {
			SafeRelease(biasedSamplerStates[i]);
			SafeRelease(originalSamplerStates[i]);
		}
		SafeRelease(hbaoDepthBackedUp);
		SafeRelease(hbaoDepthShader);
		SafeRelease(mvFixShader);
		SafeRelease(mvFixCB);
		SafeRelease(rcasShader);
		SafeRelease(rcasCB);
		SafeRelease(depthCopyShader);
		SafeRelease(depthOverrideShader);
		SafeRelease(linearDepthShader);
		SafeRelease(linearDepthCB);
		SafeRelease(flareDepthShader);
		SafeRelease(flareDepthCB);
		SafeRelease(flareDepthBackup);
		for (std::uint32_t i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
			SafeRelease(savedPassRTVs[i]);
		}
		SafeRelease(savedPassDSV);
		SafeRelease(depthOverrideBackup);
		ReleaseProxyTargets();
		depthOverrideTexture.reset();
	}

	void Upscaling::Init()
	{
		if (initialized) {
			F4R_Upscaling::g_logger->LogWarning("Init called twice: ignoring (hooks already installed)");
			return;
		}
		initialized = true;
		ResetProxyPassProfiles();

		InstallHooks();
		UpdateGameSettings();
	}

	bool IsMenuBlocked()
	{
		auto* ui = RE::UI::GetSingleton();
		if (!ui) {
			return false;
		}
		auto& up = F4R_Upscaling::Upscaling::GetSingleton();
		bool blocked = ui->IsMenuOpen<RE::LockpickingMenu>().value_or(false);
		if (!up.settings.bPipboyMenu)  blocked |= ui->IsMenuOpen<RE::PipboyMenu>().value_or(false);
		if (!up.settings.bExamineMenu) blocked |= ui->IsMenuOpen<RE::ExamineMenu>().value_or(false);
		if (!up.settings.bPauseMenu)   blocked |= ui->IsMenuOpen<RE::PauseMenu>().value_or(false);
		return blocked;
	}

	void Upscaling::Update()
	{
		auto* main = RE::Main::GetSingleton();
		const bool prevEnabled = wasUpsclEnabled;
		const bool shouldBlock = IsMenuBlocked();
		if (main && main->gameActive && !shouldBlock) {
			PollRuntimeSettings();
		}

auto method = settings.method;
		upsclEnabled = false;
		if (method == Method::Off) {
			if (wasUpsclEnabled || fxaaStateSaved || taaFlagSaved || samplerBiasActive) {
				ReturnToVanilla();
			}
			currentScale = 1.0f;
			return;
		}

#if F4R_HAS_DLSS
		if (method == Method::DLSS) {
			auto& streamline = Streamline::GetSingleton();
			if (streamline.initialized && !streamline.featureDLSS) {
				if (!dlssUnsupportedLogged) {
					settings.method = lastWorkingMethod;
					F4R_Upscaling::g_logger->LogInformation("Settings updated: method=Unsupported, falling back to {}", detail::MethodName(lastWorkingMethod));
					dlssUnsupportedLogged = true;
method = settings.method;
					resetHistory = true;
				}
			}
			else {
				dlssUnsupportedLogged = false;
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
			lastWorkingMethod = method;
		}

		if (main && (!main->gameActive || shouldBlock)) {
			upsclEnabled = false;
		}
		if (!prevEnabled && upsclEnabled) {
			resetHistory = true;
		}
		wasUpsclEnabled = upsclEnabled;

#if F4R_HAS_STREAMLINE
		Streamline::GetSingleton().UpdateLatency();
#endif

		if ((method == Method::FSR3 || method == Method::XeSS) && g_enbLoaded && !g_realDevice && !g_enbExtractionFailed) {
			ExtractRealD3D11();
		}

		auto& state = *RE::BSGraphics::State::GetSingleton();
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();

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

		if (currentScale < 0.999f && startupFrameGuard < 5) {
			desiredScale = 1.0f;
			currentScale = 1.0f;
		}

		{
			std::int32_t displayWidth = static_cast<std::int32_t>(state.screenWidth);
			std::int32_t renderWidth = static_cast<std::int32_t>(static_cast<float>(displayWidth) * desiredScale);
			if (renderWidth < 1) {
				renderWidth = 1;
			}
			if (upsclEnabled) {
#if F4R_HAS_FSR3
				if (method == Method::FSR3) {
					std::int32_t phaseCount = ffxFsr3GetJitterPhaseCount(renderWidth, displayWidth);
					ffxFsr3GetJitterOffset(&jitterX, &jitterY, state.frameCount, phaseCount);
				}
				else
#endif
				{
					float basePhaseCount = 8.0f;
					if constexpr (kHasXeSS) {
						if (method == Method::XeSS) {
							basePhaseCount = 16.0f;
						}
					}
					std::int32_t phaseCount = GetJitterPhaseCount(renderWidth, displayWidth, basePhaseCount);
					GetJitterOffset(&jitterX, &jitterY, state.frameCount, phaseCount);
				}

				state.offsetX = (jitterX * -2.0f) / static_cast<float>(state.screenWidth);
				state.offsetY = (jitterY * 2.0f) / static_cast<float>(state.screenHeight);
			}
		}

		{
			const bool wantSamplerBias = upsclEnabled;
			const bool scaled = desiredScale < 0.999f;
			const float scaleCompensation = scaled ? std::log2(desiredScale) : 0.0f;
			const float samplerBias = scaleCompensation + settings.anisotropicMipBias;
			samplerBiasActive = wantSamplerBias && (samplerBias != 0.0f);

			auto* samplerStates = samplerBiasActive ? GetGlobalSamplers() : nullptr;
			if (samplerStates) {
				RefreshSamplerCache(samplerStates, samplerBias);
			}
		}

		if (!upsclEnabled || desiredScale >= 0.999f) {
			SetGlobalDynamicRatio(rtMgr, 1.0f, 1.0f);
		}
		else if (state.screenWidth >= 1 && state.screenHeight >= 1) {
			std::uint32_t snapW = static_cast<std::uint32_t>(static_cast<float>(state.screenWidth) * desiredScale);
			std::uint32_t snapH = static_cast<std::uint32_t>(static_cast<float>(state.screenHeight) * desiredScale);
			if (snapW < 1) {
				snapW = 1;
			}
			if (snapH < 1) {
				snapH = 1;
			}
			SetGlobalDynamicRatio(rtMgr,
				static_cast<float>(snapW) / static_cast<float>(state.screenWidth),
				static_cast<float>(snapH) / static_cast<float>(state.screenHeight));
		}
		else {
			SetGlobalDynamicRatio(rtMgr, desiredScale, desiredScale);
		}

		if (prevScale != desiredScale) {
			resetHistory = true;
			prevScale = desiredScale;
			ResetProxyPassProfiles();
		}

		if (pendingReleaseScaledTargets) {
			ReleaseScaledTargets();
			pendingReleaseScaledTargets = false;
		}

		UpdateScaledTargets(GetDynWidthRatio(rtMgr), GetDynHeightRatio(rtMgr));

		UpdateGameSettings();
		CheckResources();
		RefreshHBAOCache();
	}

	void Upscaling::Apply()
	{
		const auto method = settings.method;
		if (method == Method::Off) {
			return;
		}

		auto* main = RE::Main::GetSingleton();

		if (main && main->gameActive) {
			if (startupFrameGuard < 5) {
				startupFrameGuard++;

				return;
			}
		}

		if (!upsclEnabled) {
			return;
		}

		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (!rendererData) {
			return;
		}

		auto* ctx = GetImmediateContext();
		if (!ctx) {
			return;
		}

		auto& state = *RE::BSGraphics::State::GetSingleton();
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();

		auto* backBufferSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[RenderTarget::kFrameBuffer].srView);
		if (!backBufferSRV) {
			return;
		}

		ID3D11Resource* backBufferResource = nullptr;
		backBufferSRV->GetResource(&backBufferResource);
		if (!backBufferResource) {
			return;
		}

#if F4R_HAS_XESS
		if (method == Method::XeSS) {
			if (!xessColorTexture || !xessColorTexture->resource) {
				backBufferResource->Release();
				return;
			}
			ctx->CopyResource(static_cast<ID3D11Resource*>(xessColorTexture->resource), backBufferResource);
		}
		else
#endif
		{
			if (!workingTexture || !workingTexture->resource) {
				backBufferResource->Release();
				return;
			}
			ctx->CopyResource(static_cast<ID3D11Resource*>(workingTexture->resource), backBufferResource);
		}

		std::uint32_t renderW = static_cast<std::uint32_t>(static_cast<float>(state.screenWidth) * GetDynWidthRatio(rtMgr) + 0.5f);
		std::uint32_t renderH = static_cast<std::uint32_t>(static_cast<float>(state.screenHeight) * GetDynHeightRatio(rtMgr) + 0.5f);
		if (renderW < 1) {
			renderW = 1;
		}
		if (renderH < 1) {
			renderH = 1;
		}

#if F4R_HAS_DLSS
		if (method == Method::DLSS) {
			auto& streamline = Streamline::GetSingleton();

			if (!workingTexture || !workingTexture->resource || !workingTexture->srv || !dlssOutputTexture || !dlssOutputTexture->resource || !dlssOutputTexture->srv) {
				backBufferResource->Release();
				return;
			}

			if (motionVectorTexture && motionVectorTexture->resource && motionVectorTexture->uav && motionVectorTexture->srv && mvFixShader && mvFixCB) {

				float cameraNear = 0.0f;
				float cameraFar = 1.0f;
				GetCameraNearFar(cameraNear, cameraFar);

				detail::MotionVectorConstants constants{};
				constants.screenWidth = state.screenWidth;
				constants.screenHeight = state.screenHeight;
				constants.renderWidth = renderW;
				constants.renderHeight = renderH;
				constants.cameraFar = cameraFar;
				constants.cameraNear = cameraNear;
				constants.cameraFarMinusNear = cameraFar - cameraNear;
				constants.cameraFarTimesNear = cameraFar * cameraNear;
				ctx->UpdateSubresource(mvFixCB, 0, nullptr, &constants, 0, 0);

				ID3D11ShaderResourceView* mvSRV =
					reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[RenderTarget::kMotionVectors].srView);
				ID3D11ShaderResourceView* depthSRV =
					reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->depthStencilTargets[DepthStencil::kMain].srViewDepth);

				if (mvSRV && depthSRV) {
					ID3D11ShaderResourceView* srvs[2] = { mvSRV, depthSRV };
					detail::RunComputePass(ctx, mvFixShader, mvFixCB, srvs, 2, motionVectorTexture->uav,
						(renderW + 7) / 8, (renderH + 7) / 8);
				}
			}

			QualityMode dlssQuality = QualityMode::Native;
			if (currentScale < 0.999f) {
				if (settings.qualityMode != QualityMode::Native) {
					dlssQuality = settings.qualityMode;
				}
			}
			streamline.Evaluate(
				workingTexture->resource,
				workingTexture->srv,
				dlssOutputTexture->resource,
				motionVectorTexture ? motionVectorTexture->resource : nullptr,
				jitterX, jitterY, renderW, renderH, dlssQuality);
			resetHistory = false;

			if (settings.sharpness > 0.0f && tempTexture && tempTexture->resource && tempTexture->uav && rcasShader && rcasCB && dlssOutputTexture->srv) {

				float sharpness = settings.sharpness;
				if (sharpness < 0.0f) {
					sharpness = 0.0f;
				}
				if (sharpness > 1.0f) {
					sharpness = 1.0f;
				}

				detail::RCASConstants constants{};
				constants.sharpness = exp2f(2.0f * sharpness - 2.0f);
				ctx->UpdateSubresource(rcasCB, 0, nullptr, &constants, 0, 0);

				ID3D11ShaderResourceView* srvs[1] = { dlssOutputTexture->srv };
				detail::RunComputePass(ctx, rcasShader, rcasCB, srvs, 1, tempTexture->uav,
					(state.screenWidth + 7) / 8, (state.screenHeight + 7) / 8);

				ctx->CopyResource(backBufferResource, tempTexture->resource);
			}
			else {
				ctx->CopyResource(backBufferResource, dlssOutputTexture->resource);
			}
		}
#endif
#if F4R_HAS_FSR3
		if (method == Method::FSR3) {
			if (fidelityFX) {
				fidelityFX->Apply(workingTexture->resource, jitterX, jitterY, renderW, renderH);
			}

			ctx->CopyResource(backBufferResource, static_cast<ID3D11Resource*>(workingTexture->resource));
		}
#endif
#if F4R_HAS_XESS
		if (method == Method::XeSS) {
			if (xessMotionVectorTexture && xessMotionVectorTexture->resource) {
				ID3D11Resource* rawMV = reinterpret_cast<ID3D11Resource*>(rendererData->renderTargets[RenderTarget::kMotionVectors].texture);
				if (rawMV) {
					ctx->CopyResource(xessMotionVectorTexture->resource, rawMV);
				}
			}

			if (xessDepthTexture && xessDepthTexture->uav && depthCopyShader) {
				ID3D11ShaderResourceView* depthSRV =
					reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->depthStencilTargets[DepthStencil::kMain].srViewDepth);

				if (depthSRV) {
					ID3D11ShaderResourceView* srvs[1] = { depthSRV };
					detail::RunComputePass(ctx, depthCopyShader, nullptr, srvs, 1, xessDepthTexture->uav,
						(renderW + 7) / 8, (renderH + 7) / 8);
				}
			}

			if (xessMotionVectorTexture && xessMotionVectorTexture->resource && xessMotionVectorTexture->uav && mvFixShader && mvFixCB) {

				float cameraNear = 0.0f, cameraFar = 1.0f;
				GetCameraNearFar(cameraNear, cameraFar);

				detail::MotionVectorConstants constants{};
				constants.screenWidth = state.screenWidth;
				constants.screenHeight = state.screenHeight;
				constants.renderWidth = renderW;
				constants.renderHeight = renderH;
				constants.cameraFar = cameraFar;
				constants.cameraNear = cameraNear;
				constants.cameraFarMinusNear = cameraFar - cameraNear;
				constants.cameraFarTimesNear = cameraFar * cameraNear;
				ctx->UpdateSubresource(mvFixCB, 0, nullptr, &constants, 0, 0);

				ID3D11ShaderResourceView* mvSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[RenderTarget::kMotionVectors].srView);
				ID3D11ShaderResourceView* depthSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->depthStencilTargets[DepthStencil::kMain].srViewDepth);

				if (mvSRV && depthSRV) {
					ID3D11ShaderResourceView* srvs[2] = { mvSRV, depthSRV };
					detail::RunComputePass(ctx, mvFixShader, mvFixCB, srvs, 2, xessMotionVectorTexture->uav,
						(renderW + 7) / 8, (renderH + 7) / 8);
				}
			}

			std::uint32_t reset = resetHistory ? 1u : 0u;
			resetHistory = false;

			XeSS::GetSingleton().Execute(
				xessColorTexture.get(),
				xessMotionVectorTexture.get(),
				xessDepthTexture.get(),
				xessOutputTexture.get(),
				jitterX, jitterY, renderW, renderH, reset);

			if (settings.sharpness > 0.0f && tempTexture && tempTexture->uav && xessOutputTexture && xessOutputTexture->srv && rcasShader && rcasCB) {

				float sharpness = settings.sharpness;
				if (sharpness < 0.0f) {
					sharpness = 0.0f;
				}
				if (sharpness > 1.0f) {
					sharpness = 1.0f;
				}

				detail::RCASConstants constants{};
				constants.sharpness = 0.25f + 0.75f * powf(sharpness, 0.2f);
				ctx->UpdateSubresource(rcasCB, 0, nullptr, &constants, 0, 0);

				ID3D11ShaderResourceView* srvs[1] = { xessOutputTexture->srv };
				detail::RunComputePass(ctx, rcasShader, rcasCB, srvs, 1, tempTexture->uav,
					(state.screenWidth + 7) / 8, (state.screenHeight + 7) / 8);

				ctx->CopyResource(backBufferResource, tempTexture->resource);
			}
			else {
				ctx->CopyResource(backBufferResource, xessOutputTexture->resource);
			}
		}
#endif

		backBufferResource->Release();
	}




}

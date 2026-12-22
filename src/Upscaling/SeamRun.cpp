#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/Device.hpp"
#include "Upscaling/SeamState.hpp"
#include "Providers/UpscalingProvider.hpp"

namespace
{
	constexpr std::uint32_t kMaxSpatialRecoveryRun = 30;
}

namespace F4R_Upscaling
{
	bool Upscaling::CopyToMainRenderTarget(ID3D11Resource* a_source)
	{
		if (!a_source) {
			return false;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (!rendererData || !ctx) {
			return false;
		}

		const std::uint32_t mainSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kMain);
		if (mainSlot >= rendererData->renderTargets.size()) {
			return false;
		}

		auto& liveTarget = rendererData->renderTargets[mainSlot];
		if (liveTarget.texture) {
			for (std::uint32_t i = 0; i < kProxyTargetCount; ++i) {
				if (scaledProxies[i].texture == liveTarget.texture && fullScaledTargets[i].texture) {
					liveTarget = fullScaledTargets[i];
					F4R_Upscaling::g_logger->LogInformation("Seam publication: restored scaled proxy slot {} before publish", i);
					break;
				}
			}
		}

		auto* destination = reinterpret_cast<ID3D11Resource*>(rendererData->renderTargets[mainSlot].texture);
		if (!destination) {
			return false;
		}

		D3D11_RESOURCE_DIMENSION destinationDim{};
		destination->GetType(&destinationDim);
		D3D11_RESOURCE_DIMENSION outputDim{};
		a_source->GetType(&outputDim);
		if (destinationDim != D3D11_RESOURCE_DIMENSION_TEXTURE2D || outputDim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
			F4R_Upscaling::g_logger->LogWarning(
				"Seam publication: non-2D resource (destination={}, output={})",
				static_cast<int>(destinationDim), static_cast<int>(outputDim));
			return false;
		}
		D3D11_TEXTURE2D_DESC destinationDesc{};
		static_cast<ID3D11Texture2D*>(destination)->GetDesc(&destinationDesc);
		D3D11_TEXTURE2D_DESC outputDesc{};
		static_cast<ID3D11Texture2D*>(a_source)->GetDesc(&outputDesc);
		if (destinationDesc.Width != outputDesc.Width ||
			destinationDesc.Height != outputDesc.Height ||
			destinationDesc.Format != outputDesc.Format) {
			F4R_Upscaling::g_logger->LogWarning(
				"Seam publication: descriptor mismatch, skipping copy - kMain {}x{} fmt={} vs provider output {}x{} fmt={}",
				destinationDesc.Width, destinationDesc.Height, static_cast<std::uint32_t>(destinationDesc.Format),
				outputDesc.Width, outputDesc.Height, static_cast<std::uint32_t>(outputDesc.Format));
			return false;
		}

		{
			OutputMergerScope outputMerger(ctx);
			ctx->CopyResource(destination, a_source);
		}

		return true;
	}

	bool Upscaling::RunSpatialRecovery(std::uint32_t a_renderWidth, std::uint32_t a_renderHeight)
	{
		auto* ctx = GetImmediateContext();
		if (!ctx || a_renderWidth < 1 || a_renderHeight < 1) {
			return false;
		}
		const bool pipelineReady =
			seamColor && seamColor->resource && seamColor->srv && edgeClampTexture && edgeClampTexture->resource && edgeClampTexture->rtv && fullscreenTriangleVS && edgeClampShader && edgeClampCB && seamLinearClamp && seamRasterizer && seamBlend && seamDepthWriteState;
		if (!pipelineReady) {
			return false;
		}

		D3D11_TEXTURE2D_DESC targetDesc{};
		edgeClampTexture->resource->GetDesc(&targetDesc);
		if (a_renderWidth > targetDesc.Width || a_renderHeight > targetDesc.Height) {
			return false;
		}

		detail::EdgeClampConstants constants{};
		constants.activeExtentX = static_cast<float>(a_renderWidth);
		constants.activeExtentY = static_cast<float>(a_renderHeight);
		constants.paddingX = 0.0f;
		constants.paddingY = 0.0f;
		ctx->UpdateSubresource(edgeClampCB, 0, nullptr, &constants, 0, 0);

		{
			SavedPipelineState savedState(ctx);
			ctx->IASetInputLayout(nullptr);
			ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			ctx->VSSetShader(fullscreenTriangleVS, nullptr, 0);
			const D3D11_VIEWPORT viewport{
				0.0f, 0.0f,
				static_cast<float>(targetDesc.Width), static_cast<float>(targetDesc.Height),
				0.0f, 1.0f
			};
			ctx->RSSetViewports(1, &viewport);
			ctx->RSSetState(seamRasterizer);
			ctx->OMSetBlendState(seamBlend, nullptr, 0xFFFFFFFF);
			ctx->OMSetDepthStencilState(seamDepthWriteState, 0);
			ID3D11RenderTargetView* targetView = edgeClampTexture->rtv;
			ctx->OMSetRenderTargets(1, &targetView, nullptr);
			ctx->PSSetConstantBuffers(0, 1, &edgeClampCB);
			ID3D11ShaderResourceView* source = seamColor->srv;
			ctx->PSSetShaderResources(0, 1, &source);
			ctx->PSSetSamplers(0, 1, &seamLinearClamp);
			ctx->PSSetShader(edgeClampShader, nullptr, 0);
			ctx->Draw(3, 0);
		}

		return CopyToMainRenderTarget(edgeClampTexture->resource);
	}

	bool Upscaling::RunSeamForRange()
	{
		auto* state = RE::BSGraphics::State::GetSingleton();
		auto* rtMgr = RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (!state || !rtMgr || !rendererData || !ctx) {
			return false;
		}

		if (!inImageSpaceScope) {
			return false;
		}
		runUpscalerThisFrame = uiFullEffectsPath && OwnsFrameState();
		if (!runUpscalerThisFrame) {
			return false;
		}
		providerOutputLatched = false;

		std::uint32_t renderW = ScaledExtent(state->screenWidth, currentScale);
		std::uint32_t renderH = ScaledExtent(state->screenHeight, currentScale);
		if (renderW < 1) {
			renderW = 1;
		}
		if (renderH < 1) {
			renderH = 1;
		}

		const auto finishSpatialRecovery = [&]() {
			if (!RunSpatialRecovery(renderW, renderH)) {
				return false;
			}
			RestoreChainBuffers(renderW, renderH);
			ReturnChainToFullExtent();
			providerOutputLatched = false;
			OverrideVATSMask();
			return true;
		};
		const auto noteSpatialRecovery = [&]() {
			if (++spatialRecoveryRun >= kMaxSpatialRecoveryRun) {
				QueueNativeFallback();
				spatialRecoveryRun = 0;
			}
		};
		const auto recoverSpatialOrFail = [&]() {
			if (!finishSpatialRecovery()) {
				ReturnChainToFullExtent();
				QueueNativeFallback();
				providerOutputLatched = false;
				return false;
			}
			noteSpatialRecovery();
			return true;
		};

		QualityMode providerQuality = QualityMode::Native;
		if (IsScaledScale(currentScale) && settings.qualityMode != QualityMode::Native) {
			providerQuality = settings.qualityMode;
		}

		if (!PrepareProviderInputs(renderW, renderH, settings.method)) {
			ReturnChainToFullExtent();
			QueueNativeFallback();
			return false;
		}

		const bool captured = worldFrameValid && worldFrameCount == state->frameCount;
		if (!captured) {
			DiscardWorldFrame();
		}
		const bool worldFrame = captured && OwnWorldFrame(state->frameCount);
		if (!worldFrame) {
			if (!finishSpatialRecovery()) {
				QueueNativeFallback();
				ReturnChainToFullExtent();
				return false;
			}
			return true;
		}

		ID3D11Resource* providerOutput = nullptr;
		ID3D11ShaderResourceView* providerOutputView = nullptr;
		if (!activeProvider || !seamColor || !seamColor->resource || !seamMotion || !seamMotion->resource ||
			!seamDepth || !seamDepth->resource ||
			(settings.method == Method::DLSS && !seamColor->srv)) {
			return recoverSpatialOrFail();
		}
		ProviderInputs inputs{};
		inputs.color = seamColor->resource;
		inputs.motion = seamMotion->resource;
		inputs.depth = seamDepth->resource;
		inputs.transparency = seamTransparency ? seamTransparency->resource : nullptr;
		inputs.reactiveHint = reactiveMaskHint ? reactiveMaskHint->resource : nullptr;
		inputs.jitterX = jitterX;
		inputs.jitterY = jitterY;
		inputs.renderWidth = renderW;
		inputs.renderHeight = renderH;
		inputs.qualityMode = providerQuality;
		inputs.resetHistory = resetHistory;
		inputs.sharpness = settings.sharpness;
		ProviderOutput output{};
		if (!activeProvider->Evaluate(inputs, output)) {
			return recoverSpatialOrFail();
		}
		providerOutput = output.resource;
		providerOutputView = output.view;

		if (!providerOutputView) {
			return recoverSpatialOrFail();
		}

		ID3D11Resource* publicationOutput = providerOutput;
		if (settings.method != Method::FSR3 &&
			settings.sharpness > 0.0f &&
			seamSharpenTexture &&
			seamSharpenTexture->uav &&
			RCASShader &&
			RCASCB) {
			const float sharpness = std::clamp(settings.sharpness, 0.0f, 1.0f);
			detail::RCASConstants constants{};
			constants.sharpness = std::exp2(2.0f * sharpness - 2.0f);
			ctx->UpdateSubresource(RCASCB, 0, nullptr, &constants, 0, 0);

			D3D11_TEXTURE2D_DESC sharpenDesc{};
			seamSharpenTexture->resource->GetDesc(&sharpenDesc);
			detail::RunComputePass(ctx, RCASShader, RCASCB, &providerOutputView, 1, seamSharpenTexture->uav,
				(sharpenDesc.Width + kDispatchGroupSize - 1) / kDispatchGroupSize, (sharpenDesc.Height + kDispatchGroupSize - 1) / kDispatchGroupSize);
			publicationOutput = seamSharpenTexture->resource;
		}

		RestoreChainBuffers(renderW, renderH);
		if (!CopyToMainRenderTarget(publicationOutput)) {
			if (!RunSpatialRecovery(renderW, renderH)) {
				ReturnChainToFullExtent();
				QueueNativeFallback();
				providerOutputLatched = false;
				return false;
			}
			ReturnChainToFullExtent();
			providerOutputLatched = false;
			OverrideVATSMask();
			noteSpatialRecovery();
			return true;
		}

		resetHistory = false;
		providerOutputLatched = true;
		spatialRecoveryRun = 0;
		ReturnChainToFullExtent();
		OverrideVATSMask();
		return true;
	}
}

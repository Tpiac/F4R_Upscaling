#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/D3DResources.hpp"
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
			for (std::uint32_t i = 0; i < ExtentOverride::kProxyTargetCount; ++i) {
				if (extent.proxies[i].texture == liveTarget.texture && extent.fullTargets[i].texture) {
					liveTarget = extent.fullTargets[i];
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

		if (!frame.inImageSpaceScope) {
			return false;
		}
		frame.runUpscaler = frame.fullEffectsPath && OwnsFrameState();
		if (!frame.runUpscaler) {
			return false;
		}
		runOutcome.providerOutputLatched = false;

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
			triangle.ReturnChainToFullExtent();
			runOutcome.providerOutputLatched = false;
			VATS.Override();
			return true;
		};
		const auto noteSpatialRecovery = [&]() {
			if (++runOutcome.spatialRecoveryRun >= kMaxSpatialRecoveryRun) {
				runOutcome.QueueNativeFallback();
				runOutcome.spatialRecoveryRun = 0;
			}
		};
		const auto recoverSpatialOrFail = [&]() {
			if (!finishSpatialRecovery()) {
				triangle.ReturnChainToFullExtent();
				runOutcome.QueueNativeFallback();
				runOutcome.providerOutputLatched = false;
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
			triangle.ReturnChainToFullExtent();
			runOutcome.QueueNativeFallback();
			return false;
		}

		const bool captured = world.valid && world.count == state->frameCount;
		if (!captured) {
			world.Discard(*this);
		}
		const bool worldFrame = captured && world.Own(state->frameCount);
		if (!worldFrame) {
			if (!finishSpatialRecovery()) {
				runOutcome.QueueNativeFallback();
				triangle.ReturnChainToFullExtent();
				return false;
			}
			return true;
		}

		ID3D11Resource* providerOutput = nullptr;
		ID3D11ShaderResourceView* providerOutputView = nullptr;
		if (!provider.active || !seamColor || !seamColor->resource || !seamMotion || !seamMotion->resource ||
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
		inputs.jitterX = world.jitterX;
		inputs.jitterY = world.jitterY;
		inputs.renderWidth = renderW;
		inputs.renderHeight = renderH;
		inputs.qualityMode = providerQuality;
		inputs.resetHistory = runOutcome.resetHistory;
		inputs.sharpness = settings.sharpness;
		ProviderOutput output{};
		if (!provider.active->Evaluate(inputs, output)) {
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
			provider.sharpenTexture &&
			provider.sharpenTexture->uav &&
			provider.RCASShader &&
			provider.RCASCB) {
			const float sharpness = std::clamp(settings.sharpness, 0.0f, 1.0f);
			detail::RCASConstants constants{};
			constants.sharpness = std::exp2(2.0f * sharpness - 2.0f);
			ctx->UpdateSubresource(provider.RCASCB, 0, nullptr, &constants, 0, 0);

			D3D11_TEXTURE2D_DESC sharpenDesc{};
			provider.sharpenTexture->resource->GetDesc(&sharpenDesc);
			detail::RunComputePass(ctx, provider.RCASShader, provider.RCASCB, &providerOutputView, 1, provider.sharpenTexture->uav,
				(sharpenDesc.Width + kDispatchGroupSize - 1) / kDispatchGroupSize, (sharpenDesc.Height + kDispatchGroupSize - 1) / kDispatchGroupSize);
			publicationOutput = provider.sharpenTexture->resource;
		}

		RestoreChainBuffers(renderW, renderH);
		if (!CopyToMainRenderTarget(publicationOutput)) {
			if (!RunSpatialRecovery(renderW, renderH)) {
				triangle.ReturnChainToFullExtent();
				runOutcome.QueueNativeFallback();
				runOutcome.providerOutputLatched = false;
				return false;
			}
			triangle.ReturnChainToFullExtent();
			runOutcome.providerOutputLatched = false;
			VATS.Override();
			noteSpatialRecovery();
			return true;
		}

		runOutcome.resetHistory = false;
		runOutcome.providerOutputLatched = true;
		runOutcome.spatialRecoveryRun = 0;
		triangle.ReturnChainToFullExtent();
		VATS.Override();
		return true;
	}
}

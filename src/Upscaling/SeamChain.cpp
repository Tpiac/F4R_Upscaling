#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/D3DResources.hpp"
#include "Upscaling/SeamState.hpp"

namespace
{
	constexpr std::uint32_t kEdgeTapMargin = 1;
}

namespace F4R_Upscaling
{
	void Upscaling::RestoreChainBuffers(std::uint32_t a_width, std::uint32_t a_height)
	{
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		auto* state = RE::BSGraphics::State::GetSingleton();
		if (!rendererData || !ctx || !state || a_width < 1 || a_height < 1) {
			return;
		}

		VATS.written = false;

		ChainTargetSlots slots{};
		if (!ResolveChainTargetSlots(*rendererData, slots)) {
			return;
		}

		auto& depthTarget = rendererData->depthStencilTargets[slots.depth];
		auto& refractionTarget = rendererData->renderTargets[slots.refraction];
		auto& motionTarget = rendererData->renderTargets[slots.motion];
		auto& materialTarget = rendererData->renderTargets[slots.material];

		if (!fullscreenTriangleVS || !depthRefractionShader || !chainTargetsShader || !seamResolveCB || !seamLinearClamp || !seamRasterizer || !seamBlend || !seamDepthWriteState) {
			return;
		}

		SavedPipelineState savedState(ctx);

		ctx->IASetInputLayout(nullptr);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetShader(fullscreenTriangleVS, nullptr, 0);
		const D3D11_VIEWPORT viewport{
			0.0f, 0.0f,
			static_cast<float>(state->screenWidth), static_cast<float>(state->screenHeight),
			0.0f, 1.0f
		};
		ctx->RSSetViewports(1, &viewport);
		ctx->RSSetState(seamRasterizer);
		ctx->OMSetBlendState(seamBlend, nullptr, 0xFFFFFFFF);

		detail::DepthResolveConstants resolveConstants{};
		resolveConstants.samplingExtentX = static_cast<float>(a_width);
		resolveConstants.samplingExtentY = static_cast<float>(a_height);
		resolveConstants.jitterUvX = state->screenWidth > 0 ? world.jitterX / static_cast<float>(state->screenWidth) : 0.0f;
		resolveConstants.jitterUvY = state->screenHeight > 0 ? world.jitterY / static_cast<float>(state->screenHeight) : 0.0f;
		ctx->UpdateSubresource(seamResolveCB, 0, nullptr, &resolveConstants, 0, 0);
		ctx->PSSetConstantBuffers(0, 1, &seamResolveCB);

		detail::NearestExtentConstants nearestConstants{};
		nearestConstants.samplingExtentX = static_cast<float>(a_width);
		nearestConstants.samplingExtentY = static_cast<float>(a_height);
		nearestConstants.paddingX = 0.0f;
		nearestConstants.paddingY = 0.0f;
		ctx->UpdateSubresource(seamNearestCB, 0, nullptr, &nearestConstants, 0, 0);

		ResolveDepthRefraction(a_width, a_height, depthTarget, refractionTarget);

		WriteAboveWaterStencil(depthTarget);

		ResolveMotionAndMasks(a_width, a_height, motionTarget, materialTarget, slots.VATS);

		ID3D11ShaderResourceView* nullSRVs[3] = {};
		ctx->PSSetShaderResources(0, 3, nullSRVs);
		ctx->OMSetRenderTargets(0, nullptr, nullptr);
	}

	void Upscaling::ResolveDepthRefraction(std::uint32_t a_width, std::uint32_t a_height,
		RE::BSGraphics::DepthStencilTarget& a_depthTarget,
		RE::BSGraphics::RenderTarget& a_refractionTarget)
	{
		auto* ctx = GetImmediateContext();

		const bool copiesAvailable = chainDepthCopy && chainDepthCopy->srv && chainRefractionCopy && chainRefractionCopy->srv;
		const bool targetsAvailable = a_depthTarget.texture && a_depthTarget.dsView[0] && a_refractionTarget.texture && a_refractionTarget.rtView;
		if (copiesAvailable && targetsAvailable) {
			ctx->CopyResource(chainDepthCopy->resource, reinterpret_cast<ID3D11Resource*>(a_depthTarget.texture));

			detail::CopyExtentRegion(ctx, chainRefractionCopy->resource,
				reinterpret_cast<ID3D11Resource*>(a_refractionTarget.texture), a_width + kEdgeTapMargin, a_height + kEdgeTapMargin);

			ID3D11RenderTargetView* rtvs[1] = { reinterpret_cast<ID3D11RenderTargetView*>(a_refractionTarget.rtView) };
			ctx->OMSetRenderTargets(1, rtvs, reinterpret_cast<ID3D11DepthStencilView*>(a_depthTarget.dsView[0]));
			ctx->OMSetDepthStencilState(seamDepthWriteState, 0);

			ID3D11ShaderResourceView* srvs[2] = { chainRefractionCopy->srv, chainDepthCopy->srv };
			ctx->PSSetShaderResources(0, 2, srvs);
			ctx->PSSetSamplers(0, 1, &seamLinearClamp);
			ctx->PSSetShader(depthRefractionShader, nullptr, 0);
			ctx->Draw(3, 0);
		}
		else {
			if (ShouldLogOnce("seam-depth-pass-skipped")) {
				F4R_Upscaling::g_logger->LogWarning("Depth resolve pass skipped: copies={}, targets={}",
					copiesAvailable ? "ready" : "missing", targetsAvailable ? "ready" : "missing");
			}
		}
	}

	void Upscaling::WriteAboveWaterStencil(RE::BSGraphics::DepthStencilTarget& a_depthTarget)
	{
		auto* ctx = GetImmediateContext();

		const auto splitScreenIndex = static_cast<std::size_t>(RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_DEPTH_OF_FIELD_SPLIT_SCREEN);
		auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
		auto* splitScreenEffect = imageSpaceManager && imageSpaceManager->effectList.size() > splitScreenIndex ? imageSpaceManager->effectList[splitScreenIndex] : nullptr;
		if (splitScreenEffect && splitScreenEffect->IsActive()) {
			if (aboveWaterStencilShader && seamStencilWriteState && chainStencilSRV && a_depthTarget.dsView[0]) {
				auto* dsv = reinterpret_cast<ID3D11DepthStencilView*>(a_depthTarget.dsView[0]);
				ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_STENCIL, 0.0f, 0);
				ctx->OMSetRenderTargets(0, nullptr, dsv);
				ctx->OMSetDepthStencilState(seamStencilWriteState, 0xFF);
				ctx->PSSetConstantBuffers(0, 1, &seamNearestCB);
				ctx->PSSetShaderResources(0, 1, &chainStencilSRV);
				ctx->PSSetShader(aboveWaterStencilShader, nullptr, 0);
				ctx->Draw(3, 0);
			}
		}
	}

	void Upscaling::ResolveMotionAndMasks(std::uint32_t a_width, std::uint32_t a_height,
		RE::BSGraphics::RenderTarget& a_motionTarget,
		RE::BSGraphics::RenderTarget& a_materialTarget,
		std::uint32_t a_VATSSlot)
	{
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();

		const auto VATSIndex = static_cast<std::size_t>(RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_VATS_TARGET);
		auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
		auto* VATSEffect = imageSpaceManager && imageSpaceManager->effectList.size() > VATSIndex ? imageSpaceManager->effectList[VATSIndex] : nullptr;
		auto* VATSSourceSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[a_VATSSlot].srView);
		const bool writeVATSMask = VATSEffect && VATSEffect->IsActive() && VATSSourceSRV && VATS.maskTarget && VATS.maskTarget->rtv;

		const bool copiesAvailable = chainMotionCopy && chainMotionCopy->srv && chainMaterialCopy && chainMaterialCopy->srv;
		const bool targetsAvailable = a_motionTarget.texture && a_motionTarget.rtView && a_materialTarget.texture && a_materialTarget.rtView;
		if (copiesAvailable && targetsAvailable) {
			detail::CopyExtentRegion(ctx, chainMotionCopy->resource,
				reinterpret_cast<ID3D11Resource*>(a_motionTarget.texture), a_width + kEdgeTapMargin, a_height + kEdgeTapMargin);
			detail::CopyExtentRegion(ctx, chainMaterialCopy->resource,
				reinterpret_cast<ID3D11Resource*>(a_materialTarget.texture), a_width + kEdgeTapMargin, a_height + kEdgeTapMargin);

			ID3D11RenderTargetView* rtvs[3] = {
				reinterpret_cast<ID3D11RenderTargetView*>(a_motionTarget.rtView),
				reinterpret_cast<ID3D11RenderTargetView*>(a_materialTarget.rtView),
				writeVATSMask ? VATS.maskTarget->rtv : nullptr
			};
			ctx->OMSetRenderTargets(3, rtvs, nullptr);
			ctx->OMSetDepthStencilState(nullptr, 0);

			ID3D11ShaderResourceView* srvs[3] = {
				chainMotionCopy->srv,
				chainMaterialCopy->srv,
				writeVATSMask ? VATSSourceSRV : chainMaterialCopy->srv
			};
			ctx->PSSetConstantBuffers(0, 1, &seamNearestCB);
			ctx->PSSetShaderResources(0, 3, srvs);
			ctx->PSSetShader(chainTargetsShader, nullptr, 0);
			ctx->Draw(3, 0);

			VATS.written = writeVATSMask;
		}
		else {
			if (ShouldLogOnce("seam-mask-pass-skipped")) {
				F4R_Upscaling::g_logger->LogWarning("Chain targets pass skipped: copies={}, targets={}",
					copiesAvailable ? "ready" : "missing", targetsAvailable ? "ready" : "missing");
			}
		}
	}
}

#include "PCH.hpp"
#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"
#include "SeamState.hpp"

#if F4R_HAS_STREAMLINE
#include "Streamline.hpp"
#endif
#if F4R_HAS_XESS
#include "XeSS.hpp"
#endif

#include "Shaders/WaterStencilNearestPS.hpp"
#include "Shaders/ChainTargetsNearestPS.hpp"
#include "Shaders/DepthRefractionResolvePS.hpp"
#include "Shaders/SeamInputPackCS.hpp"
#include "Shaders/FullscreenTriangleVS.hpp"
#include "Shaders/EdgeClampUpscalePS.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
	void CopyExtentRegion(
		ID3D11DeviceContext* a_context,
		ID3D11Resource* a_destination,
		ID3D11Resource* a_source,
		std::uint32_t a_width,
		std::uint32_t a_height)
	{
		constexpr std::uint32_t kEdgeTapMargin = 1;
		D3D11_TEXTURE2D_DESC sourceDesc{};
		static_cast<ID3D11Texture2D*>(a_source)->GetDesc(&sourceDesc);
		D3D11_BOX box{};
		box.right = std::min(a_width + kEdgeTapMargin, sourceDesc.Width);
		box.bottom = std::min(a_height + kEdgeTapMargin, sourceDesc.Height);
		box.back = 1;
		a_context->CopySubresourceRegion(a_destination, 0, 0, 0, 0, a_source, 0, &box);
	}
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

		vatsMaskWritten = false;

		const std::uint32_t depthSlot = ResolveDepthStencilID(RE::BSGraphics::DepthStencilTargetID::kMain);
		const std::uint32_t refractionSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kRefractionNormals);
		const std::uint32_t motionSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kGBufferMotionVectors);
		const std::uint32_t materialSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kGBufferAmbient);
		const std::uint32_t vatsSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kMenuBackground);
		if (depthSlot >= rendererData->depthStencilTargets.size() ||
			refractionSlot >= rendererData->renderTargets.size() ||
			motionSlot >= rendererData->renderTargets.size() ||
			materialSlot >= rendererData->renderTargets.size() ||
			vatsSlot >= rendererData->renderTargets.size()) {
			return;
		}

		auto& depthTarget = rendererData->depthStencilTargets[depthSlot];
		auto& refractionTarget = rendererData->renderTargets[refractionSlot];
		auto& motionTarget = rendererData->renderTargets[motionSlot];
		auto& materialTarget = rendererData->renderTargets[materialSlot];

		if (!fullscreenTriangleVS || !depthRefractionShader || !chainTargetsShader || !seamResolveCB ||
			!seamLinearClamp || !seamRasterizer || !seamBlend || !seamDepthWriteState) {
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
		resolveConstants.jitterUvX = state->screenWidth > 0 ? jitterX / static_cast<float>(state->screenWidth) : 0.0f;
		resolveConstants.jitterUvY = state->screenHeight > 0 ? jitterY / static_cast<float>(state->screenHeight) : 0.0f;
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

		ResolveMotionAndMasks(a_width, a_height, motionTarget, materialTarget, vatsSlot);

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

			CopyExtentRegion(ctx, chainRefractionCopy->resource,
				reinterpret_cast<ID3D11Resource*>(a_refractionTarget.texture), a_width, a_height);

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
			static bool depthPassLogged = false;
			if (!depthPassLogged) {
				depthPassLogged = true;
				F4R_Upscaling::g_logger->LogWarning("Depth resolve pass skipped: copies={} targets={}",
					copiesAvailable ? "ready" : "missing", targetsAvailable ? "ready" : "missing");
			}
		}
	}

	void Upscaling::WriteAboveWaterStencil(RE::BSGraphics::DepthStencilTarget& a_depthTarget)
	{
		auto* ctx = GetImmediateContext();

		const auto splitScreenIndex = static_cast<std::size_t>(RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_DEPTH_OF_FIELD_SPLIT_SCREEN);
		auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
		auto* splitScreenEffect = imageSpaceManager && imageSpaceManager->effectList.size() > splitScreenIndex
			? imageSpaceManager->effectList[splitScreenIndex]
			: nullptr;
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
		std::uint32_t a_vatsSlot)
	{
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();

		const auto vatsIndex = static_cast<std::size_t>(RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_VATS_TARGET);
		auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
		auto* vatsEffect = imageSpaceManager && imageSpaceManager->effectList.size() > vatsIndex
			? imageSpaceManager->effectList[vatsIndex]
			: nullptr;
		auto* vatsSourceSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[a_vatsSlot].srView);
		const bool vats = vatsEffect && vatsEffect->IsActive() && vatsSourceSRV && vatsMaskTarget && vatsMaskTarget->rtv;

		const bool copiesAvailable = chainMotionCopy && chainMotionCopy->srv && chainMaterialCopy && chainMaterialCopy->srv;
		const bool targetsAvailable = a_motionTarget.texture && a_motionTarget.rtView && a_materialTarget.texture && a_materialTarget.rtView;
		if (copiesAvailable && targetsAvailable) {
			CopyExtentRegion(ctx, chainMotionCopy->resource,
				reinterpret_cast<ID3D11Resource*>(a_motionTarget.texture), a_width, a_height);
			CopyExtentRegion(ctx, chainMaterialCopy->resource,
				reinterpret_cast<ID3D11Resource*>(a_materialTarget.texture), a_width, a_height);

			ID3D11RenderTargetView* rtvs[3] = {
				reinterpret_cast<ID3D11RenderTargetView*>(a_motionTarget.rtView),
				reinterpret_cast<ID3D11RenderTargetView*>(a_materialTarget.rtView),
				vats ? vatsMaskTarget->rtv : nullptr
			};
			ctx->OMSetRenderTargets(3, rtvs, nullptr);
			ctx->OMSetDepthStencilState(nullptr, 0);

			ID3D11ShaderResourceView* srvs[3] = {
				chainMotionCopy->srv,
				chainMaterialCopy->srv,
				vats ? vatsSourceSRV : chainMaterialCopy->srv
			};
			ctx->PSSetConstantBuffers(0, 1, &seamNearestCB);
			ctx->PSSetShaderResources(0, 3, srvs);
			ctx->PSSetShader(chainTargetsShader, nullptr, 0);
			ctx->Draw(3, 0);

			vatsMaskWritten = vats;
		}
		else {
			static bool maskPassLogged = false;
			if (!maskPassLogged) {
				maskPassLogged = true;
				F4R_Upscaling::g_logger->LogWarning("Chain targets pass skipped: copies={} targets={}",
					copiesAvailable ? "ready" : "missing", targetsAvailable ? "ready" : "missing");
			}
		}
	}
}

#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/Device.hpp"

namespace F4R_Upscaling
{
	void Upscaling::ReturnChainToFullExtent()
	{
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto& state = *RE::BSGraphics::State::GetSingleton();

		ResetJitterOffsets(state);
		DropDynamicResolutionToFullExtent(rtMgr);

		if (!chainTriangleAtUnit) {
			auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
			if (imageSpaceManager && imageSpaceManager->dynamicScreenTriShape && imageSpaceManager->screenTriShape) {
				chainTriangleOriginal = imageSpaceManager->dynamicScreenTriShape;
				imageSpaceManager->dynamicScreenTriShape = imageSpaceManager->screenTriShape;
				chainTriangleAtUnit = true;
			}
		}
	}

	void Upscaling::ReleaseHeldChainTriangle()
	{
		if (!chainTriangleAtUnit) {
			return;
		}
		if (auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton()) {
			if (chainTriangleOriginal) {
				imageSpaceManager->dynamicScreenTriShape = chainTriangleOriginal;
			}
		}
		chainTriangleOriginal.reset();
		chainTriangleAtUnit = false;
	}

	void Upscaling::OverrideVATSMask()
	{
		if (!VATSMaskWritten || VATSMaskOverridden || !VATSMaskTarget || !VATSMaskTarget->resource || !VATSMaskTarget->srv || !VATSMaskTarget->rtv) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (!rendererData) {
			return;
		}
		const std::uint32_t VATSSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kMenuBackground);
		if (VATSSlot >= rendererData->renderTargets.size()) {
			return;
		}
		VATSMaskOriginal = rendererData->renderTargets[VATSSlot];
		auto& live = rendererData->renderTargets[VATSSlot];
		live.texture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(VATSMaskTarget->resource);
		live.srView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(VATSMaskTarget->srv);
		live.rtView = reinterpret_cast<REX::W32::ID3D11RenderTargetView*>(VATSMaskTarget->rtv);
		VATSMaskOverridden = true;
	}

	void Upscaling::ReinstateVATSMask()
	{
		if (!VATSMaskOverridden) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (rendererData) {
			const std::uint32_t VATSSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kMenuBackground);
			if (VATSSlot < rendererData->renderTargets.size()) {
				rendererData->renderTargets[VATSSlot] = VATSMaskOriginal;
			}
		}
		VATSMaskOriginal = {};
		VATSMaskOverridden = false;
	}

	void Upscaling::FinishSeamBeforeUI()
	{
		auto* state = RE::BSGraphics::State::GetSingleton();
		if (!state) {
			return;
		}
		if (!inImageSpaceScope) {
			return;
		}
		if (!runUpscalerThisFrame) {
			return;
		}
		ResetJitterOffsets(*state);
		state->SetTAAState(!providerOutputLatched ?
							   RE::BSGraphics::TAA_STATE::Enabled :
							   RE::BSGraphics::TAA_STATE::Disabled);
	}

	void Upscaling::ReleaseSeamResources()
	{
		seamColor.reset();
		seamDepth.reset();
		seamMotion.reset();
		seamTransparency.reset();
		reactiveMaskHint.reset();
		seamSharpenTexture.reset();
		edgeClampTexture.reset();
		chainDepthCopy.reset();
		chainRefractionCopy.reset();
		chainMotionCopy.reset();
		chainMaterialCopy.reset();
		VATSMaskTarget.reset();
		SafeRelease(chainStencilSRV);
		SafeRelease(seamPrepareShader);
		SafeRelease(seamPrepareCB);
		SafeRelease(seamMVFixCB);
		SafeRelease(seamViewDepthCB);
		SafeRelease(fullscreenTriangleVS);
		SafeRelease(depthRefractionShader);
		SafeRelease(aboveWaterStencilShader);
		SafeRelease(chainTargetsShader);
		SafeRelease(edgeClampShader);
		SafeRelease(seamResolveCB);
		SafeRelease(seamNearestCB);
		SafeRelease(edgeClampCB);
		SafeRelease(seamLinearClamp);
		SafeRelease(seamRasterizer);
		SafeRelease(seamBlend);
		SafeRelease(seamDepthWriteState);
		SafeRelease(seamStencilWriteState);
		VATSMaskOriginal = {};
		VATSMaskOverridden = false;
		VATSMaskWritten = false;
		providerOutputLatched = false;
	}
}

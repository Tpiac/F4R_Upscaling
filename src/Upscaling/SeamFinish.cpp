#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/D3DResources.hpp"

namespace F4R_Upscaling
{
	void Upscaling::ChainTriangleHold::ReturnChainToFullExtent()
	{
		auto& rtMgr = *RE::BSGraphics::RenderTargetManager::GetSingleton();
		auto& state = *RE::BSGraphics::State::GetSingleton();

		ResetJitterOffsets(state);
		DropDynamicResolutionToFullExtent(rtMgr);

		if (!chainAtUnit) {
			auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
			if (imageSpaceManager && imageSpaceManager->dynamicScreenTriShape && imageSpaceManager->screenTriShape) {
				chainOriginal = imageSpaceManager->dynamicScreenTriShape;
				imageSpaceManager->dynamicScreenTriShape = imageSpaceManager->screenTriShape;
				chainAtUnit = true;
			}
		}
	}

	void Upscaling::ChainTriangleHold::ReleaseHeldChainTriangle()
	{
		if (!chainAtUnit) {
			return;
		}
		if (auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton()) {
			if (chainOriginal) {
				imageSpaceManager->dynamicScreenTriShape = chainOriginal;
			}
		}
		chainOriginal.reset();
		chainAtUnit = false;
	}

	void Upscaling::ChainTriangleHold::PushUnitScreenTriangle()
	{
		auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
		if (!imageSpaceManager || unitOriginal) {
			return;
		}
		if (!imageSpaceManager->dynamicScreenTriShape || !imageSpaceManager->screenTriShape) {
			return;
		}
		unitOriginal = imageSpaceManager->dynamicScreenTriShape;
		imageSpaceManager->dynamicScreenTriShape = imageSpaceManager->screenTriShape;
	}

	void Upscaling::ChainTriangleHold::PopUnitScreenTriangle()
	{
		if (!unitOriginal) {
			return;
		}
		auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
		if (!imageSpaceManager) {
			if (ShouldLogOnce("unit-screen-triangle-lost-manager")) {
				F4R_Upscaling::g_logger->LogWarning("Unit screen triangle kept because the image space manager is unavailable");
			}
			return;
		}
		imageSpaceManager->dynamicScreenTriShape = unitOriginal;
		unitOriginal = nullptr;
	}

	void Upscaling::VATSLatch::Override()
	{
		if (!written || overridden || !maskTarget || !maskTarget->resource || !maskTarget->srv || !maskTarget->rtv) {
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
		maskOriginal = rendererData->renderTargets[VATSSlot];
		auto& live = rendererData->renderTargets[VATSSlot];
		live.texture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(maskTarget->resource);
		live.srView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(maskTarget->srv);
		live.rtView = reinterpret_cast<REX::W32::ID3D11RenderTargetView*>(maskTarget->rtv);
		overridden = true;
	}

	void Upscaling::VATSLatch::Reinstate()
	{
		if (!overridden) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (rendererData) {
			const std::uint32_t VATSSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kMenuBackground);
			if (VATSSlot < rendererData->renderTargets.size()) {
				rendererData->renderTargets[VATSSlot] = maskOriginal;
			}
		}
		maskOriginal = {};
		overridden = false;
	}

	void Upscaling::VATSLatch::Release()
	{
		maskTarget.reset();
		maskOriginal = {};
		overridden = false;
		written = false;
	}

	void Upscaling::RunOutcome::FinishSeamBeforeUI(Upscaling& a_owner)
	{
		auto* state = RE::BSGraphics::State::GetSingleton();
		if (!state) {
			return;
		}
		if (!a_owner.frame.IsInImageSpaceScope()) {
			return;
		}
		if (!a_owner.frame.RunsUpscaler()) {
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
		provider.sharpenTexture.reset();
		edgeClampTexture.reset();
		chainDepthCopy.reset();
		chainRefractionCopy.reset();
		chainMotionCopy.reset();
		chainMaterialCopy.reset();
		VATS.Release();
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
		runOutcome.providerOutputLatched = false;
	}
}

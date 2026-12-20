#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"
#include "Upscaling/Device.hpp"

#if F4R_HAS_STREAMLINE
#include "Providers/Streamline.hpp"
#endif
#if F4R_HAS_XESS
#include "Providers/XeSS.hpp"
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

	void Upscaling::OverrideVatsMask()
	{
		if (!vatsMaskWritten || vatsMaskOverridden || !vatsMaskTarget || !vatsMaskTarget->resource || !vatsMaskTarget->srv || !vatsMaskTarget->rtv) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (!rendererData) {
			return;
		}
		const std::uint32_t vatsSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kMenuBackground);
		if (vatsSlot >= rendererData->renderTargets.size()) {
			return;
		}
		vatsMaskOriginal = rendererData->renderTargets[vatsSlot];
		auto& live = rendererData->renderTargets[vatsSlot];
		live.texture = reinterpret_cast<REX::W32::ID3D11Texture2D*>(vatsMaskTarget->resource);
		live.srView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(vatsMaskTarget->srv);
		live.rtView = reinterpret_cast<REX::W32::ID3D11RenderTargetView*>(vatsMaskTarget->rtv);
		vatsMaskOverridden = true;
	}

	void Upscaling::ReinstateVatsMask()
	{
		if (!vatsMaskOverridden) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		if (rendererData) {
			const std::uint32_t vatsSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kMenuBackground);
			if (vatsSlot < rendererData->renderTargets.size()) {
				rendererData->renderTargets[vatsSlot] = vatsMaskOriginal;
			}
		}
		vatsMaskOriginal = {};
		vatsMaskOverridden = false;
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
		vatsMaskTarget.reset();
		SafeRelease(chainStencilSRV);
		SafeRelease(seamPrepareShader);
		SafeRelease(seamPrepareCB);
		SafeRelease(seamMvFixCB);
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
		vatsMaskOriginal = {};
		vatsMaskOverridden = false;
		vatsMaskWritten = false;
		providerOutputLatched = false;
	}
}

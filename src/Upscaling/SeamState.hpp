#pragma once

#include "Common.hpp"

namespace F4R_Upscaling
{
	struct ChainTargetSlots
	{
		std::uint32_t depth = 0;
		std::uint32_t refraction = 0;
		std::uint32_t motion = 0;
		std::uint32_t material = 0;
		std::uint32_t vats = 0;
	};

	[[nodiscard]] inline bool ResolveChainTargetSlots(RE::BSGraphics::RendererData& a_rendererData, ChainTargetSlots& a_out)
	{
		a_out.depth = ResolveDepthStencilID(RE::BSGraphics::DepthStencilTargetID::kMain);
		a_out.refraction = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kRefractionNormals);
		a_out.motion = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kGBufferMotionVectors);
		a_out.material = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kGBufferAmbient);
		a_out.vats = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kMenuBackground);
		return a_out.depth < a_rendererData.depthStencilTargets.size() &&
			   a_out.refraction < a_rendererData.renderTargets.size() &&
			   a_out.motion < a_rendererData.renderTargets.size() &&
			   a_out.material < a_rendererData.renderTargets.size() &&
			   a_out.vats < a_rendererData.renderTargets.size();
	}

	class SavedPipelineState
	{
	public:
		explicit SavedPipelineState(ID3D11DeviceContext* a_context)
			: context(a_context)
		{
			if (!context) {
				return;
			}
			context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, renderTargets.data(), &depthStencilView);
			context->OMGetDepthStencilState(&depthStencilState, &stencilReference);
			context->OMGetBlendState(&blendState, blendFactor.data(), &sampleMask);
			context->RSGetState(&rasterizerState);
			viewportCount = static_cast<UINT>(viewports.size());
			context->RSGetViewports(&viewportCount, viewports.data());
			context->PSGetShader(&pixelShader, nullptr, nullptr);
			context->PSGetShaderResources(0, static_cast<UINT>(pixelResources.size()), pixelResources.data());
			context->PSGetSamplers(0, 1, &pixelSampler);
			context->PSGetConstantBuffers(0, 1, &pixelConstants);
			context->VSGetShader(&vertexShader, nullptr, nullptr);
			context->IAGetInputLayout(&inputLayout);
			context->IAGetPrimitiveTopology(&topology);
		}

		SavedPipelineState(const SavedPipelineState&) = delete;
		SavedPipelineState(SavedPipelineState&&) = delete;
		SavedPipelineState& operator=(const SavedPipelineState&) = delete;
		SavedPipelineState& operator=(SavedPipelineState&&) = delete;

		~SavedPipelineState()
		{
			if (!context) {
				return;
			}
			context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, renderTargets.data(), depthStencilView);
			context->OMSetDepthStencilState(depthStencilState, stencilReference);
			context->OMSetBlendState(blendState, blendFactor.data(), sampleMask);
			context->RSSetViewports(viewportCount, viewports.data());
			context->RSSetState(rasterizerState);
			context->PSSetShaderResources(0, static_cast<UINT>(pixelResources.size()), pixelResources.data());
			context->PSSetSamplers(0, 1, &pixelSampler);
			context->PSSetConstantBuffers(0, 1, &pixelConstants);
			context->PSSetShader(pixelShader, nullptr, 0);
			context->VSSetShader(vertexShader, nullptr, 0);
			context->IASetInputLayout(inputLayout);
			context->IASetPrimitiveTopology(topology);

			for (auto*& renderTarget : renderTargets) {
				SafeRelease(renderTarget);
			}
			SafeRelease(depthStencilView);
			SafeRelease(depthStencilState);
			SafeRelease(blendState);
			SafeRelease(rasterizerState);
			SafeRelease(pixelShader);
			for (auto*& resource : pixelResources) {
				SafeRelease(resource);
			}
			SafeRelease(pixelSampler);
			SafeRelease(pixelConstants);
			SafeRelease(vertexShader);
			SafeRelease(inputLayout);
			context = nullptr;
		}

	private:
		static constexpr std::uint32_t kSavedResourceCount = 16;

		ID3D11DeviceContext* context = nullptr;
		std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> renderTargets{};
		ID3D11DepthStencilView* depthStencilView = nullptr;
		ID3D11DepthStencilState* depthStencilState = nullptr;
		UINT stencilReference = 0;
		ID3D11BlendState* blendState = nullptr;
		std::array<FLOAT, 4> blendFactor{};
		UINT sampleMask = 0xFFFFFFFF;
		ID3D11RasterizerState* rasterizerState = nullptr;
		UINT viewportCount = 0;
		std::array<D3D11_VIEWPORT, D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> viewports{};
		ID3D11PixelShader* pixelShader = nullptr;
		std::array<ID3D11ShaderResourceView*, kSavedResourceCount> pixelResources{};
		ID3D11SamplerState* pixelSampler = nullptr;
		ID3D11Buffer* pixelConstants = nullptr;
		ID3D11VertexShader* vertexShader = nullptr;
		ID3D11InputLayout* inputLayout = nullptr;
		D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
	};

	class OutputMergerScope
	{
	public:
		explicit OutputMergerScope(ID3D11DeviceContext* a_context)
			: context(a_context)
		{
			if (!context) {
				return;
			}
			context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, renderTargets.data(), &depthStencilView);
			context->OMSetRenderTargets(0, nullptr, nullptr);
		}

		OutputMergerScope(const OutputMergerScope&) = delete;
		OutputMergerScope(OutputMergerScope&&) = delete;
		OutputMergerScope& operator=(const OutputMergerScope&) = delete;
		OutputMergerScope& operator=(OutputMergerScope&&) = delete;

		~OutputMergerScope()
		{
			if (!context) {
				return;
			}
			context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, renderTargets.data(), depthStencilView);
			for (auto*& renderTarget : renderTargets) {
				SafeRelease(renderTarget);
			}
			SafeRelease(depthStencilView);
			context = nullptr;
		}

	private:
		ID3D11DeviceContext* context = nullptr;
		std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> renderTargets{};
		ID3D11DepthStencilView* depthStencilView = nullptr;
	};
}

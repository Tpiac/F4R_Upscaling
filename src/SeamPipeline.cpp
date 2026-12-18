#include "PCH.hpp"
#include "Upscaling.hpp"
#include "UpscalingDevice.hpp"

#if F4R_HAS_STREAMLINE
#include "Streamline.hpp"
#endif
#if F4R_HAS_XESS
#include "XeSS.hpp"
#endif

#include "Shaders/WaterStencilNearestPS.hpp"
#include "Shaders/ChainTargetsNearestPS.hpp"
#include "Shaders/DepthRefractionResolvePS.hpp"
#include "Shaders/MVFix.hpp"
#include "Shaders/FiniteColorRepairCS.hpp"
#include "Shaders/SeamInputPackCS.hpp"
#include "Shaders/FullscreenTriangleVS.hpp"
#include "Shaders/EdgeClampUpscalePS.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
	using namespace F4R_Upscaling;

	constexpr std::uint32_t kMaxSpatialRecoveryRun = 30;

	class OutputMergerScope
	{
	public:
		explicit OutputMergerScope(ID3D11DeviceContext* a_context) :
			context(a_context)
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

	class SavedPipelineState
	{
	public:
		explicit SavedPipelineState(ID3D11DeviceContext* a_context) :
			context(a_context)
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

	std::unique_ptr<Texture2D> CreateShaderReadableCopy(ID3D11Device* a_device, ID3D11ShaderResourceView* a_source, const char* a_tag)
	{
		if (!a_device || !a_source) {
			return nullptr;
		}
		ID3D11Resource* sourceResource = nullptr;
		a_source->GetResource(&sourceResource);
		if (!sourceResource) {
			return nullptr;
		}
		D3D11_RESOURCE_DIMENSION dimension{};
		sourceResource->GetType(&dimension);
		if (dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
			sourceResource->Release();
			return nullptr;
		}
		auto* sourceTexture = static_cast<ID3D11Texture2D*>(sourceResource);
		D3D11_TEXTURE2D_DESC sourceDesc{};
		sourceTexture->GetDesc(&sourceDesc);
		D3D11_SHADER_RESOURCE_VIEW_DESC sourceView{};
		a_source->GetDesc(&sourceView);
		sourceResource->Release();

		if (sourceDesc.SampleDesc.Count != 1 || sourceDesc.SampleDesc.Quality != 0) {
			return nullptr;
		}

		auto copy = std::make_unique<Texture2D>();
		D3D11_TEXTURE2D_DESC copyDesc = sourceDesc;
		copyDesc.Usage = D3D11_USAGE_DEFAULT;
		copyDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		copyDesc.CPUAccessFlags = 0;
		copyDesc.MiscFlags = 0;
		HRESULT hr = a_device->CreateTexture2D(&copyDesc, nullptr, &copy->resource);
		if (FAILED(hr)) {
			F4R_Upscaling::g_logger->LogWarning("{}: CreateTexture2D({}x{}) failed hr=0x{:x}", a_tag, sourceDesc.Width, sourceDesc.Height, static_cast<std::uint32_t>(hr));
			return nullptr;
		}
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.Format = sourceView.Format;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Texture2D.MipLevels = 1;
		hr = a_device->CreateShaderResourceView(copy->resource, &srvDesc, &copy->srv);
		if (FAILED(hr)) {
			F4R_Upscaling::g_logger->LogWarning("{}: CreateShaderResourceView failed hr=0x{:x}", a_tag, static_cast<std::uint32_t>(hr));
			return nullptr;
		}
		return copy;
	}

	bool CopyMatchesSource(const std::unique_ptr<Texture2D>& a_copy, ID3D11ShaderResourceView* a_source)
	{
		if (!a_copy || !a_copy->resource || !a_copy->srv || !a_source) {
			return false;
		}
		ID3D11Resource* sourceResource = nullptr;
		a_source->GetResource(&sourceResource);
		if (!sourceResource) {
			return false;
		}
		D3D11_RESOURCE_DIMENSION dimension{};
		sourceResource->GetType(&dimension);
		if (dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
			sourceResource->Release();
			return false;
		}
		D3D11_TEXTURE2D_DESC sourceDesc{};
		static_cast<ID3D11Texture2D*>(sourceResource)->GetDesc(&sourceDesc);
		D3D11_SHADER_RESOURCE_VIEW_DESC sourceView{};
		a_source->GetDesc(&sourceView);
		sourceResource->Release();

		D3D11_TEXTURE2D_DESC copyDesc{};
		a_copy->resource->GetDesc(&copyDesc);
		D3D11_SHADER_RESOURCE_VIEW_DESC copyView{};
		a_copy->srv->GetDesc(&copyView);
		return copyDesc.Width == sourceDesc.Width &&
			   copyDesc.Height == sourceDesc.Height &&
			   copyDesc.Format == sourceDesc.Format &&
			   copyView.Format == sourceView.Format;
	}
}

namespace F4R_Upscaling
{
	void Upscaling::EnsureSeamResources(
		ID3D11Device* a_device,
		std::uint32_t a_width,
		std::uint32_t a_height,
		DXGI_FORMAT a_colorTextureFormat,
		DXGI_FORMAT a_colorSrvFormat)
	{
		if (!a_device || a_width < 1 || a_height < 1) {
			return;
		}
		if (settings.method != Method::DLSS && settings.method != Method::FSR3 && settings.method != Method::XeSS) {
			return;
		}

		const bool shareInputsWithD3D12 = settings.method == Method::XeSS;

		const auto stale = [&shareInputsWithD3D12](const std::unique_ptr<Texture2D>& a_texture, std::uint32_t a_width, std::uint32_t a_height, DXGI_FORMAT a_format, bool a_shared) {
			if (!a_texture || !a_texture->resource) {
				return true;
			}
			D3D11_TEXTURE2D_DESC liveDesc{};
			a_texture->resource->GetDesc(&liveDesc);
			if (liveDesc.Width != a_width || liveDesc.Height != a_height || liveDesc.Format != a_format) {
				return true;
			}
			return a_shared && shareInputsWithD3D12 && (liveDesc.MiscFlags & D3D11_RESOURCE_MISC_SHARED) == 0;
		};

		bool colorStale = stale(seamColor, a_width, a_height, a_colorTextureFormat, true);
		if (!colorStale && seamColor && seamColor->srv) {
			D3D11_SHADER_RESOURCE_VIEW_DESC liveSrv{};
			seamColor->srv->GetDesc(&liveSrv);
			colorStale = liveSrv.Format != a_colorSrvFormat;
		}
		if (colorStale) {
			seamColor.reset();
			DXGI_FORMAT uavFormat = a_colorSrvFormat;
			if (uavFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
				uavFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
			}
			seamColor = detail::CreateSeamTexture(a_device, a_width, a_height, a_colorTextureFormat, a_colorSrvFormat, uavFormat, shareInputsWithD3D12, "seamColor");
			if (!seamColor) {
				F4R_Upscaling::g_logger->LogWarning(
					"Seam inputs: seamColor unavailable for colour format {} (srv {}, uav {})",
					static_cast<std::uint32_t>(a_colorTextureFormat), static_cast<std::uint32_t>(a_colorSrvFormat), static_cast<std::uint32_t>(uavFormat));
			}
		}
		if (stale(seamDepth, a_width, a_height, DXGI_FORMAT_R32_FLOAT, true)) {
			seamDepth.reset();
			seamDepth = detail::CreateSeamTexture(a_device, a_width, a_height, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_FLOAT, shareInputsWithD3D12, "seamDepth");
		}
		if (stale(seamMotion, a_width, a_height, DXGI_FORMAT_R16G16_FLOAT, true)) {
			seamMotion.reset();
			seamMotion = detail::CreateSeamTexture(a_device, a_width, a_height, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R16G16_FLOAT, shareInputsWithD3D12, "seamMotion");
		}
		if (stale(seamTransparency, a_width, a_height, DXGI_FORMAT_R8_UNORM, false)) {
			seamTransparency.reset();
			seamTransparency = detail::CreateSeamTexture(a_device, a_width, a_height, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8_UNORM, false, "seamTransparency");
		}
		if (stale(reactiveMaskHint, a_width, a_height, DXGI_FORMAT_R8_UNORM, false)) {
			reactiveMaskHint.reset();
			reactiveMaskHint = detail::CreateSeamTexture(a_device, a_width, a_height, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8_UNORM, false, "reactiveMaskHint");
			if (reactiveMaskHint && reactiveMaskHint->uav) {
				if (auto* ctx = GetImmediateContext()) {
					const float zeros[4] = {};
					ctx->ClearUnorderedAccessViewFloat(reactiveMaskHint->uav, zeros);
				}
			}
		}
		if (!edgeClampTexture || !edgeClampTexture->rtv ||
			stale(edgeClampTexture, a_width, a_height, a_colorTextureFormat, false)) {
			edgeClampTexture.reset();
			edgeClampTexture = std::make_unique<Texture2D>();
			D3D11_TEXTURE2D_DESC clampDesc{};
			clampDesc.Width = a_width;
			clampDesc.Height = a_height;
			clampDesc.MipLevels = 1;
			clampDesc.ArraySize = 1;
			clampDesc.Format = a_colorTextureFormat;
			clampDesc.SampleDesc.Count = 1;
			clampDesc.Usage = D3D11_USAGE_DEFAULT;
			clampDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
			HRESULT hr = a_device->CreateTexture2D(&clampDesc, nullptr, &edgeClampTexture->resource);
			if (SUCCEEDED(hr)) {
				D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
				rtvDesc.Format = a_colorSrvFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? DXGI_FORMAT_R8G8B8A8_UNORM : a_colorSrvFormat;
				rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
				rtvDesc.Texture2D.MipSlice = 0;
				hr = a_device->CreateRenderTargetView(edgeClampTexture->resource, &rtvDesc, &edgeClampTexture->rtv);
			}
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogWarning("edgeClampTexture: creation failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
				edgeClampTexture.reset();
			}
		}

		if (!seamPrepareCB) {
			seamPrepareCB = detail::CreateConstantBuffer(a_device, "seamPrepareCB", sizeof(detail::SeamInputConstants));
		}
		if (!seamPrepareShader) {
			seamPrepareShader = detail::CreateComputeShaderFromBytecode(kSeamInputPack, kSeamInputPackSize, a_device);
		}
		if (!edgeClampShader) {
			edgeClampShader = detail::CreatePixelShaderFromBytecode(kEdgeClampUpscale, kEdgeClampUpscaleSize, a_device);
		}
		if (!edgeClampCB) {
			edgeClampCB = detail::CreateConstantBuffer(a_device, "edgeClampCB", sizeof(detail::EdgeClampConstants));
		}
		if (!seamViewDepthCB) {
			seamViewDepthCB = detail::CreateConstantBuffer(a_device, "seamViewDepthCB", sizeof(detail::ViewDepthConstants));
		}
		if (settings.method == Method::DLSS || settings.method == Method::XeSS) {
			EnsureMotionVectorFixResources(a_device);
			if (!sanitizeColorShader) {
				sanitizeColorShader = detail::CreateComputeShaderFromBytecode(kFiniteColorRepair, kFiniteColorRepairSize, a_device);
			}
			if (!sanitizeColorCB) {
				sanitizeColorCB = detail::CreateConstantBuffer(a_device, "sanitizeColorCB", sizeof(detail::ColorSanitizeConstants));
			}
			if (!seamMvFixCB) {
				seamMvFixCB = detail::CreateConstantBuffer(a_device, "seamMvFixCB", sizeof(detail::MotionViewConstants));
			}
		}

		EnsureChainInputResources(a_device);
	}

	void Upscaling::EnsureChainInputResources(ID3D11Device* a_device)
	{
		if (!a_device) {
			return;
		}
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto& state = *RE::BSGraphics::State::GetSingleton();
		if (!rendererData) {
			return;
		}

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

		auto* depthSource = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->depthStencilTargets[depthSlot].srViewDepth);
		auto* refractionSource = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[refractionSlot].srView);
		auto* motionSource = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[motionSlot].srView);
		auto* materialSource = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[materialSlot].srView);

		if (!CopyMatchesSource(chainDepthCopy, depthSource)) {
			chainDepthCopy.reset();
			chainDepthCopy = CreateShaderReadableCopy(a_device, depthSource, "chainDepthCopy");
			SafeRelease(chainStencilSRV);
		}
		if (!CopyMatchesSource(chainRefractionCopy, refractionSource)) {
			chainRefractionCopy.reset();
			chainRefractionCopy = CreateShaderReadableCopy(a_device, refractionSource, "chainRefractionCopy");
		}
		if (!CopyMatchesSource(chainMotionCopy, motionSource)) {
			chainMotionCopy.reset();
			chainMotionCopy = CreateShaderReadableCopy(a_device, motionSource, "chainMotionCopy");
		}
		if (!CopyMatchesSource(chainMaterialCopy, materialSource)) {
			chainMaterialCopy.reset();
			chainMaterialCopy = CreateShaderReadableCopy(a_device, materialSource, "chainMaterialCopy");
		}

		if (chainDepthCopy && chainDepthCopy->resource && !chainStencilSRV) {
			D3D11_TEXTURE2D_DESC depthDesc{};
			chainDepthCopy->resource->GetDesc(&depthDesc);
			if (depthDesc.Format == DXGI_FORMAT_R24G8_TYPELESS || depthDesc.Format == DXGI_FORMAT_D24_UNORM_S8_UINT) {
				D3D11_SHADER_RESOURCE_VIEW_DESC stencilDesc{};
				stencilDesc.Format = DXGI_FORMAT_X24_TYPELESS_G8_UINT;
				stencilDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
				stencilDesc.Texture2D.MipLevels = 1;
				const HRESULT hr = a_device->CreateShaderResourceView(chainDepthCopy->resource, &stencilDesc, &chainStencilSRV);
				if (FAILED(hr)) {
					F4R_Upscaling::g_logger->LogWarning("chainStencilSRV: CreateShaderResourceView failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
					chainStencilSRV = nullptr;
				}
			}
		}

		auto* vatsSource = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[vatsSlot].srView);
		if (vatsSource) {
			D3D11_SHADER_RESOURCE_VIEW_DESC vatsView{};
			vatsSource->GetDesc(&vatsView);
			bool recreate = !vatsMaskTarget || !vatsMaskTarget->resource || !vatsMaskTarget->srv || !vatsMaskTarget->rtv;
			if (!recreate) {
				D3D11_TEXTURE2D_DESC current{};
				vatsMaskTarget->resource->GetDesc(&current);
				recreate = current.Width != state.screenWidth || current.Height != state.screenHeight || current.Format != vatsView.Format;
			}
			if (recreate) {
				vatsMaskTarget.reset();
				vatsMaskTarget = std::make_unique<Texture2D>();
				D3D11_TEXTURE2D_DESC texDesc{};
				texDesc.Width = state.screenWidth;
				texDesc.Height = state.screenHeight;
				texDesc.MipLevels = 1;
				texDesc.ArraySize = 1;
				texDesc.Format = vatsView.Format;
				texDesc.SampleDesc.Count = 1;
				texDesc.Usage = D3D11_USAGE_DEFAULT;
				texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
				HRESULT hr = a_device->CreateTexture2D(&texDesc, nullptr, &vatsMaskTarget->resource);
				if (SUCCEEDED(hr)) {
					hr = a_device->CreateShaderResourceView(vatsMaskTarget->resource, nullptr, &vatsMaskTarget->srv);
				}
				if (SUCCEEDED(hr)) {
					hr = a_device->CreateRenderTargetView(vatsMaskTarget->resource, nullptr, &vatsMaskTarget->rtv);
				}
				if (FAILED(hr)) {
					F4R_Upscaling::g_logger->LogWarning("vatsMaskTarget: creation failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
					vatsMaskTarget.reset();
				}
			}
		}

		if (!fullscreenTriangleVS) {
			fullscreenTriangleVS = detail::CreateVertexShaderFromBytecode(kFullscreenTriangle, kFullscreenTriangleSize, a_device);
		}
		if (!depthRefractionShader) {
			depthRefractionShader = detail::CreatePixelShaderFromBytecode(kDepthRefractionResolve, kDepthRefractionResolveSize, a_device);
		}
		if (!aboveWaterStencilShader) {
			aboveWaterStencilShader = detail::CreatePixelShaderFromBytecode(kWaterStencilNearest, kWaterStencilNearestSize, a_device);
		}
		if (!chainInputsShader) {
			chainInputsShader = detail::CreatePixelShaderFromBytecode(kChainTargetsNearest, kChainTargetsNearestSize, a_device);
		}
		if (!seamResolveCB) {
			seamResolveCB = detail::CreateConstantBuffer(a_device, "seamResolveCB", sizeof(detail::DepthResolveConstants));
		}
		if (!seamNearestCB) {
			seamNearestCB = detail::CreateConstantBuffer(a_device, "seamNearestCB", sizeof(detail::NearestExtentConstants));
		}
		if (!seamLinearClamp) {
			D3D11_SAMPLER_DESC samplerDesc{};
			samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
			samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
			samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
			samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
			const HRESULT hr = a_device->CreateSamplerState(&samplerDesc, &seamLinearClamp);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateSamplerState(seamLinearClamp) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
			}
		}
		if (!seamRasterizer) {
			D3D11_RASTERIZER_DESC rasterizerDesc{};
			rasterizerDesc.FillMode = D3D11_FILL_SOLID;
			rasterizerDesc.CullMode = D3D11_CULL_NONE;
			rasterizerDesc.DepthClipEnable = FALSE;
			rasterizerDesc.MultisampleEnable = FALSE;
			const HRESULT hr = a_device->CreateRasterizerState(&rasterizerDesc, &seamRasterizer);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateRasterizerState(seam) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
			}
		}
		if (!seamBlend) {
			D3D11_BLEND_DESC blendDesc{};
			for (auto& renderTarget : blendDesc.RenderTarget) {
				renderTarget.BlendEnable = FALSE;
				renderTarget.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
			}
			const HRESULT hr = a_device->CreateBlendState(&blendDesc, &seamBlend);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateBlendState(seam) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
			}
		}
		if (!seamDepthWriteState) {
			D3D11_DEPTH_STENCIL_DESC depthStencilDesc{};
			depthStencilDesc.DepthEnable = TRUE;
			depthStencilDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
			depthStencilDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
			depthStencilDesc.StencilEnable = FALSE;
			const HRESULT hr = a_device->CreateDepthStencilState(&depthStencilDesc, &seamDepthWriteState);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateDepthStencilState(seamDepthWrite) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
			}
		}
		if (!seamStencilWriteState) {
			D3D11_DEPTH_STENCIL_DESC stencilDesc{};
			stencilDesc.DepthEnable = FALSE;
			stencilDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
			stencilDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
			stencilDesc.StencilEnable = TRUE;
			stencilDesc.StencilReadMask = 0xFF;
			stencilDesc.StencilWriteMask = 0xFF;
			stencilDesc.FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
			stencilDesc.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
			stencilDesc.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
			stencilDesc.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
			stencilDesc.BackFace = stencilDesc.FrontFace;
			const HRESULT hr = a_device->CreateDepthStencilState(&stencilDesc, &seamStencilWriteState);
			if (FAILED(hr)) {
				F4R_Upscaling::g_logger->LogError("CreateDepthStencilState(seamStencilWrite) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
			}
		}
	}

	bool Upscaling::DispatchInputPrepare(std::uint32_t a_width, std::uint32_t a_height)
	{
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (!rendererData || !ctx || a_width < 1 || a_height < 1) {
			return false;
		}
		if (!seamPrepareShader || !seamPrepareCB ||
			!seamColor || !seamColor->srv || !seamColor->uav ||
			!seamDepth || !seamDepth->srv || !seamDepth->uav ||
			!seamMotion || !seamMotion->srv || !seamMotion->uav ||
			!seamTransparency || !seamTransparency->srv || !seamTransparency->uav) {
			return false;
		}

		const std::uint32_t colorSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kMain);
		const std::uint32_t materialSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kGBufferAmbient);
		const std::uint32_t motionSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kGBufferMotionVectors);
		const std::uint32_t depthSlot = ResolveDepthStencilID(RE::BSGraphics::DepthStencilTargetID::kMain);
		if (colorSlot >= rendererData->renderTargets.size() ||
			materialSlot >= rendererData->renderTargets.size() ||
			motionSlot >= rendererData->renderTargets.size() ||
			depthSlot >= rendererData->depthStencilTargets.size()) {
			return false;
		}

		auto* colorSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[colorSlot].srView);
		auto* materialSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[materialSlot].srView);
		auto* motionSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[motionSlot].srView);
		auto* depthSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->depthStencilTargets[depthSlot].srViewDepth);
		if (!colorSRV || !materialSRV || !motionSRV || !depthSRV) {
			return false;
		}

		detail::SeamInputConstants constants{};
		constants.samplingExtentX = static_cast<float>(a_width);
		constants.samplingExtentY = static_cast<float>(a_height);
		constants.paddingX = 0.0f;
		constants.paddingY = 0.0f;
		ctx->UpdateSubresource(seamPrepareCB, 0, nullptr, &constants, 0, 0);

		OutputMergerScope outputMerger(ctx);

		ID3D11ShaderResourceView* srvs[4] = { colorSRV, materialSRV, motionSRV, depthSRV };
		ID3D11UnorderedAccessView* uavs[4] = { seamColor->uav, seamTransparency->uav, seamMotion->uav, seamDepth->uav };
		ctx->CSSetShaderResources(0, 4, srvs);
		ctx->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
		ctx->CSSetConstantBuffers(0, 1, &seamPrepareCB);
		ctx->CSSetShader(seamPrepareShader, nullptr, 0);
		ctx->Dispatch((a_width + 7) / 8, (a_height + 7) / 8, 1);

		ID3D11ShaderResourceView* nullSRVs[4] = {};
		ID3D11UnorderedAccessView* nullUAVs[4] = {};
		ID3D11Buffer* nullBuffer = nullptr;
		ctx->CSSetShaderResources(0, 4, nullSRVs);
		ctx->CSSetUnorderedAccessViews(0, 4, nullUAVs, nullptr);
		ctx->CSSetConstantBuffers(0, 1, &nullBuffer);
		ctx->CSSetShader(nullptr, nullptr, 0);

		return true;
	}

	bool Upscaling::PrepareMvFixInputs(std::uint32_t a_width, std::uint32_t a_height)
	{
		auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
		auto* ctx = GetImmediateContext();
		if (!rendererData || !ctx || a_width < 1 || a_height < 1) {
			return false;
		}
		if (!sanitizeColorShader || !sanitizeColorCB || !mvFixShader || !seamMvFixCB || !seamViewDepthCB ||
			!seamColor || !seamColor->uav ||
			!seamDepth || !seamDepth->uav ||
			!seamMotion || !seamMotion->uav ||
			!seamTransparency || !seamTransparency->uav) {
			static bool missingLogged = false;
			if (!missingLogged) {
				missingLogged = true;
				F4R_Upscaling::g_logger->LogWarning("MVFix: shaders or seam outputs unavailable, keeping the current inputs");
			}
			return false;
		}

		const std::uint32_t colorSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kMain);
		const std::uint32_t materialSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kGBufferAmbient);
		const std::uint32_t motionSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kGBufferMotionVectors);
		const std::uint32_t depthSlot = ResolveDepthStencilID(RE::BSGraphics::DepthStencilTargetID::kMain);
		if (colorSlot >= rendererData->renderTargets.size() ||
			materialSlot >= rendererData->renderTargets.size() ||
			motionSlot >= rendererData->renderTargets.size() ||
			depthSlot >= rendererData->depthStencilTargets.size()) {
			return false;
		}

		auto* colorSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[colorSlot].srView);
		auto* materialSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[materialSlot].srView);
		auto* motionSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[motionSlot].srView);
		auto* depthSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->depthStencilTargets[depthSlot].srViewDepth);
		if (!colorSRV || !materialSRV || !motionSRV || !depthSRV) {
			return false;
		}

		detail::ViewDepthConstants viewDepthConstants{};
		detail::FillViewDepthConstants(viewDepthConstants);
		ctx->UpdateSubresource(seamViewDepthCB, 0, nullptr, &viewDepthConstants, 0, 0);

		OutputMergerScope outputMerger(ctx);

		detail::ColorSanitizeConstants sanitizeConstants{};
		sanitizeConstants.activeExtentX = static_cast<float>(a_width);
		sanitizeConstants.activeExtentY = static_cast<float>(a_height);
		sanitizeConstants.jitterX = jitterX;
		sanitizeConstants.jitterY = jitterY;
		ctx->UpdateSubresource(sanitizeColorCB, 0, nullptr, &sanitizeConstants, 0, 0);

		ID3D11ShaderResourceView* sanitizeSRVs[1] = { colorSRV };
		ID3D11UnorderedAccessView* sanitizeUAVs[1] = { seamColor->uav };
		ID3D11Buffer* sanitizeBuffers[2] = { sanitizeColorCB, seamViewDepthCB };
		ctx->CSSetShaderResources(0, 1, sanitizeSRVs);
		ctx->CSSetUnorderedAccessViews(0, 1, sanitizeUAVs, nullptr);
		ctx->CSSetConstantBuffers(0, 2, sanitizeBuffers);
		ctx->CSSetShader(sanitizeColorShader, nullptr, 0);
		ctx->Dispatch((a_width + 7) / 8, (a_height + 7) / 8, 1);

		detail::MotionViewConstants mvConstants{};
		mvConstants.renderExtentX = static_cast<float>(a_width);
		mvConstants.renderExtentY = static_cast<float>(a_height);
		ctx->UpdateSubresource(seamMvFixCB, 0, nullptr, &mvConstants, 0, 0);

		ID3D11ShaderResourceView* mvSRVs[3] = { materialSRV, motionSRV, depthSRV };
		ID3D11UnorderedAccessView* mvUAVs[3] = { seamTransparency->uav, seamMotion->uav, seamDepth->uav };
		ID3D11Buffer* mvBuffers[2] = { seamMvFixCB, seamViewDepthCB };
		ctx->CSSetShaderResources(0, 3, mvSRVs);
		ctx->CSSetUnorderedAccessViews(0, 3, mvUAVs, nullptr);
		ctx->CSSetConstantBuffers(0, 2, mvBuffers);
		ctx->CSSetShader(mvFixShader, nullptr, 0);
		ctx->Dispatch((a_width + 7) / 8, (a_height + 7) / 8, 1);

		ID3D11ShaderResourceView* nullSRVs[3] = {};
		ID3D11UnorderedAccessView* nullUAVs[3] = {};
		ID3D11Buffer* nullBuffers[2] = {};
		ctx->CSSetShaderResources(0, 3, nullSRVs);
		ctx->CSSetUnorderedAccessViews(0, 3, nullUAVs, nullptr);
		ctx->CSSetConstantBuffers(0, 2, nullBuffers);
		ctx->CSSetShader(nullptr, nullptr, 0);

		return true;
	}

	bool Upscaling::PrepareProviderInputs(std::uint32_t a_width, std::uint32_t a_height, Method a_method)
	{
		switch (a_method) {
		case Method::DLSS:
		case Method::XeSS:
			if (!DispatchInputPrepare(a_width, a_height)) {
				return false;
			}
			return PrepareMvFixInputs(a_width, a_height);
		case Method::FSR3:
			return DispatchInputPrepare(a_width, a_height);
		default:
			return false;
		}
	}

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

		if (!fullscreenTriangleVS || !depthRefractionShader || !chainInputsShader || !seamResolveCB ||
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
		detail::ClipDepthMatrices repair{};
		const bool repairAvailable = detail::GetClipDepthMatrices(repair);
		resolveConstants.clipDepthEnabled = 0;
		if (repairAvailable) {
			resolveConstants.clipDepth = repair;
		}
		ctx->UpdateSubresource(seamResolveCB, 0, nullptr, &resolveConstants, 0, 0);
		ctx->PSSetConstantBuffers(0, 1, &seamResolveCB);

		detail::NearestExtentConstants nearestConstants{};
		nearestConstants.samplingExtentX = static_cast<float>(a_width);
		nearestConstants.samplingExtentY = static_cast<float>(a_height);
		nearestConstants.paddingX = 0.0f;
		nearestConstants.paddingY = 0.0f;
		ctx->UpdateSubresource(seamNearestCB, 0, nullptr, &nearestConstants, 0, 0);

		{
			const bool copiesAvailable = chainDepthCopy && chainDepthCopy->srv && chainRefractionCopy && chainRefractionCopy->srv;
			const bool targetsAvailable = depthTarget.texture && depthTarget.dsView[0] && refractionTarget.texture && refractionTarget.rtView;
			if (copiesAvailable && targetsAvailable) {
				ctx->CopyResource(chainDepthCopy->resource, reinterpret_cast<ID3D11Resource*>(depthTarget.texture));

				D3D11_TEXTURE2D_DESC refractionDesc{};
				reinterpret_cast<ID3D11Texture2D*>(refractionTarget.texture)->GetDesc(&refractionDesc);
				D3D11_BOX refractionBox{};
				refractionBox.right = std::min(a_width + 1, refractionDesc.Width);
				refractionBox.bottom = std::min(a_height + 1, refractionDesc.Height);
				refractionBox.back = 1;
				ctx->CopySubresourceRegion(chainRefractionCopy->resource, 0, 0, 0, 0,
					reinterpret_cast<ID3D11Resource*>(refractionTarget.texture), 0, &refractionBox);

				ID3D11RenderTargetView* rtvs[1] = { reinterpret_cast<ID3D11RenderTargetView*>(refractionTarget.rtView) };
				ctx->OMSetRenderTargets(1, rtvs, reinterpret_cast<ID3D11DepthStencilView*>(depthTarget.dsView[0]));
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
					F4R_Upscaling::g_logger->LogWarning("ChainInputs depth pass skipped: copies={} targets={}",
						copiesAvailable ? "ready" : "missing", targetsAvailable ? "ready" : "missing");
				}
			}
		}

		{
			const auto splitScreenIndex = static_cast<std::size_t>(RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_DEPTH_OF_FIELD_SPLIT_SCREEN);
			auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
			auto* splitScreenEffect = imageSpaceManager && imageSpaceManager->effectList.size() > splitScreenIndex
				? imageSpaceManager->effectList[splitScreenIndex]
				: nullptr;
			if (splitScreenEffect && splitScreenEffect->IsActive()) {
				if (aboveWaterStencilShader && seamStencilWriteState && chainStencilSRV && depthTarget.dsView[0]) {
					auto* dsv = reinterpret_cast<ID3D11DepthStencilView*>(depthTarget.dsView[0]);
					ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_STENCIL, 0.0f, 0);
					ctx->OMSetRenderTargets(0, nullptr, dsv);
					ctx->OMSetDepthStencilState(seamStencilWriteState, 0xFF);
					ctx->PSSetConstantBuffers(0, 1, &seamNearestCB);
					ctx->PSSetShaderResources(0, 1, &chainStencilSRV);
					ctx->PSSetShader(aboveWaterStencilShader, nullptr, 0);
					ctx->Draw(3, 0);
					ctx->OMSetDepthStencilState(seamDepthWriteState, 0);
				}
			}
		}

		{
			const auto vatsIndex = static_cast<std::size_t>(RE::ImageSpaceManager::ImageSpaceEffectEnum::EFFECT_VATS_TARGET);
			auto* imageSpaceManager = RE::ImageSpaceManager::GetSingleton();
			auto* vatsEffect = imageSpaceManager && imageSpaceManager->effectList.size() > vatsIndex
				? imageSpaceManager->effectList[vatsIndex]
				: nullptr;
			auto* vatsSourceSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[vatsSlot].srView);
			const bool vats = vatsEffect && vatsEffect->IsActive() && vatsSourceSRV && vatsMaskTarget && vatsMaskTarget->rtv;

			const bool copiesAvailable = chainMotionCopy && chainMotionCopy->srv && chainMaterialCopy && chainMaterialCopy->srv;
			const bool targetsAvailable = motionTarget.texture && motionTarget.rtView && materialTarget.texture && materialTarget.rtView;
			if (copiesAvailable && targetsAvailable) {
				D3D11_TEXTURE2D_DESC motionDesc{};
				reinterpret_cast<ID3D11Texture2D*>(motionTarget.texture)->GetDesc(&motionDesc);
				D3D11_BOX motionBox{};
				motionBox.right = std::min(a_width + 1, motionDesc.Width);
				motionBox.bottom = std::min(a_height + 1, motionDesc.Height);
				motionBox.back = 1;
				ctx->CopySubresourceRegion(chainMotionCopy->resource, 0, 0, 0, 0,
					reinterpret_cast<ID3D11Resource*>(motionTarget.texture), 0, &motionBox);

				D3D11_TEXTURE2D_DESC materialDesc{};
				reinterpret_cast<ID3D11Texture2D*>(materialTarget.texture)->GetDesc(&materialDesc);
				D3D11_BOX materialBox{};
				materialBox.right = std::min(a_width + 1, materialDesc.Width);
				materialBox.bottom = std::min(a_height + 1, materialDesc.Height);
				materialBox.back = 1;
				ctx->CopySubresourceRegion(chainMaterialCopy->resource, 0, 0, 0, 0,
					reinterpret_cast<ID3D11Resource*>(materialTarget.texture), 0, &materialBox);

				ID3D11RenderTargetView* rtvs[3] = {
					reinterpret_cast<ID3D11RenderTargetView*>(motionTarget.rtView),
					reinterpret_cast<ID3D11RenderTargetView*>(materialTarget.rtView),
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
				ctx->PSSetShader(chainInputsShader, nullptr, 0);
				ctx->Draw(3, 0);

				vatsMaskWritten = vats;
			}
			else {
				static bool maskPassLogged = false;
				if (!maskPassLogged) {
					maskPassLogged = true;
					F4R_Upscaling::g_logger->LogWarning("ChainInputs mask pass skipped: copies={} targets={}",
						copiesAvailable ? "ready" : "missing", targetsAvailable ? "ready" : "missing");
				}
			}
		}

		ID3D11ShaderResourceView* nullSRVs[3] = {};
		ctx->PSSetShaderResources(0, 3, nullSRVs);
		ctx->OMSetRenderTargets(0, nullptr, nullptr);
	}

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

		ID3D11RenderTargetView* savedRTVs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
		ID3D11DepthStencilView* savedDSV = nullptr;
		ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedRTVs, &savedDSV);
		ctx->OMSetRenderTargets(0, nullptr, nullptr);
		ctx->CopyResource(destination, a_source);
		ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedRTVs, savedDSV);
		for (auto*& rtv : savedRTVs) {
			SafeRelease(rtv);
		}
		SafeRelease(savedDSV);

		return true;
	}

	bool Upscaling::CommitUpscaledScene(ID3D11Resource* a_providerOutput)
	{
		return CopyToMainRenderTarget(a_providerOutput);
	}

	bool Upscaling::RunSpatialRecovery(std::uint32_t a_renderWidth, std::uint32_t a_renderHeight)
	{
		auto* ctx = GetImmediateContext();
		if (!ctx || a_renderWidth < 1 || a_renderHeight < 1) {
			return false;
		}
		const bool pipelineReady =
			seamColor && seamColor->resource && seamColor->srv &&
			edgeClampTexture && edgeClampTexture->resource && edgeClampTexture->rtv &&
			fullscreenTriangleVS && edgeClampShader && edgeClampCB &&
			seamLinearClamp && seamRasterizer && seamBlend && seamDepthWriteState;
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
		constants.jitterOffsetX = 0.0f;
		constants.jitterOffsetY = 0.0f;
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

	bool Upscaling::RunSeamForRange(bool a_fullRange)
	{
		if (!a_fullRange) {
			return false;
		}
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

		std::uint32_t renderW = static_cast<std::uint32_t>(static_cast<float>(state->screenWidth) * currentScale);
		std::uint32_t renderH = static_cast<std::uint32_t>(static_cast<float>(state->screenHeight) * currentScale);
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
			OverrideVatsMask();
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
#if F4R_HAS_DLSS
		if (settings.method == Method::DLSS) {
			if (!seamColor || !seamColor->resource || !seamColor->srv ||
				!seamMotion || !seamDepth ||
				!dlssOutputTexture || !dlssOutputTexture->resource || !dlssOutputTexture->srv) {
				return recoverSpatialOrFail();
			}
			if (!Streamline::GetSingleton().Evaluate(
					seamColor->resource,
					dlssOutputTexture->resource,
					seamMotion->resource,
					seamDepth->resource,
					seamTransparency ? seamTransparency->resource : nullptr,
					reactiveMaskHint ? reactiveMaskHint->resource : nullptr,
					jitterX, jitterY, renderW, renderH, providerQuality)) {
				return recoverSpatialOrFail();
			}
			providerOutput = dlssOutputTexture->resource;
			providerOutputView = dlssOutputTexture->srv;
		}
#endif
#if F4R_HAS_FSR3
		if (settings.method == Method::FSR3) {
			if (!fidelityFX || !seamColor || !seamColor->resource ||
				!fsrOutputTexture || !fsrOutputTexture->resource) {
				return recoverSpatialOrFail();
			}
			providerOutput = fidelityFX->Apply(
				seamColor->resource,
				fsrOutputTexture->resource,
				seamDepth ? seamDepth->resource : nullptr,
				seamMotion ? seamMotion->resource : nullptr,
				jitterX, jitterY, renderW, renderH);
			if (!providerOutput) {
				return recoverSpatialOrFail();
			}
		}
#endif
#if F4R_HAS_XESS
		if (settings.method == Method::XeSS) {
			if (!seamColor || !seamColor->resource ||
				!seamMotion || !seamMotion->resource ||
				!seamDepth || !seamDepth->resource ||
				!xessOutputTexture || !xessOutputTexture->resource || !xessOutputTexture->srv) {
				return recoverSpatialOrFail();
			}
			if (!XeSS::GetSingleton().Execute(
					seamColor->resource,
					seamMotion->resource,
					seamDepth->resource,
					xessOutputTexture.get(),
					jitterX, jitterY, renderW, renderH,
					resetHistory ? 1u : 0u)) {
				return recoverSpatialOrFail();
			}
			providerOutput = xessOutputTexture->resource;
			providerOutputView = xessOutputTexture->srv;
		}
#endif

		if (!providerOutput) {
			return recoverSpatialOrFail();
		}

		ID3D11Resource* publicationOutput = providerOutput;
		if (settings.method != Method::FSR3 &&
			settings.sharpness > 0.0f &&
			providerOutputView &&
			seamSharpenTexture && seamSharpenTexture->uav &&
			rcasShader && rcasCB) {
			const float sharpness = std::clamp(settings.sharpness, 0.0f, 1.0f);
			detail::RCASConstants constants{};
			constants.sharpness = std::exp2(2.0f * sharpness - 2.0f);
			ctx->UpdateSubresource(rcasCB, 0, nullptr, &constants, 0, 0);

			D3D11_TEXTURE2D_DESC sharpenDesc{};
			seamSharpenTexture->resource->GetDesc(&sharpenDesc);
			detail::RunComputePass(ctx, rcasShader, rcasCB, &providerOutputView, 1, seamSharpenTexture->uav,
				(sharpenDesc.Width + 7) / 8, (sharpenDesc.Height + 7) / 8);
			publicationOutput = seamSharpenTexture->resource;
		}

		RestoreChainBuffers(renderW, renderH);
		if (!CommitUpscaledScene(publicationOutput)) {
			if (!RunSpatialRecovery(renderW, renderH)) {
				ReturnChainToFullExtent();
				QueueNativeFallback();
				providerOutputLatched = false;
				return false;
			}
			ReturnChainToFullExtent();
			providerOutputLatched = false;
			OverrideVatsMask();
			noteSpatialRecovery();
			return true;
		}

		resetHistory = false;
		providerOutputLatched = true;
		spatialRecoveryRun = 0;
		ReturnChainToFullExtent();
		OverrideVatsMask();
		return true;
	}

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
		if (!vatsMaskWritten || vatsMaskOverridden || !vatsMaskTarget || !vatsMaskTarget->resource ||
			!vatsMaskTarget->srv || !vatsMaskTarget->rtv) {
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
		SafeRelease(sanitizeColorShader);
		SafeRelease(sanitizeColorCB);
		SafeRelease(seamMvFixCB);
		SafeRelease(seamViewDepthCB);
		SafeRelease(fullscreenTriangleVS);
		SafeRelease(depthRefractionShader);
		SafeRelease(aboveWaterStencilShader);
		SafeRelease(chainInputsShader);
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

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
#include "Shaders/SeamInputPackCS.hpp"
#include "Shaders/FullscreenTriangleVS.hpp"
#include "Shaders/EdgeClampUpscalePS.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
	using namespace F4R_Upscaling;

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
		if (!chainTargetsShader) {
			chainTargetsShader = detail::CreatePixelShaderFromBytecode(kChainTargetsNearest, kChainTargetsNearestSize, a_device);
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
		ctx->Dispatch((a_width + kDispatchGroupSize - 1) / kDispatchGroupSize, (a_height + kDispatchGroupSize - 1) / kDispatchGroupSize, 1);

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
		if (!mvFixShader || !seamMvFixCB || !seamViewDepthCB ||
			!seamColor || !seamColor->uav ||
			!seamDepth || !seamDepth->uav ||
			!seamMotion || !seamMotion->uav ||
			!seamTransparency) {
			static bool missingLogged = false;
			if (!missingLogged) {
				missingLogged = true;
				F4R_Upscaling::g_logger->LogWarning("MVFix: shaders or seam outputs unavailable, keeping the current inputs");
			}
			return false;
		}

		const std::uint32_t motionSlot = ResolveRenderTargetID(RE::BSGraphics::RenderTargetID::kGBufferMotionVectors);
		const std::uint32_t depthSlot = ResolveDepthStencilID(RE::BSGraphics::DepthStencilTargetID::kMain);
		if (motionSlot >= rendererData->renderTargets.size() ||
			depthSlot >= rendererData->depthStencilTargets.size()) {
			return false;
		}

		auto* motionSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->renderTargets[motionSlot].srView);
		auto* depthSRV = reinterpret_cast<ID3D11ShaderResourceView*>(rendererData->depthStencilTargets[depthSlot].srViewDepth);
		if (!motionSRV || !depthSRV) {
			return false;
		}

		detail::ViewDepthConstants viewDepthConstants{};
		detail::FillViewDepthConstants(viewDepthConstants);
		ctx->UpdateSubresource(seamViewDepthCB, 0, nullptr, &viewDepthConstants, 0, 0);

		OutputMergerScope outputMerger(ctx);

		detail::MotionViewConstants mvConstants{};
		mvConstants.renderExtentX = static_cast<float>(a_width);
		mvConstants.renderExtentY = static_cast<float>(a_height);
		ctx->UpdateSubresource(seamMvFixCB, 0, nullptr, &mvConstants, 0, 0);

		ID3D11ShaderResourceView* mvSRVs[2] = { motionSRV, depthSRV };
		ID3D11UnorderedAccessView* mvUAVs[1] = { seamMotion->uav };
		ID3D11Buffer* mvBuffers[2] = { seamMvFixCB, seamViewDepthCB };
		ctx->CSSetShaderResources(1, 2, mvSRVs);
		ctx->CSSetUnorderedAccessViews(1, 1, mvUAVs, nullptr);
		ctx->CSSetConstantBuffers(0, 2, mvBuffers);
		ctx->CSSetShader(mvFixShader, nullptr, 0);
		ctx->Dispatch((a_width + kDispatchGroupSize - 1) / kDispatchGroupSize, (a_height + kDispatchGroupSize - 1) / kDispatchGroupSize, 1);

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
}

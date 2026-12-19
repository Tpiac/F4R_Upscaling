#include "XeSS.hpp"
#include "PCH.hpp"
#include "Upscaling.hpp"

#include <dxgi1_2.h>

#include <filesystem>
#include <string_view>

#if F4R_HAS_XESS

namespace F4R_Upscaling
{
	namespace
	{
		void XeSSResourceBarrier(
			ID3D12GraphicsCommandList* a_list,
			ID3D12Resource* a_resource,
			D3D12_RESOURCE_STATES a_before,
			D3D12_RESOURCE_STATES a_after)
		{
			D3D12_RESOURCE_BARRIER barrier{};
			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
			barrier.Transition.pResource = a_resource;
			barrier.Transition.StateBefore = a_before;
			barrier.Transition.StateAfter = a_after;
			barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			a_list->ResourceBarrier(1, &barrier);
		}

		std::string_view XeSSResultToString(xess_result_t a_result)
		{
			switch (a_result) {
				case XESS_RESULT_WARNING_NONEXISTING_FOLDER:
					return "WARNING_NONEXISTING_FOLDER";
				case XESS_RESULT_WARNING_OLD_DRIVER:
					return "WARNING_OLD_DRIVER";
				case XESS_RESULT_SUCCESS:
					return "SUCCESS";
				case XESS_RESULT_ERROR_UNSUPPORTED_DEVICE:
					return "ERROR_UNSUPPORTED_DEVICE";
				case XESS_RESULT_ERROR_UNSUPPORTED_DRIVER:
					return "ERROR_UNSUPPORTED_DRIVER";
				case XESS_RESULT_ERROR_UNINITIALIZED:
					return "ERROR_UNINITIALIZED";
				case XESS_RESULT_ERROR_INVALID_ARGUMENT:
					return "ERROR_INVALID_ARGUMENT";
				case XESS_RESULT_ERROR_DEVICE_OUT_OF_MEMORY:
					return "ERROR_DEVICE_OUT_OF_MEMORY";
				case XESS_RESULT_ERROR_DEVICE:
					return "ERROR_DEVICE";
				case XESS_RESULT_ERROR_NOT_IMPLEMENTED:
					return "ERROR_NOT_IMPLEMENTED";
				case XESS_RESULT_ERROR_INVALID_CONTEXT:
					return "ERROR_INVALID_CONTEXT";
				case XESS_RESULT_ERROR_OPERATION_IN_PROGRESS:
					return "ERROR_OPERATION_IN_PROGRESS";
				case XESS_RESULT_ERROR_UNSUPPORTED:
					return "ERROR_UNSUPPORTED";
				case XESS_RESULT_ERROR_CANT_LOAD_LIBRARY:
					return "ERROR_CANT_LOAD_LIBRARY";
				case XESS_RESULT_ERROR_WRONG_CALL_ORDER:
					return "ERROR_WRONG_CALL_ORDER";
				case XESS_RESULT_ERROR_UNKNOWN:
					return "ERROR_UNKNOWN";
				default:
					return "UNKNOWN";
			}
		}
	}

	XeSS& XeSS::GetSingleton()
	{
		static XeSS instance;
		return instance;
	}

	bool XeSS::Load()
	{
		if (module.IsValid()) {
			return true;
		}
		if (failed) {
			return false;
		}

		const std::filesystem::path dllPath = Platform::ModuleDirectory() / "XeSS" / "libxess.dll";

		if (!module.Load(dllPath)) {
			F4R_Upscaling::g_logger->LogCritical("XeSS: failed to load library, error {0:x}", F4R_Upscaling::Platform::LastErrorCode());
			failed = true;
			return false;
		}

		xessD3D12CreateContext = module.Resolve<PFun_xessD3D12CreateContext>("xessD3D12CreateContext");
		xessD3D12Init = module.Resolve<PFun_xessD3D12Init>("xessD3D12Init");
		xessD3D12Execute = module.Resolve<PFun_xessD3D12Execute>("xessD3D12Execute");
		xessDestroyContext = module.Resolve<PFun_xessDestroyContext>("xessDestroyContext");
		xessSetJitterScale = module.Resolve<PFun_xessSetJitterScale>("xessSetJitterScale");
		xessSetVelocityScale = module.Resolve<PFun_xessSetVelocityScale>("xessSetVelocityScale");
		xessIsOptimalDriver = module.Resolve<PFun_xessIsOptimalDriver>("xessIsOptimalDriver");

		if (!xessD3D12CreateContext || !xessD3D12Init || !xessD3D12Execute || !xessDestroyContext) {
			F4R_Upscaling::g_logger->LogCritical("XeSS: failed to resolve exports");
			module.Unload();
			failed = true;
			return false;
		}

		loaded = true;
		F4R_Upscaling::g_logger->LogInformation("XeSS: library loaded");
		return true;
	}

	bool XeSS::CreateD3D12(ID3D11Device* a_device, ID3D11DeviceContext* a_context)
	{
		if (!a_device || !a_context) {
			F4R_Upscaling::g_logger->LogWarning("CreateD3D12: null device/context");
			return false;
		}

		device11 = a_device;

		if (FAILED(a_device->QueryInterface(IID_PPV_ARGS(&device5)))) {
			F4R_Upscaling::g_logger->LogWarning("ID3D11Device5 not available (ENB or old driver?)");
			return false;
		}

		if (FAILED(a_context->QueryInterface(IID_PPV_ARGS(&context4)))) {
			F4R_Upscaling::g_logger->LogWarning("ID3D11DeviceContext4 not available");
			return false;
		}

		IDXGIDevice* dxgiDevice = nullptr;
		if (FAILED(a_device->QueryInterface(IID_PPV_ARGS(&dxgiDevice)))) {
			F4R_Upscaling::g_logger->LogWarning("IDXGIDevice not available");
			return false;
		}

		IDXGIAdapter* adapter = nullptr;
		HRESULT hr = dxgiDevice->GetAdapter(&adapter);
		SafeRelease(dxgiDevice);
		if (FAILED(hr) || !adapter) {
			F4R_Upscaling::g_logger->LogWarning("Failed to get adapter");
			return false;
		}

		hr = D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device));
		SafeRelease(adapter);
		if (FAILED(hr)) {
			F4R_Upscaling::g_logger->LogWarning("D3D12CreateDevice failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
			return false;
		}

		D3D12_COMMAND_QUEUE_DESC queueDesc{};
		queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
		queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
		queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
		queueDesc.NodeMask = 0;
		if (FAILED(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&commandQueue)))) {
			F4R_Upscaling::g_logger->LogWarning("CreateCommandQueue failed");
			return false;
		}

		for (std::uint32_t i = 0; i < 2; i++) {
			if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&commandAllocators[i])))) {
				F4R_Upscaling::g_logger->LogWarning("CreateCommandAllocator failed");
				return false;
			}

			if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, commandAllocators[i], nullptr, IID_PPV_ARGS(&commandLists[i])))) {
				F4R_Upscaling::g_logger->LogWarning("CreateCommandList failed");
				return false;
			}
			commandLists[i]->Close();
		}

		if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence)))) {
			F4R_Upscaling::g_logger->LogWarning("CreateFence failed");
			return false;
		}

		HANDLE sharedFenceHandle = nullptr;
		if (FAILED(device->CreateSharedHandle(fence, nullptr, GENERIC_ALL, nullptr, &sharedFenceHandle))) {
			F4R_Upscaling::g_logger->LogWarning("CreateSharedHandle(fence) failed");
			return false;
		}

		hr = device5->OpenSharedFence(sharedFenceHandle, IID_PPV_ARGS(&d3d11Fence));
		Platform::CloseNativeHandle(sharedFenceHandle);
		if (FAILED(hr)) {
			F4R_Upscaling::g_logger->LogWarning("OpenSharedFence failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
			return false;
		}

		if (!fenceEvent.Create()) {
			F4R_Upscaling::g_logger->LogWarning("CreateEvent failed");
			return false;
		}

		F4R_Upscaling::g_logger->LogInformation("XeSS: D3D12 interop initialized");
		return true;
	}

	bool XeSS::CreateContext(std::uint32_t a_width, std::uint32_t a_height, QualityMode a_qualityMode)
	{
		if (!device) {
			return false;
		}

		xess_result_t r = xessD3D12CreateContext(device, &context);
		if (r != XESS_RESULT_SUCCESS) {
			F4R_Upscaling::g_logger->LogError("xessD3D12CreateContext failed ({})", XeSSResultToString(r));
			context = nullptr;
			return false;
		}

		if (xessIsOptimalDriver && xessIsOptimalDriver(context) == XESS_RESULT_WARNING_OLD_DRIVER) {
			F4R_Upscaling::g_logger->LogWarning("Old driver detected: XeSS quality may degrade");
		}

		xess_quality_settings_t quality = XESS_QUALITY_SETTING_AA;
		if (a_qualityMode == QualityMode::Quality) {
			quality = XESS_QUALITY_SETTING_QUALITY;
		}
		else if (a_qualityMode == QualityMode::Balanced) {
			quality = XESS_QUALITY_SETTING_BALANCED;
		}
		else if (a_qualityMode == QualityMode::Performance) {
			quality = XESS_QUALITY_SETTING_PERFORMANCE;
		}

		xess_d3d12_init_params_t params{};
		params.outputResolution = { a_width, a_height };
		params.qualitySetting = quality;
		params.initFlags = XESS_INIT_FLAG_ENABLE_AUTOEXPOSURE;
		params.creationNodeMask = 0;
		params.visibleNodeMask = 0;
		params.pTempBufferHeap = nullptr;
		params.pTempTextureHeap = nullptr;
		params.pPipelineLibrary = nullptr;

		r = xessD3D12Init(context, &params);
		if (r != XESS_RESULT_SUCCESS) {
			F4R_Upscaling::g_logger->LogError("xessD3D12Init failed ({})", XeSSResultToString(r));
			xessDestroyContext(context);
			context = nullptr;
			return false;
		}

		if (xessSetJitterScale) {
			xessSetJitterScale(context, 1.0f, 1.0f);
		}

		F4R_Upscaling::g_logger->LogInformation("XeSS: feature ready");
		initialized = true;
		return true;
	}

	void XeSS::DestroyContext()
	{
		if (!context) {
			return;
		}

		if (commandQueue && fence && fenceEvent.IsValid() && fenceValue > 0) {
			if (SUCCEEDED(fence->SetEventOnCompletion(fenceValue, fenceEvent.Get())) &&
				SUCCEEDED(commandQueue->Signal(fence, fenceValue))) {
				fenceEvent.Wait();
				fenceValue++;
			}
		}

		xessDestroyContext(context);
		context = nullptr;
		initialized = false;
		velocityScaleX = 0.0f;
		velocityScaleY = 0.0f;
	}

	bool XeSS::CreateSharedTexture(
		SharedTexture2D* a_out,
		std::uint32_t a_width,
		std::uint32_t a_height,
		DXGI_FORMAT a_format,
		std::uint32_t a_bindFlags,
		DXGI_FORMAT a_srvFormat,
		DXGI_FORMAT a_uavFormat)
	{
		if (!a_out || !device11 || !device) {
			return false;
		}

		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = a_width;
		desc.Height = a_height;
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Format = a_format;
		desc.SampleDesc.Count = 1;
		desc.SampleDesc.Quality = 0;
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = a_bindFlags;
		desc.CPUAccessFlags = 0;
		desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;

		if (FAILED(device11->CreateTexture2D(&desc, nullptr, &a_out->resource))) {
			F4R_Upscaling::g_logger->LogError("CreateTexture2D(shared) failed fmt={} flags=0x{:x}", static_cast<int>(a_format), a_bindFlags);
			return false;
		}

		IDXGIResource1* dxgiResource = nullptr;
		if (SUCCEEDED(a_out->resource->QueryInterface(IID_PPV_ARGS(&dxgiResource)))) {
			HANDLE sharedHandle = nullptr;
			if (SUCCEEDED(dxgiResource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &sharedHandle))) {
				device->OpenSharedHandle(sharedHandle, IID_PPV_ARGS(&a_out->resource12));
				Platform::CloseNativeHandle(sharedHandle);
			}
			dxgiResource->Release();
		}

		if (!a_out->resource12) {
			F4R_Upscaling::g_logger->LogError("Failed to open shared handle for fmt={}", static_cast<int>(a_format));
			return false;
		}

		if (a_bindFlags & D3D11_BIND_SHADER_RESOURCE) {
			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
			srvDesc.Format = (a_srvFormat != DXGI_FORMAT_UNKNOWN) ? a_srvFormat : a_format;
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			srvDesc.Texture2D.MostDetailedMip = 0;
			srvDesc.Texture2D.MipLevels = 1;
			if (FAILED(device11->CreateShaderResourceView(a_out->resource, &srvDesc, &a_out->srv))) {
				F4R_Upscaling::g_logger->LogError("CreateShaderResourceView(shared) failed");
			}
		}

		if (a_bindFlags & D3D11_BIND_UNORDERED_ACCESS) {
			D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
			uavDesc.Format = (a_uavFormat != DXGI_FORMAT_UNKNOWN) ? a_uavFormat : a_format;
			uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
			uavDesc.Texture2D.MipSlice = 0;
			if (FAILED(device11->CreateUnorderedAccessView(a_out->resource, &uavDesc, &a_out->uav))) {
				F4R_Upscaling::g_logger->LogError("CreateUnorderedAccessView(shared) failed");
			}
		}
		return true;
	}

	bool XeSS::Execute(
		ID3D11Resource* a_color,
		ID3D11Resource* a_motionVectors,
		ID3D11Resource* a_depth,
		SharedTexture2D* a_output,
		float a_jitterX,
		float a_jitterY,
		std::uint32_t a_width,
		std::uint32_t a_height,
		std::uint32_t a_resetHistory)
	{
		if (!initialized || !a_color || !a_motionVectors || !a_output) {
			return false;
		}
		if (!a_output->resource12) {
			return false;
		}
		if (!device || !commandQueue || !context4 || !d3d11Fence || !fence) {
			return false;
		}
		if (!commandAllocators[0] || !commandAllocators[1] || !commandLists[0] || !commandLists[1]) {
			return false;
		}
		if (!xessD3D12Execute) {
			return false;
		}

		ID3D12Resource* colorResource = AcquireSharedInput(0, a_color);
		ID3D12Resource* motionResource = AcquireSharedInput(1, a_motionVectors);
		ID3D12Resource* depthResource = a_depth ? AcquireSharedInput(2, a_depth) : nullptr;
		if (!colorResource || !motionResource) {
			return false;
		}

		if (xessSetVelocityScale) {
			float wantX = static_cast<float>(a_width);
			float wantY = static_cast<float>(a_height);
			if (wantX != velocityScaleX || wantY != velocityScaleY) {
				xessSetVelocityScale(context, wantX, wantY);
				velocityScaleX = wantX;
				velocityScaleY = wantY;
			}
		}

		std::uint32_t idx = frameIndex;
		frameIndex ^= 1;

		if (fence && fenceEvent.IsValid() && fence->GetCompletedValue() < allocatorFenceValue[idx]) {
			fence->SetEventOnCompletion(allocatorFenceValue[idx], fenceEvent.Get());
			fenceEvent.Wait();
		}

		context4->Signal(d3d11Fence, fenceValue);
		commandQueue->Wait(fence, fenceValue);
		fenceValue++;

		ID3D12CommandAllocator* allocator = commandAllocators[idx];
		ID3D12GraphicsCommandList* list = commandLists[idx];
		allocator->Reset();
		list->Reset(allocator, nullptr);

		XeSSResourceBarrier(list, colorResource, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		XeSSResourceBarrier(list, motionResource, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		if (depthResource) {
			XeSSResourceBarrier(list, depthResource, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		}
		XeSSResourceBarrier(list, a_output->resource12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

		xess_d3d12_execute_params_t exec{};
		exec.pColorTexture = colorResource;
		exec.pVelocityTexture = motionResource;
		exec.pDepthTexture = depthResource;
		exec.pExposureScaleTexture = nullptr;
		exec.pResponsivePixelMaskTexture = nullptr;
		exec.pOutputTexture = a_output->resource12;
		exec.jitterOffsetX = -a_jitterX;
		exec.jitterOffsetY = -a_jitterY;
		exec.exposureScale = 1.0f;
		exec.resetHistory = a_resetHistory;
		exec.inputWidth = a_width;
		exec.inputHeight = a_height;
		exec.pDescriptorHeap = nullptr;
		exec.descriptorHeapOffset = 0;

		const xess_result_t result = xessD3D12Execute(context, list, &exec);
		if (result != XESS_RESULT_SUCCESS) {
			static bool executeLogged = false;
			if (!executeLogged) {
				executeLogged = true;
				F4R_Upscaling::g_logger->LogError("xessD3D12Execute failed ({})", XeSSResultToString(result));
			}
		}

		XeSSResourceBarrier(list, a_output->resource12, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
		if (depthResource) {
			XeSSResourceBarrier(list, depthResource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
		}
		XeSSResourceBarrier(list, motionResource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
		XeSSResourceBarrier(list, colorResource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);

		list->Close();

		std::array<ID3D12CommandList*, 1> lists = { list };
		commandQueue->ExecuteCommandLists(static_cast<UINT>(lists.size()), lists.data());

		commandQueue->Signal(fence, fenceValue);
		context4->Wait(d3d11Fence, fenceValue);
		allocatorFenceValue[idx] = fenceValue;
		fenceValue++;

		return result == XESS_RESULT_SUCCESS;
	}

	ID3D12Resource* XeSS::AcquireSharedInput(std::uint32_t a_slot, ID3D11Resource* a_source)
	{
		if (!a_source) {
			return nullptr;
		}
		auto& input = sharedInputs[a_slot];
		if (input.source == a_source && input.resource12) {
			return input.resource12;
		}
		SafeRelease(input.resource12);
		SafeRelease(input.source);

		IDXGIResource1* dxgiResource = nullptr;
		if (FAILED(a_source->QueryInterface(IID_PPV_ARGS(&dxgiResource))) || !dxgiResource) {
			static bool interfaceLogged = false;
			if (!interfaceLogged) {
				interfaceLogged = true;
				F4R_Upscaling::g_logger->LogWarning("XeSS: shared input is not a DXGI resource");
			}
			return nullptr;
		}

		HANDLE sharedHandle = nullptr;
		HRESULT hr = dxgiResource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &sharedHandle);
		dxgiResource->Release();
		if (FAILED(hr)) {
			static bool handleLogged = false;
			if (!handleLogged) {
				handleLogged = true;
				F4R_Upscaling::g_logger->LogWarning("XeSS: CreateSharedHandle(input) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
			}
			return nullptr;
		}

		hr = device->OpenSharedHandle(sharedHandle, IID_PPV_ARGS(&input.resource12));
		Platform::CloseNativeHandle(sharedHandle);
		if (FAILED(hr) || !input.resource12) {
			static bool openLogged = false;
			if (!openLogged) {
				openLogged = true;
				F4R_Upscaling::g_logger->LogWarning("XeSS: OpenSharedHandle(input) failed hr=0x{:x}", static_cast<std::uint32_t>(hr));
			}
			input.resource12 = nullptr;
			return nullptr;
		}

		a_source->AddRef();
		input.source = a_source;
		return input.resource12;
	}

	void XeSS::ReleaseSharedInputs()
	{
		for (auto& input : sharedInputs) {
			SafeRelease(input.resource12);
			SafeRelease(input.source);
		}
	}

	void XeSS::TeardownD3D12()
	{
		ReleaseSharedInputs();
		fenceEvent.Close();
		SafeRelease(d3d11Fence);
		SafeRelease(fence);
		for (std::uint32_t i = 0; i < 2; i++) {
			SafeRelease(commandLists[i]);
			SafeRelease(commandAllocators[i]);
		}
		SafeRelease(commandQueue);
		SafeRelease(device);
		SafeRelease(context4);
		SafeRelease(device5);
		device11 = nullptr;
		fenceValue = 0;
		frameIndex = 0;
		allocatorFenceValue[0] = 0;
		allocatorFenceValue[1] = 0;
	}
}
#endif

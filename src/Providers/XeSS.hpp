#pragma once

#include "Common.hpp"
#include "Platform.hpp"

#if F4R_HAS_XESS

#include <array>
#include <d3d11_4.h>
#include <d3d12.h>
#include <xess.h>
#include <xess_d3d12.h>

namespace F4R_Upscaling
{
	struct SharedTexture2D
	{
		ID3D11Texture2D* resource = nullptr;
		ID3D11ShaderResourceView* srv = nullptr;
		ID3D11UnorderedAccessView* uav = nullptr;
		ID3D12Resource* resource12 = nullptr;

		~SharedTexture2D()
		{
			SafeRelease(uav);
			SafeRelease(srv);
			SafeRelease(resource);
			SafeRelease(resource12);
		}
	};

	struct XeSS
	{
		using PFun_XeSSD3D12CreateContext = xess_result_t (*)(ID3D12Device*, xess_context_handle_t*);
		using PFun_XeSSD3D12Init = xess_result_t (*)(xess_context_handle_t, const xess_d3d12_init_params_t*);
		using PFun_XeSSD3D12Execute = xess_result_t (*)(xess_context_handle_t, ID3D12GraphicsCommandList*, const xess_d3d12_execute_params_t*);
		using PFun_XeSSDestroyContext = xess_result_t (*)(xess_context_handle_t);
		using PFun_XeSSSetJitterScale = xess_result_t (*)(xess_context_handle_t, float, float);
		using PFun_XeSSSetVelocityScale = xess_result_t (*)(xess_context_handle_t, float, float);
		using PFun_XeSSIsOptimalDriver = xess_result_t (*)(xess_context_handle_t);

		Platform::Library module;

		PFun_XeSSD3D12CreateContext XeSSD3D12CreateContext = nullptr;
		PFun_XeSSD3D12Init XeSSD3D12Init = nullptr;
		PFun_XeSSD3D12Execute XeSSD3D12Execute = nullptr;
		PFun_XeSSDestroyContext XeSSDestroyContext = nullptr;
		PFun_XeSSSetJitterScale XeSSSetJitterScale = nullptr;
		PFun_XeSSSetVelocityScale XeSSSetVelocityScale = nullptr;
		PFun_XeSSIsOptimalDriver XeSSIsOptimalDriver = nullptr;

		xess_context_handle_t context = nullptr;

		ID3D11Device* device11 = nullptr;
		ID3D11Device5* device5 = nullptr;
		ID3D11DeviceContext4* context4 = nullptr;

		ID3D12Device* device = nullptr;
		ID3D12CommandQueue* commandQueue = nullptr;
		std::array<ID3D12CommandAllocator*, 2> commandAllocators{ nullptr, nullptr };
		std::array<ID3D12GraphicsCommandList*, 2> commandLists{ nullptr, nullptr };
		ID3D12Fence* fence = nullptr;
		Platform::FenceEvent fenceEvent;
		ID3D11Fence* d3d11Fence = nullptr;

		UINT64 fenceValue = 0;
		UINT32 frameIndex = 0;
		std::array<UINT64, 2> allocatorFenceValue{ 0, 0 };

		bool loaded = false;
		bool initialized = false;
		bool failed = false;
		bool disabled = false;

		float velocityScaleX = 0.0f;
		float velocityScaleY = 0.0f;

		struct SharedInput
		{
			ID3D11Resource* source = nullptr;
			ID3D12Resource* resource12 = nullptr;

			~SharedInput()
			{
				SafeRelease(resource12);
				SafeRelease(source);
			}
		};

		std::array<SharedInput, 3> sharedInputs{};

		[[nodiscard]] static XeSS& GetSingleton();

		XeSS(const XeSS&) = delete;
		XeSS& operator=(const XeSS&) = delete;

		bool Load();
		bool CreateD3D12(ID3D11Device* a_device, ID3D11DeviceContext* a_context);
		bool CreateContext(std::uint32_t a_width, std::uint32_t a_height, QualityMode a_qualityMode);
		void DestroyContext();
		void TeardownD3D12();

		bool CreateSharedTexture(
			SharedTexture2D* a_out,
			std::uint32_t a_width,
			std::uint32_t a_height,
			DXGI_FORMAT a_format,
			std::uint32_t a_bindFlags,
			DXGI_FORMAT a_srvFormat = DXGI_FORMAT_UNKNOWN,
			DXGI_FORMAT a_uavFormat = DXGI_FORMAT_UNKNOWN);

		bool Execute(
			ID3D11Resource* a_color,
			ID3D11Resource* a_motionVectors,
			ID3D11Resource* a_depth,
			SharedTexture2D* a_output,
			float a_jitterX,
			float a_jitterY,
			std::uint32_t a_width,
			std::uint32_t a_height,
			std::uint32_t a_resetHistory);

	private:
		XeSS() = default;

		ID3D12Resource* AcquireSharedInput(std::uint32_t a_slot, ID3D11Resource* a_source);
		void ReleaseSharedInputs();
	};
}
#endif

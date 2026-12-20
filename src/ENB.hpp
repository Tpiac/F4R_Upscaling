#pragma once

#include <d3d11.h>

#include <cstddef>

extern bool g_enbLoaded;
extern bool g_enbExtractionFailed;
extern ID3D11Device* g_realDevice;
extern ID3D11DeviceContext* g_realContext;

void ExtractRealD3D11();

namespace F4R_Upscaling
{
	inline constexpr std::ptrdiff_t kENBDeviceOffset = 0x28;
	inline constexpr std::ptrdiff_t kENBContextOffset = 0x6C20;
}

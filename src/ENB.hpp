#pragma once

#include <d3d11.h>

extern bool g_enbLoaded;
extern bool g_enbExtractionFailed;
extern ID3D11Device* g_realDevice;
extern ID3D11DeviceContext* g_realContext;

void ExtractRealD3D11();

#include "ENB.hpp"
#include "PCH.hpp"

bool g_enbLoaded = false;
bool g_enbExtractionFailed = false;
ID3D11Device* g_realDevice = nullptr;
ID3D11DeviceContext* g_realContext = nullptr;

void ExtractRealD3D11()
{
	auto* rendererData = RE::BSGraphics::RendererData::GetSingleton();
	if (!rendererData) {
		return;
	}

	auto* wrappedDev = reinterpret_cast<ID3D11Device*>(rendererData->device);
	auto* wrappedCtx = reinterpret_cast<ID3D11DeviceContext*>(rendererData->context);
	if (!wrappedDev || !wrappedCtx) {
		return;
	}

	ID3D11Device* realDevice = nullptr;
	const HRESULT hr = wrappedDev->QueryInterface(__uuidof(ID3D11Device), reinterpret_cast<void**>(&realDevice));
	if (FAILED(hr) || !realDevice || realDevice == wrappedDev) {
		F4R_Upscaling::g_logger->LogWarning("ENB D3D11 proxy unwrap failed");
		if (realDevice) {
			realDevice->Release();
		}
		g_enbExtractionFailed = true;
		return;
	}

	ID3D11DeviceContext* realContext = nullptr;
	realDevice->GetImmediateContext(&realContext);
	if (!realContext) {
		F4R_Upscaling::g_logger->LogWarning("ENB D3D11 immediate context unavailable");
		realDevice->Release();
		g_enbExtractionFailed = true;
		return;
	}

	g_realDevice = realDevice;
	g_realContext = realContext;
}

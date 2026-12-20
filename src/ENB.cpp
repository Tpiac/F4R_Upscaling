#include "ENB.hpp"
#include "PCH.hpp"
#include "Platform.hpp"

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

	const F4R_Upscaling::Platform::ModuleHandle d3d11Module = F4R_Upscaling::Platform::ModuleByName(L"d3d11.dll");
	if (!d3d11Module) {
		return;
	}

	void* vtable = *reinterpret_cast<void**>(wrappedDev);
	if (F4R_Upscaling::Platform::ModuleFromAddress(vtable) != d3d11Module) {
		return;
	}

	constexpr std::ptrdiff_t devOffset = F4R_Upscaling::kENBDeviceOffset;
	constexpr std::ptrdiff_t ctxOffset = F4R_Upscaling::kENBContextOffset;

	g_realDevice = *reinterpret_cast<ID3D11Device**>(reinterpret_cast<std::uint8_t*>(wrappedDev) + devOffset);
	g_realContext = *reinterpret_cast<ID3D11DeviceContext**>(reinterpret_cast<std::uint8_t*>(wrappedCtx) + ctxOffset);

	if (g_realDevice && g_realContext && g_realDevice != wrappedDev) {
		g_realDevice->AddRef();
		g_realDevice->Release();
		g_realContext->AddRef();
		g_realContext->Release();
		F4R_Upscaling::g_logger->LogInformation("ENB D3D11 proxy bypassed (dev+0x{:X}, ctx+0x{:X})", devOffset, ctxOffset);
	}
	else {
		F4R_Upscaling::g_logger->LogWarning("ENB bypass failed: offsets may be wrong for this ENB version");
		g_realDevice = nullptr;
		g_realContext = nullptr;
		g_enbExtractionFailed = true;
	}
}

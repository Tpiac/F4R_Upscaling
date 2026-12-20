#include "PCH.hpp"
#include "Upscaling/Upscaling.hpp"

namespace F4R_Upscaling
{
	void Upscaling::RefreshSamplerCache(SamplerStates* a_states, float a_bias)
	{
		if (!a_states) {
			return;
		}

		for (std::uint32_t i = 0; i < kSamplerCount; i++) {
			if (originalSamplerStates[i] != a_states->a[i]) {
				if (originalSamplerStates[i]) {
					originalSamplerStates[i]->Release();
				}
				originalSamplerStates[i] = a_states->a[i];
				if (originalSamplerStates[i]) {
					originalSamplerStates[i]->AddRef();
				}
				samplerCacheValid = false;
			}
		}

		if (!samplerCacheValid || cachedSamplerBias != a_bias) {
			RebuildSamplerCache(a_bias);
		}
	}

	void Upscaling::RebuildSamplerCache(float a_bias)
	{
		auto* device = GetRenderer();

		for (std::uint32_t i = 0; i < kSamplerCount; i++) {
			if (biasedSamplerStates[i]) {
				biasedSamplerStates[i]->Release();
				biasedSamplerStates[i] = nullptr;
			}

			ID3D11SamplerState* src = originalSamplerStates[i];
			if (src && device) {
				D3D11_SAMPLER_DESC desc;
				src->GetDesc(&desc);
				if (desc.Filter == D3D11_FILTER_ANISOTROPIC) {
					desc.MipLODBias = a_bias;
					HRESULT hr = device->CreateSamplerState(&desc, &biasedSamplerStates[i]);
					if (FAILED(hr)) {
						biasedSamplerStates[i] = nullptr;
					}
				}
			}
		}

		cachedSamplerBias = a_bias;
		samplerCacheValid = true;
	}

	void Upscaling::OverrideSamplerStates()
	{
		if (!upsclEnabled || !samplerBiasActive) {
			return;
		}

		auto* samplerStates = GetGlobalSamplers();
		if (!samplerStates) {
			return;
		}

		for (std::uint32_t i = 0; i < kSamplerCount; i++) {
			if (biasedSamplerStates[i]) {
				samplerStates->a[i] = biasedSamplerStates[i];
			}
		}
	}

	void Upscaling::ResetSamplerStates()
	{
		if (!upsclEnabled || !samplerBiasActive) {
			return;
		}

		auto* samplerStates = GetGlobalSamplers();
		if (!samplerStates) {
			return;
		}

		for (std::uint32_t i = 0; i < kSamplerCount; i++) {
			samplerStates->a[i] = originalSamplerStates[i];
		}
	}
}

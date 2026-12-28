#pragma once

#include "Common.hpp"
#include "Platform.hpp"

#if F4R_HAS_STREAMLINE

namespace F4R_Upscaling
{
	struct Streamline
	{
		bool initialized = false;
		bool featureDLSS = false;
		bool featureReflex = false;
		bool nvidiaAdapter = false;

		Platform::Library interposer;

		sl::FrameToken* frameToken = nullptr;
		std::uint64_t frameTokenFrame = UINT64_MAX;
		sl::ViewportHandle viewport = sl::ViewportHandle(0);

		bool reflexOptionsValid = false;
		sl::ReflexMode reflexMode = sl::ReflexMode::eOff;
		std::uint32_t reflexFrameLimitUs = 0;
		std::uint32_t lastReflexFrame = UINT32_MAX;

		[[nodiscard]] static Streamline& GetSingleton();

		Streamline(const Streamline&) = delete;
		Streamline& operator=(const Streamline&) = delete;

		void LoadStreamlineInterposer();
		void Initialize();
		void ProbeDLSSSupport(IDXGIAdapter* a_adapter);
		void BindStreamlineFunctions();
		void InstallDeviceHook();

		bool AcquireFrameToken();
		void UpdateLatency();

		void UpdateConstants(float a_jitterX, float a_jitterY);

		bool Evaluate(
			ID3D11Resource* a_colorResource,
			ID3D11Resource* a_colorOutResource,
			ID3D11Resource* a_motionVectorsResource,
			ID3D11Resource* a_depthResource,
			ID3D11Resource* a_transparencyResource,
			ID3D11Resource* a_reactiveResource,
			float a_jitterX,
			float a_jitterY,
			std::uint32_t a_renderWidth,
			std::uint32_t a_renderHeight,
			QualityMode a_qualityMode);

	private:
		Streamline() = default;
	};
}
#endif

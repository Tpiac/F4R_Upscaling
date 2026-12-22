#include "Providers/UpscalingProvider.hpp"
#include "PCH.hpp"
#include "Upscaling/D3DResources.hpp"
#if F4R_HAS_DLSS
#include "Providers/Streamline.hpp"
#endif
#if F4R_HAS_FSR3
#include "Providers/FidelityFX.hpp"
#endif
#if F4R_HAS_XESS
#include "Providers/XeSS.hpp"
#endif

namespace F4R_Upscaling
{
	namespace
	{
#if F4R_HAS_DLSS || F4R_HAS_FSR3
		bool EnsureOutputTexture(std::unique_ptr<Texture2D>& a_output, ID3D11Device* a_device, const ProviderConfig& a_config, const char* a_tag)
		{
			if (!a_output) {
				a_output = detail::CreateProviderOutputTexture(
					a_device,
					a_config.chainWidth,
					a_config.chainHeight,
					a_config.chainFormat,
					a_config.chainTypedFormat,
					a_tag);
				if (!a_output) {
					return false;
				}
			}
			return true;
		}
#endif

		bool HasRequiredInputs(const ProviderInputs& a_inputs)
		{
			return a_inputs.color && a_inputs.motion && a_inputs.depth;
		}
	}

#if F4R_HAS_DLSS
	class DLSSUpscalingProvider : public IUpscalingProvider
	{
	public:
		DLSSUpscalingProvider() = default;
		~DLSSUpscalingProvider() override;

		DLSSUpscalingProvider(const DLSSUpscalingProvider&) = delete;
		DLSSUpscalingProvider& operator=(const DLSSUpscalingProvider&) = delete;

		bool EnsureResources(ID3D11Device* a_device, const ProviderConfig& a_config) override;
		bool Evaluate(const ProviderInputs& a_inputs, ProviderOutput& a_output) override;

	private:
		std::unique_ptr<Texture2D> outputTexture_;
	};

	DLSSUpscalingProvider::~DLSSUpscalingProvider() = default;

	bool DLSSUpscalingProvider::EnsureResources(ID3D11Device* a_device, const ProviderConfig& a_config)
	{
		return EnsureOutputTexture(outputTexture_, a_device, a_config, "DLSSOutputTexture");
	}

	bool DLSSUpscalingProvider::Evaluate(const ProviderInputs& a_inputs, ProviderOutput& a_output)
	{
		a_output = {};
		if (!outputTexture_ || !outputTexture_->resource || !outputTexture_->srv || !HasRequiredInputs(a_inputs)) {
			return false;
		}
		bool ok = Streamline::GetSingleton().Evaluate(
			a_inputs.color,
			outputTexture_->resource,
			a_inputs.motion,
			a_inputs.depth,
			a_inputs.transparency,
			a_inputs.reactiveHint,
			a_inputs.jitterX,
			a_inputs.jitterY,
			a_inputs.renderWidth,
			a_inputs.renderHeight,
			a_inputs.qualityMode);
		if (!ok) {
			return false;
		}
		a_output.resource = outputTexture_->resource;
		a_output.view = outputTexture_->srv;
		return true;
	}
#endif

#if F4R_HAS_FSR3
	class FSR3UpscalingProvider : public IUpscalingProvider
	{
	public:
		FSR3UpscalingProvider() = default;
		~FSR3UpscalingProvider() override;

		FSR3UpscalingProvider(const FSR3UpscalingProvider&) = delete;
		FSR3UpscalingProvider& operator=(const FSR3UpscalingProvider&) = delete;

		bool EnsureResources(ID3D11Device* a_device, const ProviderConfig& a_config) override;
		bool Evaluate(const ProviderInputs& a_inputs, ProviderOutput& a_output) override;

	private:
		std::unique_ptr<FidelityFX> fidelityFX_;
		std::unique_ptr<Texture2D> outputTexture_;
	};

	FSR3UpscalingProvider::~FSR3UpscalingProvider() = default;

	bool FSR3UpscalingProvider::EnsureResources(ID3D11Device* a_device, const ProviderConfig& a_config)
	{
		if (!EnsureOutputTexture(outputTexture_, a_device, a_config, "FSROutputTexture")) {
			return false;
		}
		if (!fidelityFX_) {
			fidelityFX_ = std::make_unique<FidelityFX>();
		}
		if (!fidelityFX_->CreateFSRResources(
				a_device,
				a_config.outputWidth,
				a_config.outputHeight,
				a_config.outputFormat)) {
			fidelityFX_.reset();
			return false;
		}
		return true;
	}

	bool FSR3UpscalingProvider::Evaluate(const ProviderInputs& a_inputs, ProviderOutput& a_output)
	{
		a_output = {};
		if (!fidelityFX_ || !outputTexture_ || !outputTexture_->resource || !outputTexture_->srv || !HasRequiredInputs(a_inputs)) {
			return false;
		}
		auto* res = fidelityFX_->Apply(
			static_cast<ID3D11Texture2D*>(a_inputs.color),
			outputTexture_->resource,
			a_inputs.depth,
			a_inputs.motion,
			a_inputs.jitterX,
			a_inputs.jitterY,
			a_inputs.renderWidth,
			a_inputs.renderHeight,
			a_inputs.sharpness,
			a_inputs.resetHistory);
		if (!res) {
			return false;
		}
		a_output.resource = res;
		a_output.view = outputTexture_->srv;
		return true;
	}
#endif

#if F4R_HAS_XESS
	class XeSSUpscalingProvider : public IUpscalingProvider
	{
	public:
		XeSSUpscalingProvider() = default;
		~XeSSUpscalingProvider() override;

		XeSSUpscalingProvider(const XeSSUpscalingProvider&) = delete;
		XeSSUpscalingProvider& operator=(const XeSSUpscalingProvider&) = delete;

		bool EnsureResources(ID3D11Device* a_device, const ProviderConfig& a_config) override;
		bool Evaluate(const ProviderInputs& a_inputs, ProviderOutput& a_output) override;

	private:
		std::unique_ptr<SharedTexture2D> outputTexture_;
	};

	XeSSUpscalingProvider::~XeSSUpscalingProvider() = default;

	bool XeSSUpscalingProvider::EnsureResources(ID3D11Device* a_device, const ProviderConfig& a_config)
	{
		auto& XeSS = F4R_Upscaling::XeSS::GetSingleton();
		if (XeSS.disabled) {
			return false;
		}
		if (!XeSS.loaded) {
			XeSS.Load();
		}
		if (!XeSS.loaded) {
			F4R_Upscaling::g_logger->LogWarning("XeSS disabled: {} fallback to Native", "libxess unavailable");
			return false;
		}
		if (!XeSS.device) {
			if (!XeSS.CreateD3D12(a_device, GetImmediateContext())) {
				F4R_Upscaling::g_logger->LogError("ProviderSession::Ensure: D3D12 interop failed");
				F4R_Upscaling::g_logger->LogWarning("XeSS disabled: {} fallback to Native", "D3D12 interop unavailable");
				return false;
			}
		}
		if (!outputTexture_) {
			DXGI_FORMAT uavFormat = ToUnormFormat(a_config.chainTypedFormat);
			outputTexture_ = std::make_unique<SharedTexture2D>();
			if (!XeSS.CreateSharedTexture(outputTexture_.get(), a_config.chainWidth, a_config.chainHeight, a_config.chainFormat, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, a_config.chainTypedFormat, uavFormat)) {
				F4R_Upscaling::g_logger->LogError("CreateSharedTexture(output) failed");
				outputTexture_.reset();
				F4R_Upscaling::g_logger->LogWarning("XeSS disabled: {} fallback to Native", "shared texture creation failed");
				return false;
			}
		}
		if (!XeSS.initialized) {
			if (!XeSS.CreateContext(a_config.outputWidth, a_config.outputHeight, a_config.quality)) {
				F4R_Upscaling::g_logger->LogWarning("XeSS disabled: {} fallback to Native", "context creation failed");
				return false;
			}
		}
		return true;
	}

	bool XeSSUpscalingProvider::Evaluate(const ProviderInputs& a_inputs, ProviderOutput& a_output)
	{
		a_output = {};
		if (!outputTexture_ || !outputTexture_->resource || !outputTexture_->srv || !HasRequiredInputs(a_inputs)) {
			return false;
		}
		bool ok = XeSS::GetSingleton().Execute(
			a_inputs.color,
			a_inputs.motion,
			a_inputs.depth,
			outputTexture_.get(),
			a_inputs.jitterX,
			a_inputs.jitterY,
			a_inputs.renderWidth,
			a_inputs.renderHeight,
			a_inputs.resetHistory ? 1u : 0u);
		if (!ok) {
			return false;
		}
		a_output.resource = static_cast<ID3D11Resource*>(outputTexture_->resource);
		a_output.view = outputTexture_->srv;
		return true;
	}
#endif

	std::unique_ptr<IUpscalingProvider> CreateUpscalingProvider(Method a_method)
	{
		(void)a_method;
#if F4R_HAS_DLSS
		if (a_method == Method::DLSS) {
			return std::make_unique<DLSSUpscalingProvider>();
		}
#endif
#if F4R_HAS_FSR3
		if (a_method == Method::FSR3) {
			return std::make_unique<FSR3UpscalingProvider>();
		}
#endif
#if F4R_HAS_XESS
		if (a_method == Method::XeSS) {
			return std::make_unique<XeSSUpscalingProvider>();
		}
#endif
		return nullptr;
	}
}

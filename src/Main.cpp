#include "Config.hpp"
#include "PCH.hpp"
#include "Platform.hpp"
#include "Upscaling/Upscaling.hpp"
#include "PreviousWorldFix.hpp"
#include "ENB.hpp"
#if F4R_HAS_STREAMLINE
#include "Providers/Streamline.hpp"
#endif
#if F4R_HAS_XESS
#include "Providers/XeSS.hpp"
#endif

#include <filesystem>
#include <format>
#include <iterator>

namespace
{
	class F4RFormatter final : public REX::Logging::IFormatter
	{
	public:
		void Format(const REX::Logging::Context& a_context, std::pmr::string& a_buffer) const override
		{
			std::format_to(std::back_inserter(a_buffer), "[{}] {}\n", a_context.GetName(), a_context.GetRawMessage());
		}
	};

	bool IsENBLoaded()
	{
		using ENBGetSDKVersionFunc = long (*)();

		for (const auto module : F4R_Upscaling::Platform::ProcessModules()) {
			const auto proc = F4R_Upscaling::Platform::ResolveExport<ENBGetSDKVersionFunc>(module, "ENBGetSDKVersion");
			if (proc) {
				const long version = proc();
				if ((version / 1000) % 10 == 1) {
					F4R_Upscaling::g_logger->LogInformation("ENB detected (SDK v{}.{})",
						version / 1000, version % 1000);
					F4R_Upscaling::g_logger->LogInformation("ENB forces Native mode");
					return true;
				}
			}
		}

		return false;
	}

#if F4R_HAS_XESS
	F4R_Upscaling::Method GetConfiguredMode()
	{
		if constexpr (F4R_Upscaling::kSoleBackend != F4R_Upscaling::Method::Off) {
			return F4R_Upscaling::kSoleBackend;
		}
		else {
			return static_cast<F4R_Upscaling::Method>(F4R_Upscaling::Config::GetSingleton().GetInt("Settings", "iMethod", static_cast<std::int32_t>(F4R_Upscaling::kDefaultMethod)));
		}
	}
#endif

	void LoadConfig()
	{
		auto& config = F4R_Upscaling::Config::GetSingleton();
		const std::filesystem::path iniPath = F4R_Upscaling::Platform::PluginINIPath();
		if (config.Load(iniPath)) {
			return;
		}

		config.WriteDefaults(iniPath);
		if (!config.Load(iniPath)) {
			F4R_Upscaling::g_logger->LogCritical("Could not load {}", iniPath.string());
		}
	}

	void OnF4SEMessage(const F4SE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->GetType()) {
			case F4SE::MessagingInterface::MessageType::PostLoad: {
				g_enbLoaded = IsENBLoaded();
				F4R_Upscaling::Upscaling::GetSingleton().LoadSettings();
				F4R_Upscaling::Upscaling::GetSingleton().Init();
				F4R_Upscaling::PreviousWorldFix::InstallHooks();
				break;
			}
			case F4SE::MessagingInterface::MessageType::PostLoadGame:
			case F4SE::MessagingInterface::MessageType::NewGame: {
				F4R_Upscaling::Upscaling::GetSingleton().RequestReset();
				break;
			}
			default:
				break;
		}
	}
}

F4SE_PLUGIN_LOAD(const F4SE::LoadInterface* a_f4se)
{
	std::unique_ptr<const REX::Logging::IFormatter> formatter = std::make_unique<F4RFormatter>();
	auto logger =
		std::make_shared<REX::Logging::Logger>(std::string(F4R_MODULE_NAME), REX::NotNull{ std::move(formatter) });
	F4R_Upscaling::g_logger = logger;

	logger->SetFlushLevel(REX::Logging::Level::Information);

	F4SE::SetupOptions setupOptions;
	setupOptions.logger = logger;
	setupOptions.logRotationCount = 0;
	setupOptions.logRotationByteSize = 0;
	setupOptions.useHooks = false;
	setupOptions.useTrampoline = true;
	setupOptions.trampolineSize = 1024;
	F4SE::Setup(REX::NotNull{ a_f4se }, std::move(setupOptions));

	LoadConfig();

	auto messaging = F4SE::GetMessagingInterface();
	messaging->RegisterListener(REX::NotNull{ &OnF4SEMessage });

#if F4R_HAS_STREAMLINE
	F4R_Upscaling::Streamline::GetSingleton().LoadStreamlineInterposer();
	F4R_Upscaling::Streamline::GetSingleton().InstallDeviceHook();
#endif

#if F4R_HAS_XESS
	if (GetConfiguredMode() == F4R_Upscaling::Method::XeSS) {
		F4R_Upscaling::XeSS::GetSingleton().Load();
	}
#endif

	return true;
}

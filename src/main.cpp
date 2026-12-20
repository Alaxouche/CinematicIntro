#include "Cinematic.h"
#include "Overlay.h"
#include "Settings.h"
#include "SkyPromptBridge.h"

namespace
{
	class MenuWatcher final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
	{
	public:
		static MenuWatcher* GetSingleton()
		{
			static MenuWatcher instance;
			return &instance;
		}

		RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
		{
			if (a_event && a_event->menuName == RE::LoadingMenu::MENU_NAME) {
				Cinematic::GetSingleton()->OnLoadingMenu(a_event->opening);
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	void OnMessage(SKSE::MessagingInterface::Message* a_message)
	{
		switch (a_message->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			if (auto* ui = RE::UI::GetSingleton()) {
				ui->AddEventSink<RE::MenuOpenCloseEvent>(MenuWatcher::GetSingleton());
			}
			logger::info("SkyPrompt {}", SkyPromptBridge::IsInstalled() ? "loaded" : "not loaded");
			break;
		case SKSE::MessagingInterface::kNewGame:
			Cinematic::GetSingleton()->OnNewGame();
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse, { .trampoline = true, .trampolineSize = 64 });

	logger::info("CinematicIntro v{}", SKSE::GetPluginVersion().string());

	auto& settings = Settings::Get();
	settings.Load();
	settings.Log();
	if (!settings.enabled) {
		logger::info("Disabled in the INI, nothing installed");
		return true;
	}

	// Both hooks go in now, before any kDataLoaded handler: SkyPrompt installs
	// its input hook on the same call at kDataLoaded and must wrap ours.
	Overlay::Install();
	InputHook::Install();

	auto* messaging = SKSE::GetMessagingInterface();
	if (!messaging || !messaging->RegisterListener(OnMessage)) {
		logger::critical("Could not register the SKSE message listener");
		return false;
	}
	return true;
}

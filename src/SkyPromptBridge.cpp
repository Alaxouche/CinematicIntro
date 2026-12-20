#include "SkyPromptBridge.h"

#include "Settings.h"

// The API header calls GetModuleHandle with a wide literal, which only builds
// with UNICODE defined. Point the macro at the wide function for this include.
#pragma push_macro("GetModuleHandle")
#undef GetModuleHandle
#define GetModuleHandle GetModuleHandleW
#include <SkyPrompt/API.hpp>
#pragma pop_macro("GetModuleHandle")

namespace
{
	constexpr SkyPromptAPI::EventID  kEventID = 1;
	constexpr SkyPromptAPI::ActionID kActionID = 1;

	class SkipSink final : public SkyPromptAPI::PromptSink
	{
	public:
		void Configure()
		{
			const auto& settings = Settings::Get();
			_text = settings.promptText;
			_keys = { {
				{ RE::INPUT_DEVICE::kKeyboard, settings.keyboardKey },
				{ RE::INPUT_DEVICE::kGamepad, settings.gamepadButton },
			} };
			_prompts[0] = SkyPromptAPI::Prompt(_text, kEventID, kActionID, SkyPromptAPI::kHold, 0, _keys);
		}

		// Called from SkyPrompt's draw hook.
		void ProcessEvent(SkyPromptAPI::PromptEvent a_event) const override
		{
			if (a_event.prompt.eventID != kEventID || a_event.prompt.actionID != kActionID) {
				return;
			}
			switch (a_event.type) {
			case SkyPromptAPI::kAccepted:
				accepted = true;
				queued = false;  // a completed hold removes the prompt
				break;
			case SkyPromptAPI::kDeclined:
			case SkyPromptAPI::kRemovedByMod:
			case SkyPromptAPI::kTimeout:
				queued = false;  // sent again on the next frame
				break;
			default:
				break;
			}
		}

		std::span<const SkyPromptAPI::Prompt> GetPrompts() const override { return _prompts; }

		mutable std::atomic_bool accepted{ false };
		mutable std::atomic_bool queued{ false };

	private:
		std::string                                                            _text;
		std::array<std::pair<RE::INPUT_DEVICE, SkyPromptAPI::ButtonID>, 2> _keys{};
		std::array<SkyPromptAPI::Prompt, 1>                                    _prompts{ SkyPromptAPI::Prompt() };
	};

	SkipSink               g_sink;
	SkyPromptAPI::ClientID g_client{ 0 };
	bool                   g_clientFailed{ false };
}

namespace SkyPromptBridge
{
	bool IsInstalled()
	{
		return ::GetModuleHandleW(L"SkyPrompt") != nullptr;
	}

	bool Show()
	{
		if (g_sink.queued) {
			return true;
		}
		if (g_clientFailed || !IsInstalled()) {
			return false;
		}

		if (g_client == 0) {
			g_client = SkyPromptAPI::RequestClientID();
			if (g_client == 0) {
				logger::warn("SkyPrompt refused a client ID (API {}.{}), using the built-in prompt", SkyPromptAPI::MAJOR, SkyPromptAPI::MINOR);
				g_clientFailed = true;
				return false;
			}
			const auto& theme = Settings::Get().skyPromptTheme;
			if (!theme.empty() && !SkyPromptAPI::RequestTheme(g_client, theme)) {
				logger::warn("SkyPrompt theme '{}' not found, SkyPrompt's default theme is used", theme);
			}
			g_sink.Configure();
			logger::info("SkyPrompt client {}", g_client);
		}

		if (!SkyPromptAPI::SendPrompt(&g_sink, g_client)) {
			// Also false when the prompt is still queued, so this alone is not
			// a failure; SkyPrompt reports a drop through ProcessEvent.
			return true;
		}
		g_sink.queued = true;
		return true;
	}

	void Hide()
	{
		if (g_client != 0 && g_sink.queued) {
			SkyPromptAPI::RemovePrompt(&g_sink, g_client);
		}
		g_sink.queued = false;
		g_sink.accepted = false;
	}

	bool ConsumeAccepted()
	{
		return g_sink.accepted.exchange(false);
	}
}

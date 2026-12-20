#include "Overlay.h"

#include "Cinematic.h"
#include "Settings.h"

#include <imgui_impl_dx11.h>

namespace
{
	ImGuiContext*        g_context{ nullptr };
	ImFont*              g_font{ nullptr };
	ID3D11Device*        g_device{ nullptr };
	ID3D11DeviceContext* g_deviceContext{ nullptr };
	bool                 g_initFailed{ false };

	// BSGraphics::Renderer::End calls a frame timer at +0x9 right before the
	// frame is presented. Everything the game draws, menus included, is in the
	// back buffer by then, and the call itself draws nothing.
	struct FrameEndHook
	{
		static void thunk(std::uint32_t a_timer)
		{
			// Draw first, then let the hooks installed before ours (SkyPrompt
			// among them) draw their prompts on top of the video.
			Cinematic::GetSingleton()->OnFrame();
			func(a_timer);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	// BSInputDeviceManager::PollInputDevices sends the frame's input event list
	// at +0x7B.
	struct InputDispatchHook
	{
		static void thunk(RE::BSTEventSource<RE::InputEvent*>* a_dispatcher, RE::InputEvent* const* a_events)
		{
			auto* cinematic = Cinematic::GetSingleton();
			if (!a_events || !cinematic->BlocksInput()) {
				func(a_dispatcher, a_events);
				return;
			}

			for (auto* event = *a_events; event; event = event->next) {
				cinematic->OnInput(event);
			}

			// Nothing reaches the game, menus or the console while the video
			// is up: no pause menu on Escape, no RaceMenu input underneath.
			constexpr RE::InputEvent* const empty[] = { nullptr };
			func(a_dispatcher, empty);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	std::filesystem::path ResolveFont()
	{
		const auto& setting = Settings::Get().font;
		if (!setting.empty()) {
			std::filesystem::path path(setting);
			if (path.is_relative()) {
				path = std::filesystem::current_path() / "Data" / path;
			}
			std::error_code ec;
			if (std::filesystem::is_regular_file(path, ec)) {
				return path;
			}
			logger::warn("Font {} not found", path.string());
		}

		// Shipped by Windows; Wine prefixes may not have it.
		wchar_t windows[MAX_PATH]{};
		if (::GetWindowsDirectoryW(windows, MAX_PATH)) {
			const auto path = std::filesystem::path(windows) / "Fonts" / "segoeui.ttf";
			std::error_code ec;
			if (std::filesystem::is_regular_file(path, ec)) {
				return path;
			}
		}
		return {};
	}
}

namespace Overlay
{
	void Install()
	{
		auto&                                    trampoline = SKSE::GetTrampoline();
		const REL::Relocation<std::uintptr_t> target{ REL::RelocationID(75461, 77246) };
		FrameEndHook::func = trampoline.write_call<5>(target.address() + 0x9, FrameEndHook::thunk);
		logger::info("Frame hook installed");
	}

	bool EnsureReady()
	{
		if (g_context) {
			return true;
		}
		if (g_initFailed) {
			return false;
		}

		auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
		if (!renderer) {
			return false;
		}
		auto& data = renderer->GetRuntimeData();
		g_device = reinterpret_cast<ID3D11Device*>(data.forwarder);
		g_deviceContext = reinterpret_cast<ID3D11DeviceContext*>(data.context);
		if (!g_device || !g_deviceContext) {
			return false;
		}

		IMGUI_CHECKVERSION();
		g_context = ImGui::CreateContext();
		ImGui::SetCurrentContext(g_context);

		auto& io = ImGui::GetIO();
		io.IniFilename = nullptr;
		io.LogFilename = nullptr;
		io.ConfigFlags |= ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange | ImGuiConfigFlags_NoKeyboard;

		if (!ImGui_ImplDX11_Init(g_device, g_deviceContext)) {
			logger::error("ImGui DX11 backend initialization failed");
			ImGui::DestroyContext(g_context);
			g_context = nullptr;
			g_initFailed = true;
			return false;
		}

		if (const auto fontPath = ResolveFont(); !fontPath.empty()) {
			g_font = io.Fonts->AddFontFromFileTTF(fontPath.string().c_str(), 32.0f);
			if (g_font) {
				logger::info("Prompt font: {}", fontPath.string());
			}
		}
		if (!g_font) {
			g_font = io.Fonts->AddFontDefault();
			logger::info("Prompt font: ImGui default");
		}

		logger::info("Overlay ready (ImGui {})", IMGUI_VERSION);
		return true;
	}

	void NewFrame(float a_deltaSeconds)
	{
		ImGui::SetCurrentContext(g_context);

		auto& io = ImGui::GetIO();
		io.DisplaySize = ScreenSize();
		io.DeltaTime = std::max(a_deltaSeconds, 1.0f / 10000.0f);

		ImGui_ImplDX11_NewFrame();
		ImGui::NewFrame();
	}

	void Render()
	{
		ImGui::Render();
		ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
	}

	ImFont* Font()
	{
		return g_font;
	}

	ImVec2 ScreenSize()
	{
		// The game's internal resolution, which is what the back buffer holds
		// at this point even when a resolution scaler is active.
		const auto size = RE::BSGraphics::Renderer::GetScreenSize();
		return { static_cast<float>(size.width), static_cast<float>(size.height) };
	}

	ID3D11Device* Device()
	{
		return g_device;
	}

	ID3D11DeviceContext* Context()
	{
		return g_deviceContext;
	}
}

namespace InputHook
{
	void Install()
	{
		auto&                                    trampoline = SKSE::GetTrampoline();
		const REL::Relocation<std::uintptr_t> target{ REL::RelocationID(67315, 68617) };
		InputDispatchHook::func = trampoline.write_call<5>(target.address() + 0x7B, InputDispatchHook::thunk);
		logger::info("Input hook installed");
	}
}

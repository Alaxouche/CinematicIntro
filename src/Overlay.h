#pragma once

#include <imgui.h>

// Owns this plugin's ImGui context and draws on top of the game's frame,
// after the UI (loading screen and menus included) and before other overlays
// that draw after the original call, such as SkyPrompt.
namespace Overlay
{
	// Hooks BSGraphics::Renderer::End. Call at plugin load.
	void Install();

	// Creates the ImGui context and the DX11 backend on first use. Main thread.
	bool EnsureReady();

	void NewFrame(float a_deltaSeconds);
	void Render();

	[[nodiscard]] ImFont* Font();
	[[nodiscard]] ImVec2  ScreenSize();
	[[nodiscard]] ID3D11Device*        Device();
	[[nodiscard]] ID3D11DeviceContext* Context();
}

// Filters the game's input event list while the cinematic owns the screen.
namespace InputHook
{
	// Must be installed before SkyPrompt installs its own hook on the same
	// call (SkyPrompt does it at kDataLoaded). SkyPrompt's hook then runs first
	// and sees the skip key, and ours drops what is left.
	void Install();
}

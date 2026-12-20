#pragma once

// Optional SkyPrompt integration. SkyPrompt's API resolves its exports at
// runtime, so this plugin loads and works without SkyPrompt installed.
//
// SkyPrompt stops drawing while the loading screen is open (it hooks
// LoadingMenu and pauses its renderer until the menu hides), so its prompt can
// only be shown once the world has loaded.
namespace SkyPromptBridge
{
	[[nodiscard]] bool IsInstalled();

	// Queues the hold-to-skip prompt. Safe to call every frame: it only sends
	// again when SkyPrompt dropped the prompt. Returns false when SkyPrompt
	// refused the client or the prompt.
	bool Show();
	void Hide();

	// True once after the player completed the hold.
	[[nodiscard]] bool ConsumeAccepted();
}

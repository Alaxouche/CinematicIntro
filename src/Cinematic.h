#pragma once

#include "VideoPlayer.h"

struct ImDrawList;

// Drives one cinematic from "New Game" to the moment control returns to the
// game.
//
// Timeline:
//   1. SKSE's kNewGame message arms a start; the next rendered frame opens the
//      video and a black cover fades in over the main menu / loading screen.
//   2. The video plays on top of the loading screen. All game input is
//      swallowed.
//   3. When the loading screen closes and the player is loaded, the game is
//      held paused (scripts that wait, such as alternate-start RaceMenu
//      triggers, wait with it) and the skip prompt appears.
//   4. On skip or at the end of the video the picture dips to black, the game
//      is released and the cover fades out onto whatever is underneath:
//      RaceMenu, the start room, or the loading screen if it is still up.
class Cinematic
{
public:
	static Cinematic* GetSingleton();

	// SKSE kNewGame. Any thread.
	void OnNewGame();
	// Loading Menu open / close. Main thread.
	void OnLoadingMenu(bool a_opening);
	// Once per rendered frame, from the frame-end hook.
	void OnFrame();
	// Input hook, for each event while BlocksInput() is true.
	void OnInput(const RE::InputEvent* a_event);

	[[nodiscard]] bool BlocksInput() const noexcept { return _armed.load() || _active.load(); }

private:
	enum class State
	{
		kIdle,
		kPlaying,
		kEnding,
	};

	Cinematic() = default;

	bool Start();
	void BeginEnding(std::string_view a_reason);
	void Finish();
	void UpdateWorldState();
	void OnWorldReady();
	void HoldGame();
	void ReleaseGame();
	void UpdateSkip(float a_dt);
	void DrawVideo(ImDrawList* a_list, float a_alpha) const;
	void DrawPrompt(ImDrawList* a_list, float a_dt);
	[[nodiscard]] bool  CanSkip() const;
	[[nodiscard]] float BaseVolume() const;

	VideoPlayer _player;
	State       _state{ State::kIdle };

	// Shared with the input hook and the SKSE / menu callbacks.
	std::atomic_bool          _armed{ false };
	std::atomic_bool          _active{ false };
	std::atomic_bool          _loadingOpen{ false };
	std::atomic_bool          _sawLoading{ false };
	std::atomic_bool          _skipHeld{ false };
	std::atomic_bool          _gamepadLast{ false };
	std::atomic<std::int64_t> _lastInputTicks{ 0 };

	std::chrono::steady_clock::time_point _lastFrame{};
	float                                 _time{ 0.0f };       // since start
	float                                 _endTime{ 0.0f };    // since the ending began
	float                                 _cover{ 0.0f };      // black backdrop opacity
	float                                 _videoAlpha{ 0.0f };
	float                                 _holdProgress{ 0.0f };
	float                                 _promptAlpha{ 0.0f };
	float                                 _baseVolume{ 1.0f };
	bool                                  _everHadFrame{ false };
	bool                                  _worldReady{ false };
	bool                                  _gameHeld{ false };
	bool                                  _skyPromptActive{ false };
};

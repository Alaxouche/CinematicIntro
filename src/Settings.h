#pragma once

// How the video is fitted to the screen.
enum class ScaleMode : int
{
	kFit = 0,      // whole frame visible, black bars where the ratio differs
	kFill = 1,     // screen fully covered, edges of the frame cropped
	kStretch = 2,  // frame stretched to the screen, ratio ignored
};

// When the built-in skip prompt is drawn.
enum class PromptMode : int
{
	kAlways = 0,   // visible as soon as skipping is allowed
	kOnInput = 1,  // appears on any key or button press, fades after a delay
};

struct Settings
{
	// [General]
	bool        enabled{ true };
	std::string video{ "Video\\CinematicIntro" };  // file or folder, relative to Data
	float       volume{ 1.0f };
	bool        followGameVolume{ true };
	ScaleMode   scaleMode{ ScaleMode::kFit };
	float       fadeInSeconds{ 0.75f };
	float       fadeOutSeconds{ 1.0f };
	bool        holdGameUntilDone{ true };

	// [Skip]
	bool          allowSkip{ true };
	bool          skipOnlyAfterLoad{ true };
	std::uint32_t keyboardKey{ 0x39 };      // DirectInput scan code, 0x39 = Space
	std::uint32_t gamepadButton{ 0x1000 };  // XInput mask, 0x1000 = A
	float         holdSeconds{ 1.0f };

	// [Prompt]
	bool        useSkyPrompt{ false };
	std::string skyPromptTheme{ "cinematic_intro_skip" };
	std::string promptText{ "Hold to skip" };
	std::string keyboardLabel{ "SPACE" };
	std::string gamepadLabel{ "A" };
	PromptMode  promptMode{ PromptMode::kAlways };
	float       promptHideDelay{ 4.0f };
	float       promptScale{ 1.0f };
	std::string font{ "Interface\\CinematicIntro\\Jost-Medium.ttf" };

	static Settings& Get();

	// Reads Data\SKSE\Plugins\CinematicIntro.ini, then every .ini in
	// Data\SKSE\Plugins\CinematicIntro\ in name order. Later files override
	// earlier ones key by key, so an installer option can ship a small
	// override file instead of a whole copy of the main INI.
	void Load();

	void Log() const;
};

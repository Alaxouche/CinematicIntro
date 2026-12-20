#include "Cinematic.h"

#include "Overlay.h"
#include "Settings.h"
#include "SkyPromptBridge.h"

namespace
{
	using Clock = std::chrono::steady_clock;

	constexpr float kCoverFadeInMax = 0.35f;  // black backdrop, before the video fades in
	constexpr float kNoFrameTimeout = 10.0f;  // give up when no frame ever decodes
	constexpr float kNoLoadingTimeout = 6.0f; // world ready without any loading screen seen

	int ToByte(float a_value)
	{
		return static_cast<int>(std::clamp(a_value, 0.0f, 1.0f) * 255.0f + 0.5f);
	}

	ImU32 Rgba(int a_r, int a_g, int a_b, float a_alpha)
	{
		return IM_COL32(a_r, a_g, a_b, ToByte(a_alpha));
	}

	std::size_t CodepointCount(std::string_view a_text)
	{
		return static_cast<std::size_t>(std::ranges::count_if(a_text, [](unsigned char c) { return (c & 0xC0) != 0x80; }));
	}

	std::optional<std::filesystem::path> PickVideo()
	{
		static constexpr std::array extensions{ ".mp4"sv, ".m4v"sv, ".mov"sv, ".wmv"sv, ".avi"sv, ".mkv"sv, ".webm"sv };

		std::filesystem::path path(Settings::Get().video);
		if (path.is_relative()) {
			path = std::filesystem::current_path() / "Data" / path;
		}

		std::error_code ec;
		if (std::filesystem::is_regular_file(path, ec)) {
			return path;
		}
		if (!std::filesystem::is_directory(path, ec)) {
			logger::warn("Video {} not found", path.string());
			return std::nullopt;
		}

		// A folder: one of its videos at random, so a set of intros can rotate.
		std::vector<std::filesystem::path> candidates;
		for (const auto& entry : std::filesystem::directory_iterator(path, ec)) {
			if (!entry.is_regular_file(ec)) {
				continue;
			}
			auto ext = entry.path().extension().string();
			std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (std::ranges::find(extensions, ext) != extensions.end()) {
				candidates.push_back(entry.path());
			}
		}
		if (candidates.empty()) {
			logger::warn("No video file in {}", path.string());
			return std::nullopt;
		}

		std::ranges::sort(candidates);
		std::random_device                         seed;
		std::uniform_int_distribution<std::size_t> pick(0, candidates.size() - 1);
		return candidates[pick(seed)];
	}

	float GameMasterVolume()
	{
		if (auto* prefs = RE::INIPrefSettingCollection::GetSingleton()) {
			if (auto* setting = prefs->GetSetting("fAudioMasterVolume:AudioMenu")) {
				return std::clamp(setting->GetFloat(), 0.0f, 1.0f);
			}
		}
		return 1.0f;
	}

	std::int64_t NowTicks()
	{
		return Clock::now().time_since_epoch().count();
	}
}

Cinematic* Cinematic::GetSingleton()
{
	static Cinematic instance;
	return &instance;
}

void Cinematic::OnNewGame()
{
	if (!Settings::Get().enabled || _armed || _active) {
		return;
	}

	// The loading screen may already be up when SKSE sends kNewGame; the next
	// frame folds _loadingOpen into _sawLoading.
	_sawLoading = false;
	_armed = true;
	logger::info("New game: cinematic armed (thread {})", ::GetCurrentThreadId());
}

void Cinematic::OnLoadingMenu(bool a_opening)
{
	_loadingOpen = a_opening;
	if (a_opening) {
		_sawLoading = true;
	}
	if (_active) {
		logger::info("Loading Menu {} at {:.2f}s", a_opening ? "opened" : "closed", _time);
	}
}

void Cinematic::OnInput(const RE::InputEvent* a_event)
{
	_lastInputTicks = NowTicks();

	const auto* button = a_event->AsButtonEvent();
	if (!button) {
		return;
	}

	const auto& settings = Settings::Get();
	const auto  device = a_event->GetDevice();
	const auto  id = button->GetIDCode();

	if (device == RE::INPUT_DEVICE::kGamepad) {
		_gamepadLast = true;
	} else if (device == RE::INPUT_DEVICE::kKeyboard || device == RE::INPUT_DEVICE::kMouse) {
		_gamepadLast = false;
	}

	const bool isSkipKey =
		(device == RE::INPUT_DEVICE::kKeyboard && id == settings.keyboardKey) ||
		(device == RE::INPUT_DEVICE::kGamepad && id == settings.gamepadButton);
	if (isSkipKey) {
		_skipHeld = button->IsPressed();
	}
}

void Cinematic::OnFrame()
{
	const auto now = Clock::now();
	float      dt = _lastFrame == Clock::time_point{} ? 0.0f : std::chrono::duration<float>(now - _lastFrame).count();
	_lastFrame = now;
	// A loading hitch must not finish a fade in one frame.
	dt = std::clamp(dt, 0.0f, 0.1f);

	if (_state == State::kIdle) {
		if (!_armed.exchange(false)) {
			return;
		}
		if (!Start()) {
			return;
		}
		dt = 0.0f;
	}

	const auto& settings = Settings::Get();
	_time += dt;
	UpdateWorldState();

	if (_state == State::kPlaying) {
		if (_player.HasFailed()) {
			BeginEnding("playback error");
		} else if (_player.HasEnded()) {
			BeginEnding("end of video");
		} else if (!_everHadFrame && _time > kNoFrameTimeout) {
			BeginEnding("no video frame decoded");
		}
	}
	if (_state == State::kPlaying) {
		UpdateSkip(dt);
	}

	if (_state == State::kPlaying) {
		const float coverIn = std::min(kCoverFadeInMax, settings.fadeInSeconds);
		_cover = coverIn > 0.0f ? std::min(1.0f, _cover + dt / coverIn) : 1.0f;
		if (_everHadFrame) {
			_videoAlpha = settings.fadeInSeconds > 0.0f ? std::min(1.0f, _videoAlpha + dt / settings.fadeInSeconds) : 1.0f;
		}
	} else if (_state == State::kEnding) {
		// Dip to black, then reveal the game.
		_endTime += dt;
		const float videoOut = settings.fadeOutSeconds * 0.6f;
		const float coverOut = settings.fadeOutSeconds * 0.4f;
		if (_videoAlpha > 0.0f) {
			_videoAlpha = videoOut > 0.0f ? std::max(0.0f, _videoAlpha - dt / videoOut) : 0.0f;
		} else {
			ReleaseGame();
			_cover = coverOut > 0.0f ? std::max(0.0f, _cover - dt / coverOut) : 0.0f;
		}
		_player.SetVolume(_baseVolume * _videoAlpha);
	}

	if (!Overlay::EnsureReady()) {
		logger::error("Overlay unavailable, cinematic cancelled");
		Finish();
		return;
	}

	_player.BeginFrame();
	if (_player.HasFrame()) {
		_everHadFrame = true;
	}

	Overlay::NewFrame(dt);
	{
		auto* background = ImGui::GetBackgroundDrawList();
		background->AddRectFilled({ 0.0f, 0.0f }, Overlay::ScreenSize(), Rgba(0, 0, 0, _cover));
		if (_player.HasFrame() && _videoAlpha > 0.0f) {
			DrawVideo(background, _videoAlpha);
		}
		DrawPrompt(ImGui::GetForegroundDrawList(), dt);
	}
	Overlay::Render();
	_player.EndFrame();

	if (_state == State::kEnding && _videoAlpha <= 0.0f && _cover <= 0.0f) {
		Finish();
	}
}

bool Cinematic::Start()
{
	const auto file = PickVideo();
	if (!file) {
		return false;
	}
	if (!Overlay::EnsureReady()) {
		logger::error("Overlay unavailable, cinematic skipped");
		return false;
	}

	_baseVolume = BaseVolume();
	if (!_player.Open(*file, Overlay::Device(), Overlay::Context(), _baseVolume)) {
		return false;
	}

	_time = 0.0f;
	_endTime = 0.0f;
	_cover = 0.0f;
	_videoAlpha = 0.0f;
	_holdProgress = 0.0f;
	_promptAlpha = 0.0f;
	_everHadFrame = false;
	_worldReady = false;
	_gameHeld = false;
	_skyPromptActive = false;
	_skipHeld = false;
	_lastInputTicks = 0;

	_state = State::kPlaying;
	_active = true;
	logger::info("Cinematic started (render thread {}, volume {:.2f})", ::GetCurrentThreadId(), _baseVolume);
	return true;
}

void Cinematic::BeginEnding(std::string_view a_reason)
{
	if (_state != State::kPlaying) {
		return;
	}
	logger::info("Ending at {:.2f}s: {}", _time, a_reason);
	_state = State::kEnding;
	_endTime = 0.0f;
	SkyPromptBridge::Hide();
}

void Cinematic::Finish()
{
	SkyPromptBridge::Hide();
	_player.Close();
	ReleaseGame();
	_state = State::kIdle;
	_skipHeld = false;
	_active = false;
	logger::info("Cinematic finished after {:.2f}s", _time);
}

void Cinematic::UpdateWorldState()
{
	if (_loadingOpen) {
		_sawLoading = true;
	}
	if (_worldReady) {
		return;
	}

	auto*      player = RE::PlayerCharacter::GetSingleton();
	const bool playerReady = player && player->Is3DLoaded();
	if (!playerReady || _loadingOpen) {
		return;
	}
	if (_sawLoading || _time > kNoLoadingTimeout) {
		_worldReady = true;
		OnWorldReady();
	}
}

void Cinematic::OnWorldReady()
{
	logger::info("World ready at {:.2f}s{}", _time, _sawLoading ? "" : " (no loading screen seen)");
	if (_state != State::kPlaying) {
		return;
	}

	const auto& settings = Settings::Get();
	if (settings.holdGameUntilDone) {
		HoldGame();
	}
	if (settings.useSkyPrompt && settings.allowSkip) {
		_skyPromptActive = SkyPromptBridge::IsInstalled();
		if (!_skyPromptActive) {
			logger::warn("bUseSkyPrompt is on but SkyPrompt is not loaded, using the built-in prompt");
		}
	}
}

void Cinematic::HoldGame()
{
	auto* ui = RE::UI::GetSingleton();
	if (!ui || _gameHeld) {
		return;
	}
	// Same counter a pausing menu bumps; the game stays paused while it is
	// non-zero, whatever menus open and close on top.
	++ui->numPausesGame;
	_gameHeld = true;
	logger::info("Game held (pause count {})", ui->numPausesGame);
}

void Cinematic::ReleaseGame()
{
	if (!_gameHeld) {
		return;
	}
	_gameHeld = false;
	auto* ui = RE::UI::GetSingleton();
	if (ui && ui->numPausesGame > 0) {
		--ui->numPausesGame;
		logger::info("Game released (pause count {})", ui->numPausesGame);
	}
}

bool Cinematic::CanSkip() const
{
	const auto& settings = Settings::Get();
	return settings.allowSkip && _state == State::kPlaying && (_worldReady || !settings.skipOnlyAfterLoad);
}

void Cinematic::UpdateSkip(float a_dt)
{
	if (!CanSkip()) {
		_holdProgress = 0.0f;
		return;
	}

	if (_skyPromptActive && _worldReady) {
		if (SkyPromptBridge::Show()) {
			if (SkyPromptBridge::ConsumeAccepted()) {
				BeginEnding("skipped (SkyPrompt)");
			}
			return;
		}
		_skyPromptActive = false;
	}

	const float hold = Settings::Get().holdSeconds;
	if (_skipHeld) {
		_holdProgress = std::min(1.0f, _holdProgress + a_dt / hold);
	} else {
		_holdProgress = std::max(0.0f, _holdProgress - a_dt * 3.0f / hold);
	}
	if (_holdProgress >= 1.0f) {
		BeginEnding("skipped");
	}
}

void Cinematic::DrawVideo(ImDrawList* a_list, float a_alpha) const
{
	const auto  screen = Overlay::ScreenSize();
	const float videoW = static_cast<float>(_player.Width());
	const float videoH = static_cast<float>(_player.Height());
	if (videoW <= 0.0f || videoH <= 0.0f) {
		return;
	}

	const float scaleX = screen.x / videoW;
	const float scaleY = screen.y / videoH;
	float       width = screen.x;
	float       height = screen.y;
	switch (Settings::Get().scaleMode) {
	case ScaleMode::kFit:
		width = videoW * std::min(scaleX, scaleY);
		height = videoH * std::min(scaleX, scaleY);
		break;
	case ScaleMode::kFill:
		width = videoW * std::max(scaleX, scaleY);
		height = videoH * std::max(scaleX, scaleY);
		break;
	case ScaleMode::kStretch:
		break;
	}

	const ImVec2 min{ (screen.x - width) * 0.5f, (screen.y - height) * 0.5f };
	const ImVec2 max{ min.x + width, min.y + height };
	const auto   texture = static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(_player.GetFrame()));
	a_list->AddImage(texture, min, max, { 0.0f, 0.0f }, { 1.0f, 1.0f }, Rgba(255, 255, 255, a_alpha));
}

void Cinematic::DrawPrompt(ImDrawList* a_list, float a_dt)
{
	const auto& settings = Settings::Get();

	// SkyPrompt draws its own once the world is up.
	const bool builtIn = CanSkip() && !(_skyPromptActive && _worldReady);
	float      target = 0.0f;
	if (builtIn) {
		if (settings.promptMode == PromptMode::kAlways || _skipHeld) {
			target = 1.0f;
		} else if (const auto last = _lastInputTicks.load(); last != 0) {
			const auto since = std::chrono::duration<float>(Clock::duration(NowTicks() - last)).count();
			target = since < settings.promptHideDelay ? 1.0f : 0.0f;
		}
	}
	constexpr float fadeRate = 5.0f;
	_promptAlpha = target > _promptAlpha ? std::min(target, _promptAlpha + a_dt * fadeRate) : std::max(target, _promptAlpha - a_dt * fadeRate);
	// Never draw over the final reveal.
	const float alpha = _promptAlpha * std::min(_cover, 1.0f);
	if (alpha <= 0.001f) {
		return;
	}

	auto* font = Overlay::Font();
	if (!font) {
		return;
	}

	const auto  screen = Overlay::ScreenSize();
	const float s = (screen.y / 1080.0f) * settings.promptScale;
	const float textSize = 20.0f * s;
	const float labelSize = 14.0f * s;
	const float margin = 28.0f * s;
	const float gap = 10.0f * s;
	const float capHeight = 32.0f * s;

	const auto& text = settings.promptText;
	const auto& label = _gamepadLast ? settings.gamepadLabel : settings.keyboardLabel;
	const auto  textDim = font->CalcTextSizeA(textSize, FLT_MAX, 0.0f, text.c_str());
	const auto  labelDim = font->CalcTextSizeA(labelSize, FLT_MAX, 0.0f, label.c_str());

	const bool  round = CodepointCount(label) <= 2;
	const float capWidth = round ? capHeight : std::max(capHeight, labelDim.x + 22.0f * s);

	const float  right = screen.x - margin;
	const float  centerY = screen.y - margin - capHeight * 0.5f;
	const ImVec2 textPos{ right - textDim.x, centerY - textDim.y * 0.5f };
	const ImVec2 capMin{ textPos.x - gap - capWidth, centerY - capHeight * 0.5f };
	const ImVec2 capMax{ capMin.x + capWidth, capMin.y + capHeight };
	const ImVec2 capCenter{ (capMin.x + capMax.x) * 0.5f, centerY };

	const float progress = _holdProgress;
	if (round) {
		const float radius = capHeight * 0.5f;
		a_list->AddCircleFilled(capCenter, radius, Rgba(0, 0, 0, 0.45f * alpha), 48);
		a_list->AddCircle(capCenter, radius, Rgba(255, 255, 255, 0.35f * alpha), 48, 2.0f * s);
		if (progress > 0.0f) {
			constexpr float pi = 3.14159265f;
			a_list->PathArcTo(capCenter, radius, -pi * 0.5f, -pi * 0.5f + 2.0f * pi * progress, 64);
			a_list->PathStroke(Rgba(255, 255, 255, alpha), 3.0f * s);
		}
	} else {
		const float rounding = 6.0f * s;
		a_list->AddRectFilled(capMin, capMax, Rgba(0, 0, 0, 0.45f * alpha), rounding);
		if (progress > 0.0f) {
			a_list->AddRectFilled(capMin, { capMin.x + capWidth * progress, capMax.y }, Rgba(255, 255, 255, 0.28f * alpha), rounding);
		}
		a_list->AddRect(capMin, capMax, Rgba(255, 255, 255, 0.85f * alpha), rounding, 2.0f * s);
	}

	const ImVec2 labelPos{ capCenter.x - labelDim.x * 0.5f, centerY - labelDim.y * 0.5f };
	a_list->AddText(font, labelSize, labelPos, Rgba(255, 255, 255, alpha), label.c_str());

	const float shadow = std::max(1.0f, 1.5f * s);
	a_list->AddText(font, textSize, { textPos.x + shadow, textPos.y + shadow }, Rgba(0, 0, 0, 0.6f * alpha), text.c_str());
	a_list->AddText(font, textSize, textPos, Rgba(255, 255, 255, 0.92f * alpha), text.c_str());
}

float Cinematic::BaseVolume() const
{
	const auto& settings = Settings::Get();
	return settings.volume * (settings.followGameVolume ? GameMasterVolume() : 1.0f);
}

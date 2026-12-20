#include "Settings.h"

namespace
{
	std::string Trim(std::string_view a_text)
	{
		const auto first = a_text.find_first_not_of(" \t\r\n");
		if (first == std::string_view::npos) {
			return {};
		}
		const auto last = a_text.find_last_not_of(" \t\r\n");
		return std::string(a_text.substr(first, last - first + 1));
	}

	std::string Lower(std::string a_text)
	{
		std::ranges::transform(a_text, a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return a_text;
	}

	// Minimal INI reader. The Win32 profile API reads files in the ANSI code
	// page, which breaks accented prompt text saved as UTF-8; this one keeps
	// the bytes as they are.
	class IniFile
	{
	public:
		bool Read(const std::filesystem::path& a_path)
		{
			std::ifstream file(a_path, std::ios::binary);
			if (!file) {
				return false;
			}

			std::string line;
			std::string section;
			bool        firstLine = true;
			while (std::getline(file, line)) {
				if (firstLine) {
					firstLine = false;
					if (line.starts_with("\xEF\xBB\xBF")) {
						line.erase(0, 3);
					}
				}

				auto text = Trim(line);
				if (text.empty() || text.front() == ';' || text.front() == '#') {
					continue;
				}
				if (text.front() == '[') {
					const auto end = text.find(']');
					section = Lower(Trim(std::string_view(text).substr(1, end == std::string::npos ? std::string::npos : end - 1)));
					continue;
				}

				const auto eq = text.find('=');
				if (eq == std::string::npos) {
					continue;
				}

				auto key = Lower(Trim(std::string_view(text).substr(0, eq)));
				auto value = Trim(std::string_view(text).substr(eq + 1));

				// Trailing comments only when separated by whitespace, so a
				// prompt text such as "Skip ; now" is not cut by accident.
				for (const auto marker : { " ;"sv, "\t;"sv, " #"sv, "\t#"sv }) {
					if (const auto pos = value.find(marker); pos != std::string::npos) {
						value = Trim(std::string_view(value).substr(0, pos));
					}
				}
				if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
					value = value.substr(1, value.size() - 2);
				}

				_values[section + "|" + key] = value;
			}
			return true;
		}

		[[nodiscard]] const std::string* Find(std::string_view a_section, std::string_view a_key) const
		{
			const auto it = _values.find(Lower(std::string(a_section)) + "|" + Lower(std::string(a_key)));
			return it != _values.end() ? &it->second : nullptr;
		}

		void Get(std::string_view a_section, std::string_view a_key, bool& a_out) const
		{
			if (const auto* v = Find(a_section, a_key)) {
				const auto value = Lower(*v);
				a_out = value == "1" || value == "true" || value == "yes" || value == "on";
			}
		}

		void Get(std::string_view a_section, std::string_view a_key, float& a_out) const
		{
			if (const auto* v = Find(a_section, a_key)) {
				try {
					a_out = std::stof(*v);
				} catch (...) {
					logger::warn("[{}] {}: '{}' is not a number, kept {}", a_section, a_key, *v, a_out);
				}
			}
		}

		void Get(std::string_view a_section, std::string_view a_key, std::uint32_t& a_out) const
		{
			if (const auto* v = Find(a_section, a_key)) {
				try {
					// Base 0 accepts both 57 and 0x39.
					a_out = static_cast<std::uint32_t>(std::stoul(*v, nullptr, 0));
				} catch (...) {
					logger::warn("[{}] {}: '{}' is not a number, kept {}", a_section, a_key, *v, a_out);
				}
			}
		}

		void Get(std::string_view a_section, std::string_view a_key, std::string& a_out) const
		{
			if (const auto* v = Find(a_section, a_key)) {
				a_out = *v;
			}
		}

		template <class E>
			requires std::is_enum_v<E>
		void Get(std::string_view a_section, std::string_view a_key, E& a_out) const
		{
			auto raw = static_cast<std::uint32_t>(a_out);
			Get(a_section, a_key, raw);
			a_out = static_cast<E>(raw);
		}

	private:
		std::unordered_map<std::string, std::string> _values;
	};
}

Settings& Settings::Get()
{
	static Settings instance;
	return instance;
}

void Settings::Load()
{
	const auto pluginDir = std::filesystem::current_path() / "Data" / "SKSE" / "Plugins";

	std::vector<std::filesystem::path> files{ pluginDir / "CinematicIntro.ini" };
	std::error_code                    ec;
	if (const auto overrides = pluginDir / "CinematicIntro"; std::filesystem::is_directory(overrides, ec)) {
		std::vector<std::filesystem::path> extra;
		for (const auto& entry : std::filesystem::directory_iterator(overrides, ec)) {
			if (entry.is_regular_file(ec) && Lower(entry.path().extension().string()) == ".ini") {
				extra.push_back(entry.path());
			}
		}
		std::ranges::sort(extra);
		files.insert(files.end(), extra.begin(), extra.end());
	}

	for (const auto& path : files) {
		IniFile ini;
		if (!ini.Read(path)) {
			if (path == files.front()) {
				logger::warn("{} not found, using defaults", path.string());
			}
			continue;
		}
		logger::info("Reading {}", path.string());

		ini.Get("General", "bEnabled", enabled);
		ini.Get("General", "sVideo", video);
		ini.Get("General", "fVolume", volume);
		ini.Get("General", "bFollowGameVolume", followGameVolume);
		ini.Get("General", "iScaleMode", scaleMode);
		ini.Get("General", "fFadeInSeconds", fadeInSeconds);
		ini.Get("General", "fFadeOutSeconds", fadeOutSeconds);
		ini.Get("General", "bHoldGameUntilDone", holdGameUntilDone);

		ini.Get("Skip", "bAllowSkip", allowSkip);
		ini.Get("Skip", "bSkipOnlyAfterLoad", skipOnlyAfterLoad);
		ini.Get("Skip", "iKeyboardKey", keyboardKey);
		ini.Get("Skip", "iGamepadButton", gamepadButton);
		ini.Get("Skip", "fHoldSeconds", holdSeconds);

		ini.Get("Prompt", "bUseSkyPrompt", useSkyPrompt);
		ini.Get("Prompt", "sSkyPromptTheme", skyPromptTheme);
		ini.Get("Prompt", "sText", promptText);
		ini.Get("Prompt", "sKeyboardLabel", keyboardLabel);
		ini.Get("Prompt", "sGamepadLabel", gamepadLabel);
		ini.Get("Prompt", "iMode", promptMode);
		ini.Get("Prompt", "fHideDelay", promptHideDelay);
		ini.Get("Prompt", "fScale", promptScale);
		ini.Get("Prompt", "sFont", font);
	}

	volume = std::clamp(volume, 0.0f, 1.0f);
	fadeInSeconds = std::max(fadeInSeconds, 0.0f);
	fadeOutSeconds = std::max(fadeOutSeconds, 0.0f);
	holdSeconds = std::max(holdSeconds, 0.05f);
	promptScale = std::clamp(promptScale, 0.25f, 4.0f);
	if (static_cast<int>(scaleMode) < 0 || static_cast<int>(scaleMode) > 2) {
		scaleMode = ScaleMode::kFit;
	}
	if (static_cast<int>(promptMode) < 0 || static_cast<int>(promptMode) > 1) {
		promptMode = PromptMode::kAlways;
	}
	if (promptText.empty()) {
		promptText = "Hold to skip";
	}
}

void Settings::Log() const
{
	logger::info("video='{}' volume={} followGameVolume={} scaleMode={} fadeIn={}s fadeOut={}s holdGame={}",
		video, volume, followGameVolume, static_cast<int>(scaleMode), fadeInSeconds, fadeOutSeconds, holdGameUntilDone);
	logger::info("skip: allowed={} onlyAfterLoad={} key=0x{:X} pad=0x{:X} hold={}s",
		allowSkip, skipOnlyAfterLoad, keyboardKey, gamepadButton, holdSeconds);
	logger::info("prompt: skyPrompt={} theme='{}' text='{}' mode={} font='{}'",
		useSkyPrompt, skyPromptTheme, promptText, static_cast<int>(promptMode), font);
}

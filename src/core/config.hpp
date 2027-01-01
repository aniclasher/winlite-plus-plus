#pragma once

#include "../common.hpp"
#include <string>

namespace winlite {

// Returns %USERPROFILE%\.config\winlite-pp\shell.json
std::wstring getConfigPath();

// Loads config from disk into cfg. Missing fields keep their defaults.
// Returns true if file existed and parsed cleanly.
bool loadConfig(ShellConfig& cfg, const std::wstring& path = L"");

// Saves config as pretty-printed JSON (creates parent directory if needed).
bool saveConfig(const ShellConfig& cfg, const std::wstring& path = L"");

// Ensures shell.json exists on disk (writes defaults if missing).
void ensureConfigExists(const ShellConfig& cfg);

// Parses a hotkey string like "Alt+Shift+Q" into Win32 modifiers + VK code.
bool parseHotkey(const std::wstring& spec, UINT& outModifiers, UINT& outVk);

// UTF-8 <-> UTF-16 helpers
std::string wideToUtf8(const std::wstring& w);
std::wstring utf8ToWide(const std::string& s);

} // namespace winlite

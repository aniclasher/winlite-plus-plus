#include "config.hpp"

#include <shlobj.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <variant>

namespace winlite {

// ============================================================================
// UTF-8 <-> UTF-16 helpers
// ============================================================================

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                     nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                     nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                        out.data(), needed);
    return out;
}

// ============================================================================
// Tiny Self-Contained JSON Parser & Serializer
// ============================================================================

namespace {

struct JsonValue {
    using Object = std::map<std::string, JsonValue>;
    using Array  = std::vector<JsonValue>;
    std::variant<std::nullptr_t, bool, double, std::string, Array, Object> data = nullptr;

    bool isObject() const { return std::holds_alternative<Object>(data); }
    const Object* asObject() const { return std::get_if<Object>(&data); }

    bool getBool(const std::string& key, bool def) const {
        auto* o = asObject();
        if (!o) return def;
        auto it = o->find(key);
        if (it == o->end()) return def;
        if (auto* b = std::get_if<bool>(&it->second.data)) return *b;
        return def;
    }

    double getNum(const std::string& key, double def) const {
        auto* o = asObject();
        if (!o) return def;
        auto it = o->find(key);
        if (it == o->end()) return def;
        if (auto* d = std::get_if<double>(&it->second.data)) return *d;
        return def;
    }

    std::wstring getWStr(const std::string& key, const std::wstring& def) const {
        auto* o = asObject();
        if (!o) return def;
        auto it = o->find(key);
        if (it == o->end()) return def;
        if (auto* s = std::get_if<std::string>(&it->second.data)) return utf8ToWide(*s);
        return def;
    }

    const JsonValue* getObj(const std::string& key) const {
        auto* o = asObject();
        if (!o) return nullptr;
        auto it = o->find(key);
        if (it == o->end() || !it->second.isObject()) return nullptr;
        return &it->second;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& src) : s_(src) {}

    bool parse(JsonValue& out) {
        skipWs();
        if (!parseValue(out)) return false;
        skipWs();
        return pos_ == s_.size();
    }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void skipWs() {
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else if (c == '/' && pos_ + 1 < s_.size() && s_[pos_ + 1] == '/') {
                // Tolerate // line comments
                pos_ += 2;
                while (pos_ < s_.size() && s_[pos_] != '\n') ++pos_;
            } else {
                break;
            }
        }
    }

    bool consume(char ch) {
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == ch) {
            ++pos_;
            return true;
        }
        return false;
    }

    bool parseValue(JsonValue& out) {
        skipWs();
        if (pos_ >= s_.size()) return false;
        char c = s_[pos_];
        if (c == '{') return parseObject(out);
        if (c == '[') return parseArray(out);
        if (c == '"') {
            std::string str;
            if (!parseString(str)) return false;
            out.data = std::move(str);
            return true;
        }
        if (c == 't' && s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out.data = true;
            return true;
        }
        if (c == 'f' && s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out.data = false;
            return true;
        }
        if (c == 'n' && s_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out.data = nullptr;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parseNumber(out);
        }
        return false;
    }

    bool parseObject(JsonValue& out) {
        if (!consume('{')) return false;
        JsonValue::Object obj;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            out.data = std::move(obj);
            return true;
        }
        while (pos_ < s_.size()) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            if (!consume(':')) return false;
            JsonValue val;
            if (!parseValue(val)) return false;
            obj[std::move(key)] = std::move(val);
            skipWs();
            if (pos_ < s_.size() && s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                out.data = std::move(obj);
                return true;
            }
            return false;
        }
        return false;
    }

    bool parseArray(JsonValue& out) {
        if (!consume('[')) return false;
        JsonValue::Array arr;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            out.data = std::move(arr);
            return true;
        }
        while (pos_ < s_.size()) {
            JsonValue val;
            if (!parseValue(val)) return false;
            arr.push_back(std::move(val));
            skipWs();
            if (pos_ < s_.size() && s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                out.data = std::move(arr);
                return true;
            }
            return false;
        }
        return false;
    }

    bool parseString(std::string& out) {
        skipWs();
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                char e = s_[pos_++];
                switch (e) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > s_.size()) return false;
                        unsigned cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = s_[pos_++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
                            else return false;
                        }
                        if (cp < 0x80) {
                            out.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default:
                        return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseNumber(JsonValue& out) {
        const char* start = s_.c_str() + pos_;
        char* end = nullptr;
        double v = std::strtod(start, &end);
        if (end == start) return false;
        pos_ = static_cast<size_t>(end - s_.c_str());
        out.data = v;
        return true;
    }
};

std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

std::wstring dirOfWPath(const std::wstring& fullPath) {
    size_t pos = fullPath.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return {};
    return fullPath.substr(0, pos);
}

std::wstring normalizeWeatherUnit(const std::wstring& u) {
    if (!u.empty() && (u[0] == L'F' || u[0] == L'f')) return L"F";
    return L"C";
}

std::wstring normalizeTilingLayout(const std::wstring& l) {
    std::wstring low;
    low.reserve(l.size());
    for (wchar_t c : l) low.push_back(static_cast<wchar_t>(towlower(c)));
    if (low == L"dwindle") return L"dwindle";
    return L"master";
}

void applyJsonToConfig(const JsonValue& root, ShellConfig& cfg) {
    // Theme & frame
    cfg.darkMode                = root.getBool("darkMode", cfg.darkMode);
    cfg.dynamicWallpaper        = root.getBool("dynamicWallpaper", cfg.dynamicWallpaper);
    cfg.borderEnabled           = root.getBool("borderEnabled", cfg.borderEnabled);
    cfg.borderThickness         = std::clamp(static_cast<float>(root.getNum("borderThickness", cfg.borderThickness)), 0.0f, 24.0f);
    cfg.borderRounding          = std::clamp(static_cast<float>(root.getNum("borderRounding", cfg.borderRounding)), 0.0f, 40.0f);
    cfg.barWidth                = std::clamp(static_cast<float>(root.getNum("barWidth", cfg.barWidth)), 34.0f, 72.0f);
    cfg.surfaceAlpha            = std::clamp(static_cast<float>(root.getNum("surfaceAlpha", cfg.surfaceAlpha)), 0.50f, 1.0f);
    cfg.animScale               = std::clamp(static_cast<float>(root.getNum("animScale", cfg.animScale)), 0.0f, 3.0f);
    cfg.hideTaskbar             = root.getBool("hideTaskbar", cfg.hideTaskbar);
    cfg.autoHideFullscreen      = root.getBool("autoHideFullscreen", cfg.autoHideFullscreen);
    cfg.edgeTriggers            = root.getBool("edgeTriggers", cfg.edgeTriggers);
    cfg.edgeTriggerHeight       = std::clamp(static_cast<float>(root.getNum("edgeTriggerHeight", cfg.edgeTriggerHeight)), 2.0f, 20.0f);
    cfg.customAltTab            = root.getBool("customAltTab", cfg.customAltTab);
    cfg.taskbarHotkeys          = root.getBool("taskbarHotkeys", cfg.taskbarHotkeys);
    cfg.reserveWorkArea         = root.getBool("reserveWorkArea", cfg.reserveWorkArea);
    cfg.suppressWinShellKeys    = root.getBool("suppressWinShellKeys", cfg.suppressWinShellKeys);
    cfg.suppressNativeVolumeOsd = root.getBool("suppressNativeVolumeOsd", cfg.suppressNativeVolumeOsd);
    cfg.dockEnabled             = root.getBool("dockEnabled", cfg.dockEnabled);
    cfg.dockWinHotkeys          = root.getBool("dockWinHotkeys", cfg.dockWinHotkeys);
    cfg.toastDurationMs         = std::clamp(static_cast<int>(root.getNum("toastDurationMs", cfg.toastDurationMs)), 800, 15000);
    cfg.altHotkeys              = root.getBool("altHotkeys", cfg.altHotkeys);
    cfg.showWeather             = root.getBool("showWeather", cfg.showWeather);
    cfg.showMedia               = root.getBool("showMedia", cfg.showMedia);
    cfg.showClockSeconds        = root.getBool("showClockSeconds", cfg.showClockSeconds);
    cfg.maxWorkspaces           = std::clamp(static_cast<int>(root.getNum("maxWorkspaces", cfg.maxWorkspaces)), 2, 10);
    cfg.fallbackSeedHue         = static_cast<float>(root.getNum("fallbackSeedHue", cfg.fallbackSeedHue));
    cfg.weatherCity             = root.getWStr("weatherCity", cfg.weatherCity);
    cfg.fontSans                = root.getWStr("fontSans", cfg.fontSans);
    cfg.fontMono                = root.getWStr("fontMono", cfg.fontMono);
    cfg.fontIcon                = root.getWStr("fontIcon", cfg.fontIcon);

    // Bar & Clock
    cfg.clock24Hour             = root.getBool("clock24Hour", cfg.clock24Hour);
    cfg.showActiveWindowTitle   = root.getBool("showActiveWindowTitle", cfg.showActiveWindowTitle);
    cfg.showActiveWindowIcon    = root.getBool("showActiveWindowIcon", cfg.showActiveWindowIcon);
    cfg.showWorkspaceNumbers    = root.getBool("showWorkspaceNumbers", cfg.showWorkspaceNumbers);
    cfg.showStatusPill          = root.getBool("showStatusPill", cfg.showStatusPill);
    cfg.showPowerButton         = root.getBool("showPowerButton", cfg.showPowerButton);

    // Dock
    cfg.dockAutoHide            = root.getBool("dockAutoHide", cfg.dockAutoHide);
    cfg.dockIconSize            = std::clamp(static_cast<float>(root.getNum("dockIconSize", cfg.dockIconSize)), 28.0f, 56.0f);
    cfg.dockMaxPinned           = std::clamp(static_cast<int>(root.getNum("dockMaxPinned", cfg.dockMaxPinned)), 1, 15);
    cfg.dockMaxRunning          = std::clamp(static_cast<int>(root.getNum("dockMaxRunning", cfg.dockMaxRunning)), 0, 12);
    cfg.dockShowTooltips        = root.getBool("dockShowTooltips", cfg.dockShowTooltips);
    cfg.dockShowWindowCount     = root.getBool("dockShowWindowCount", cfg.dockShowWindowCount);
    cfg.dockRevealDelayMs       = std::clamp(static_cast<int>(root.getNum("dockRevealDelayMs", cfg.dockRevealDelayMs)), 0, 1000);
    cfg.dockHideDelayMs         = std::clamp(static_cast<int>(root.getNum("dockHideDelayMs", cfg.dockHideDelayMs)), 0, 3000);
    cfg.dockEdgeTriggerWidth    = std::clamp(static_cast<float>(root.getNum("dockEdgeTriggerWidth", cfg.dockEdgeTriggerWidth)), 1.0f, 16.0f);

    // Appearance & Feedback
    cfg.drawerCornerRadius      = std::clamp(static_cast<float>(root.getNum("drawerCornerRadius", cfg.drawerCornerRadius)), 0.0f, 36.0f);
    cfg.fontScale               = std::clamp(static_cast<float>(root.getNum("fontScale", cfg.fontScale)), 0.75f, 1.5f);
    cfg.osdEnabled              = root.getBool("osdEnabled", cfg.osdEnabled);
    cfg.osdDurationMs           = std::clamp(static_cast<int>(root.getNum("osdDurationMs", cfg.osdDurationMs)), 400, 6000);
    cfg.toastsEnabled           = root.getBool("toastsEnabled", cfg.toastsEnabled);
    cfg.maxToasts               = std::clamp(static_cast<int>(root.getNum("maxToasts", cfg.maxToasts)), 1, 10);
    cfg.captureWindowsNotifications = root.getBool("captureWindowsNotifications", cfg.captureWindowsNotifications);
    cfg.suppressNativeNotifications = root.getBool("suppressNativeNotifications", cfg.suppressNativeNotifications);

    // Launcher & Session
    cfg.launcherMaxResults       = std::clamp(static_cast<int>(root.getNum("launcherMaxResults", cfg.launcherMaxResults)), 4, 32);
    cfg.launcherShowMath         = root.getBool("launcherShowMath", cfg.launcherShowMath);
    cfg.launcherShowCommands     = root.getBool("launcherShowCommands", cfg.launcherShowCommands);
    cfg.sessionConfirmTimeoutSec = std::clamp(static_cast<float>(root.getNum("sessionConfirmTimeoutSec", cfg.sessionConfirmTimeoutSec)), 1.0f, 10.0f);

    // Behavior & System
    cfg.keepTaskbarHiddenInFullscreen  = root.getBool("keepTaskbarHiddenInFullscreen", cfg.keepTaskbarHiddenInFullscreen);
    cfg.enableTaskbarHookDll           = root.getBool("enableTaskbarHookDll", cfg.enableTaskbarHookDll);
    cfg.fullscreenDetectionTolerancePx = std::clamp(static_cast<int>(root.getNum("fullscreenDetectionTolerancePx", cfg.fullscreenDetectionTolerancePx)), 0, 16);
    cfg.altTabShowAllDesktops          = root.getBool("altTabShowAllDesktops", cfg.altTabShowAllDesktops);
    cfg.edgeTriggerDelayMs             = std::clamp(static_cast<int>(root.getNum("edgeTriggerDelayMs", cfg.edgeTriggerDelayMs)), 0, 1000);
    cfg.weatherUnit                    = normalizeWeatherUnit(root.getWStr("weatherUnit", cfg.weatherUnit));
    cfg.weatherRefreshMinutes          = std::clamp(static_cast<int>(root.getNum("weatherRefreshMinutes", cfg.weatherRefreshMinutes)), 5, 240);
    cfg.diagnosticsLog                 = root.getBool("diagnosticsLog", cfg.diagnosticsLog);

    // Tiling Window Manager
    cfg.tilingEnabled                  = root.getBool("tilingEnabled", cfg.tilingEnabled);
    cfg.tilingGapPx                    = std::clamp(static_cast<int>(root.getNum("tilingGapPx", cfg.tilingGapPx)), 0, 48);
    cfg.tilingOuterGapPx               = std::clamp(static_cast<int>(root.getNum("tilingOuterGapPx", cfg.tilingOuterGapPx)), 0, 64);
    cfg.tilingMasterRatio              = std::clamp(static_cast<float>(root.getNum("tilingMasterRatio", cfg.tilingMasterRatio)), 0.25f, 0.80f);
    cfg.tilingLayout                   = normalizeTilingLayout(root.getWStr("tilingLayout", cfg.tilingLayout));
    cfg.tilingRespectMaximized         = root.getBool("tilingRespectMaximized", cfg.tilingRespectMaximized);
    cfg.tilingRestoreOnDisable         = root.getBool("tilingRestoreOnDisable", cfg.tilingRestoreOnDisable);

    if (const JsonValue* hk = root.getObj("hotkeys")) {
        cfg.hotkeys.launcher      = hk->getWStr("launcher", cfg.hotkeys.launcher);
        cfg.hotkeys.dashboard     = hk->getWStr("dashboard", cfg.hotkeys.dashboard);
        cfg.hotkeys.controlCenter = hk->getWStr("controlCenter", cfg.hotkeys.controlCenter);
        cfg.hotkeys.session       = hk->getWStr("session", cfg.hotkeys.session);
        cfg.hotkeys.toggleShell   = hk->getWStr("toggleShell", cfg.hotkeys.toggleShell);
        cfg.hotkeys.exitShell     = hk->getWStr("exitShell", cfg.hotkeys.exitShell);
        cfg.hotkeys.toggleTiling  = hk->getWStr("toggleTiling", cfg.hotkeys.toggleTiling);
    }
}

} // namespace

// ============================================================================
// Public Config API
// ============================================================================

std::wstring getConfigPath() {
    wchar_t profile[MAX_PATH] = {};
    DWORD len = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, 0, profile);
    }
    std::wstring path(profile);
    if (!path.empty() && path.back() != L'\\' && path.back() != L'/') {
        path += L'\\';
    }
    path += L".config\\winlite-pp\\shell.json";
    return path;
}

bool loadConfig(ShellConfig& cfg, const std::wstring& customPath) {
    std::wstring path = customPath.empty() ? getConfigPath() : customPath;
    std::string text;
    std::ifstream in(wideToUtf8(path), std::ios::binary);
    if (!in.is_open()) {
        // Note: on Windows with MinGW, ifstream may fail on non-ASCII paths; fallback via Win32.
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER sz{};
        if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 1024 * 1024) {
            CloseHandle(h);
            return false;
        }
        text.assign(static_cast<size_t>(sz.QuadPart), '\0');
        DWORD readBytes = 0;
        BOOL ok = ReadFile(h, text.data(), static_cast<DWORD>(text.size()), &readBytes, nullptr);
        CloseHandle(h);
        if (!ok) return false;
        text.resize(readBytes);
    } else {
        std::ostringstream ss;
        ss << in.rdbuf();
        text = ss.str();
    }

    // Strip UTF-8 BOM if present
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }

    JsonValue root;
    JsonParser parser(text);
    if (!parser.parse(root) || !root.isObject()) return false;

    applyJsonToConfig(root, cfg);
    return true;
}

bool saveConfig(const ShellConfig& cfg, const std::wstring& customPath) {
    std::wstring path = customPath.empty() ? getConfigPath() : customPath;
    std::wstring dir = dirOfWPath(path);
    if (!dir.empty()) {
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    }

    std::ostringstream out;
    out << std::fixed << std::setprecision(2);
    out << "{\n";
    out << "  \"darkMode\": " << (cfg.darkMode ? "true" : "false") << ",\n";
    out << "  \"dynamicWallpaper\": " << (cfg.dynamicWallpaper ? "true" : "false") << ",\n";
    out << "  \"borderEnabled\": " << (cfg.borderEnabled ? "true" : "false") << ",\n";
    out << "  \"borderThickness\": " << cfg.borderThickness << ",\n";
    out << "  \"borderRounding\": " << cfg.borderRounding << ",\n";
    out << "  \"barWidth\": " << cfg.barWidth << ",\n";
    out << "  \"surfaceAlpha\": " << cfg.surfaceAlpha << ",\n";
    out << "  \"animScale\": " << cfg.animScale << ",\n";
    out << "  \"hideTaskbar\": " << (cfg.hideTaskbar ? "true" : "false") << ",\n";
    out << "  \"autoHideFullscreen\": " << (cfg.autoHideFullscreen ? "true" : "false") << ",\n";
    out << "  \"edgeTriggers\": " << (cfg.edgeTriggers ? "true" : "false") << ",\n";
    out << "  \"edgeTriggerHeight\": " << cfg.edgeTriggerHeight << ",\n";
    out << "  \"customAltTab\": " << (cfg.customAltTab ? "true" : "false") << ",\n";
    out << "  \"taskbarHotkeys\": " << (cfg.taskbarHotkeys ? "true" : "false") << ",\n";
    out << "  \"reserveWorkArea\": " << (cfg.reserveWorkArea ? "true" : "false") << ",\n";
    out << "  \"suppressWinShellKeys\": " << (cfg.suppressWinShellKeys ? "true" : "false") << ",\n";
    out << "  \"suppressNativeVolumeOsd\": " << (cfg.suppressNativeVolumeOsd ? "true" : "false") << ",\n";
    out << "  \"dockEnabled\": " << (cfg.dockEnabled ? "true" : "false") << ",\n";
    out << "  \"dockWinHotkeys\": " << (cfg.dockWinHotkeys ? "true" : "false") << ",\n";
    out << "  \"toastDurationMs\": " << cfg.toastDurationMs << ",\n";
    out << "  \"altHotkeys\": " << (cfg.altHotkeys ? "true" : "false") << ",\n";
    out << "  \"showWeather\": " << (cfg.showWeather ? "true" : "false") << ",\n";
    out << "  \"showMedia\": " << (cfg.showMedia ? "true" : "false") << ",\n";
    out << "  \"showClockSeconds\": " << (cfg.showClockSeconds ? "true" : "false") << ",\n";
    out << "  \"maxWorkspaces\": " << cfg.maxWorkspaces << ",\n";
    out << "  \"fallbackSeedHue\": " << cfg.fallbackSeedHue << ",\n";
    out << "  \"weatherCity\": \"" << jsonEscape(wideToUtf8(cfg.weatherCity)) << "\",\n";
    out << "  \"fontSans\": \"" << jsonEscape(wideToUtf8(cfg.fontSans)) << "\",\n";
    out << "  \"fontMono\": \"" << jsonEscape(wideToUtf8(cfg.fontMono)) << "\",\n";
    out << "  \"fontIcon\": \"" << jsonEscape(wideToUtf8(cfg.fontIcon)) << "\",\n";
    out << "  \"clock24Hour\": " << (cfg.clock24Hour ? "true" : "false") << ",\n";
    out << "  \"showActiveWindowTitle\": " << (cfg.showActiveWindowTitle ? "true" : "false") << ",\n";
    out << "  \"showActiveWindowIcon\": " << (cfg.showActiveWindowIcon ? "true" : "false") << ",\n";
    out << "  \"showWorkspaceNumbers\": " << (cfg.showWorkspaceNumbers ? "true" : "false") << ",\n";
    out << "  \"showStatusPill\": " << (cfg.showStatusPill ? "true" : "false") << ",\n";
    out << "  \"showPowerButton\": " << (cfg.showPowerButton ? "true" : "false") << ",\n";
    out << "  \"dockAutoHide\": " << (cfg.dockAutoHide ? "true" : "false") << ",\n";
    out << "  \"dockIconSize\": " << cfg.dockIconSize << ",\n";
    out << "  \"dockMaxPinned\": " << cfg.dockMaxPinned << ",\n";
    out << "  \"dockMaxRunning\": " << cfg.dockMaxRunning << ",\n";
    out << "  \"dockShowTooltips\": " << (cfg.dockShowTooltips ? "true" : "false") << ",\n";
    out << "  \"dockShowWindowCount\": " << (cfg.dockShowWindowCount ? "true" : "false") << ",\n";
    out << "  \"dockRevealDelayMs\": " << cfg.dockRevealDelayMs << ",\n";
    out << "  \"dockHideDelayMs\": " << cfg.dockHideDelayMs << ",\n";
    out << "  \"dockEdgeTriggerWidth\": " << cfg.dockEdgeTriggerWidth << ",\n";
    out << "  \"drawerCornerRadius\": " << cfg.drawerCornerRadius << ",\n";
    out << "  \"fontScale\": " << cfg.fontScale << ",\n";
    out << "  \"osdEnabled\": " << (cfg.osdEnabled ? "true" : "false") << ",\n";
    out << "  \"osdDurationMs\": " << cfg.osdDurationMs << ",\n";
    out << "  \"toastsEnabled\": " << (cfg.toastsEnabled ? "true" : "false") << ",\n";
    out << "  \"maxToasts\": " << cfg.maxToasts << ",\n";
    out << "  \"captureWindowsNotifications\": " << (cfg.captureWindowsNotifications ? "true" : "false") << ",\n";
    out << "  \"suppressNativeNotifications\": " << (cfg.suppressNativeNotifications ? "true" : "false") << ",\n";
    out << "  \"launcherMaxResults\": " << cfg.launcherMaxResults << ",\n";
    out << "  \"launcherShowMath\": " << (cfg.launcherShowMath ? "true" : "false") << ",\n";
    out << "  \"launcherShowCommands\": " << (cfg.launcherShowCommands ? "true" : "false") << ",\n";
    out << "  \"sessionConfirmTimeoutSec\": " << cfg.sessionConfirmTimeoutSec << ",\n";
    out << "  \"keepTaskbarHiddenInFullscreen\": " << (cfg.keepTaskbarHiddenInFullscreen ? "true" : "false") << ",\n";
    out << "  \"enableTaskbarHookDll\": " << (cfg.enableTaskbarHookDll ? "true" : "false") << ",\n";
    out << "  \"fullscreenDetectionTolerancePx\": " << cfg.fullscreenDetectionTolerancePx << ",\n";
    out << "  \"altTabShowAllDesktops\": " << (cfg.altTabShowAllDesktops ? "true" : "false") << ",\n";
    out << "  \"edgeTriggerDelayMs\": " << cfg.edgeTriggerDelayMs << ",\n";
    out << "  \"weatherUnit\": \"" << jsonEscape(wideToUtf8(normalizeWeatherUnit(cfg.weatherUnit))) << "\",\n";
    out << "  \"weatherRefreshMinutes\": " << cfg.weatherRefreshMinutes << ",\n";
    out << "  \"diagnosticsLog\": " << (cfg.diagnosticsLog ? "true" : "false") << ",\n";
    out << "  \"tilingEnabled\": " << (cfg.tilingEnabled ? "true" : "false") << ",\n";
    out << "  \"tilingGapPx\": " << cfg.tilingGapPx << ",\n";
    out << "  \"tilingOuterGapPx\": " << cfg.tilingOuterGapPx << ",\n";
    out << "  \"tilingMasterRatio\": " << cfg.tilingMasterRatio << ",\n";
    out << "  \"tilingLayout\": \"" << jsonEscape(wideToUtf8(normalizeTilingLayout(cfg.tilingLayout))) << "\",\n";
    out << "  \"tilingRespectMaximized\": " << (cfg.tilingRespectMaximized ? "true" : "false") << ",\n";
    out << "  \"tilingRestoreOnDisable\": " << (cfg.tilingRestoreOnDisable ? "true" : "false") << ",\n";
    out << "  \"hotkeys\": {\n";
    out << "    \"launcher\": \"" << jsonEscape(wideToUtf8(cfg.hotkeys.launcher)) << "\",\n";
    out << "    \"dashboard\": \"" << jsonEscape(wideToUtf8(cfg.hotkeys.dashboard)) << "\",\n";
    out << "    \"controlCenter\": \"" << jsonEscape(wideToUtf8(cfg.hotkeys.controlCenter)) << "\",\n";
    out << "    \"session\": \"" << jsonEscape(wideToUtf8(cfg.hotkeys.session)) << "\",\n";
    out << "    \"toggleShell\": \"" << jsonEscape(wideToUtf8(cfg.hotkeys.toggleShell)) << "\",\n";
    out << "    \"exitShell\": \"" << jsonEscape(wideToUtf8(cfg.hotkeys.exitShell)) << "\",\n";
    out << "    \"toggleTiling\": \"" << jsonEscape(wideToUtf8(cfg.hotkeys.toggleTiling)) << "\"\n";
    out << "  }\n";
    out << "}\n";

    std::string data = out.str();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
    CloseHandle(h);
    return ok && written == data.size();
}

void ensureConfigExists(const ShellConfig& cfg) {
    std::wstring path = getConfigPath();
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        saveConfig(cfg, path);
    }
}

bool parseHotkey(const std::wstring& spec, UINT& outModifiers, UINT& outVk) {
    outModifiers = MOD_NOREPEAT;
    outVk = 0;
    if (spec.empty()) return false;

    std::wstring upper;
    upper.reserve(spec.size());
    for (wchar_t c : spec) {
        if (!iswspace(c)) upper.push_back(static_cast<wchar_t>(towupper(c)));
    }

    size_t start = 0;
    while (start < upper.size()) {
        size_t plus = upper.find(L'+', start);
        std::wstring tok = (plus == std::wstring::npos)
            ? upper.substr(start)
            : upper.substr(start, plus - start);

        if (tok == L"ALT") {
            outModifiers |= MOD_ALT;
        } else if (tok == L"CTRL" || tok == L"CONTROL") {
            outModifiers |= MOD_CONTROL;
        } else if (tok == L"SHIFT") {
            outModifiers |= MOD_SHIFT;
        } else if (tok == L"WIN" || tok == L"SUPER" || tok == L"META") {
            outModifiers |= MOD_WIN;
        } else if (tok == L"SPACE") {
            outVk = VK_SPACE;
        } else if (tok == L"TAB") {
            outVk = VK_TAB;
        } else if (tok == L"ENTER" || tok == L"RETURN") {
            outVk = VK_RETURN;
        } else if (tok == L"ESC" || tok == L"ESCAPE") {
            outVk = VK_ESCAPE;
        } else if (tok.size() == 1 && ((tok[0] >= L'A' && tok[0] <= L'Z') || (tok[0] >= L'0' && tok[0] <= L'9'))) {
            outVk = static_cast<UINT>(tok[0]);
        } else if (tok.size() >= 2 && tok[0] == L'F') {
            int fn = _wtoi(tok.c_str() + 1);
            if (fn >= 1 && fn <= 12) outVk = static_cast<UINT>(VK_F1 + fn - 1);
        } else {
            return false;
        }

        if (plus == std::wstring::npos) break;
        start = plus + 1;
    }

    return outVk != 0;
}

} // namespace winlite

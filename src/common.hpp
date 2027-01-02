#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace winlite {

// ============================================================================
// Basic Geometry & Types
// ============================================================================

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct Rect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;

    constexpr float left() const noexcept { return x; }
    constexpr float top() const noexcept { return y; }
    constexpr float right() const noexcept { return x + w; }
    constexpr float bottom() const noexcept { return y + h; }
    constexpr float centerX() const noexcept { return x + w * 0.5f; }
    constexpr float centerY() const noexcept { return y + h * 0.5f; }
    constexpr bool empty() const noexcept { return w <= 0.0f || h <= 0.0f; }

    constexpr bool contains(float px, float py) const noexcept {
        return px >= x && px < (x + w) && py >= y && py < (y + h);
    }
    constexpr bool contains(Vec2 p) const noexcept { return contains(p.x, p.y); }

    constexpr Rect inset(float dx, float dy) const noexcept {
        return { x + dx, y + dy, w - dx * 2.0f, h - dy * 2.0f };
    }
    constexpr Rect inset(float d) const noexcept { return inset(d, d); }
    constexpr Rect expanded(float d) const noexcept { return inset(-d, -d); }
    constexpr Rect offset(float dx, float dy) const noexcept {
        return { x + dx, y + dy, w, h };
    }

    constexpr Rect intersection(const Rect& o) const noexcept {
        float nx = (x > o.x) ? x : o.x;
        float ny = (y > o.y) ? y : o.y;
        float nr = (right() < o.right()) ? right() : o.right();
        float nb = (bottom() < o.bottom()) ? bottom() : o.bottom();
        if (nr <= nx || nb <= ny) return { 0, 0, 0, 0 };
        return { nx, ny, nr - nx, nb - ny };
    }
};

enum class Corner { TL, TR, BR, BL };
enum class HAlign { Left, Center, Right };
enum class VAlign { Top, Center, Bottom };

enum class FontWeight : int {
    Regular  = 400,
    Medium   = 500,
    SemiBold = 600,
    Bold     = 700,
};

enum class FontFamily {
    Sans,   // Inter -> Segoe UI
    Mono,   // Cascadia Mono -> Consolas
    Icon,   // Segoe MDL2 Assets
};

enum class BrandIcon {
    WinLite,    // Signature 4-petal sparkle / flower
    Windows,
    Sparkle,
    Search,
};

enum class WeatherIconKind {
    Unknown,
    ClearDay,
    ClearNight,
    PartlyCloudy,
    Cloudy,
    Rain,
    Storm,
    Snow,
    Fog,
    Wind,
};

enum class MediaIconKind {
    Prev,
    Play,
    Pause,
    Next,
    MusicNote,
    VolumeHigh,
    VolumeLow,
    VolumeMute,
    Power,
};

// ============================================================================
// Color & Material 3 Expressive Palette
// ============================================================================

struct Color {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    static constexpr Color fromHex(uint32_t rgb, float alpha = 1.0f) noexcept {
        return {
            static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
            static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
            static_cast<float>(rgb & 0xFF) / 255.0f,
            alpha
        };
    }

    static constexpr Color fromRgba(uint8_t r8, uint8_t g8, uint8_t b8, uint8_t a8 = 255) noexcept {
        return {
            static_cast<float>(r8) / 255.0f,
            static_cast<float>(g8) / 255.0f,
            static_cast<float>(b8) / 255.0f,
            static_cast<float>(a8) / 255.0f
        };
    }

    static constexpr Color transparent() noexcept { return { 0.0f, 0.0f, 0.0f, 0.0f }; }

    constexpr Color withAlpha(float alpha) const noexcept {
        return { r, g, b, alpha };
    }

    constexpr Color mulAlpha(float factor) const noexcept {
        return { r, g, b, a * factor };
    }

    static constexpr Color lerp(const Color& c0, const Color& c1, float t) noexcept {
        float k = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        return {
            c0.r + (c1.r - c0.r) * k,
            c0.g + (c1.g - c0.g) * k,
            c0.b + (c1.b - c0.b) * k,
            c0.a + (c1.a - c0.a) * k
        };
    }

    constexpr uint32_t toHexRgb() const noexcept {
        auto clampByte = [](float v) -> uint32_t {
            if (v <= 0.0f) return 0;
            if (v >= 1.0f) return 255;
            return static_cast<uint32_t>(v * 255.0f + 0.5f);
        };
        return (clampByte(r) << 16) | (clampByte(g) << 8) | clampByte(b);
    }

    constexpr float luminance() const noexcept {
        return 0.2126f * r + 0.7152f * g + 0.0722f * b;
    }

    constexpr bool approxEqual(const Color& o, float eps = 0.002f) const noexcept {
        auto ad = [](float a, float b) { return a > b ? a - b : b - a; };
        return ad(r, o.r) < eps && ad(g, o.g) < eps && ad(b, o.b) < eps && ad(a, o.a) < eps;
    }
};

struct Palette {
    Color surface;
    Color surfaceContainerLowest;
    Color surfaceContainerLow;
    Color surfaceContainer;       // default container
    Color surfaceContainerHigh;
    Color surfaceContainerHighest;

    Color primary;
    Color onPrimary;
    Color primaryContainer;
    Color onPrimaryContainer;

    Color secondary;
    Color onSecondary;
    Color tertiary;
    Color onTertiary;

    Color error;
    Color onError;

    Color onSurface;
    Color onSurfaceVariant;
    Color outlineVariant;
    Color shadow;

    // Convenience helper matching M3 lerp
    static Palette lerp(const Palette& a, const Palette& b, float t) noexcept {
        Palette p;
        p.surface                 = Color::lerp(a.surface, b.surface, t);
        p.surfaceContainerLowest  = Color::lerp(a.surfaceContainerLowest, b.surfaceContainerLowest, t);
        p.surfaceContainerLow     = Color::lerp(a.surfaceContainerLow, b.surfaceContainerLow, t);
        p.surfaceContainer        = Color::lerp(a.surfaceContainer, b.surfaceContainer, t);
        p.surfaceContainerHigh    = Color::lerp(a.surfaceContainerHigh, b.surfaceContainerHigh, t);
        p.surfaceContainerHighest = Color::lerp(a.surfaceContainerHighest, b.surfaceContainerHighest, t);
        p.primary                 = Color::lerp(a.primary, b.primary, t);
        p.onPrimary               = Color::lerp(a.onPrimary, b.onPrimary, t);
        p.primaryContainer        = Color::lerp(a.primaryContainer, b.primaryContainer, t);
        p.onPrimaryContainer      = Color::lerp(a.onPrimaryContainer, b.onPrimaryContainer, t);
        p.secondary               = Color::lerp(a.secondary, b.secondary, t);
        p.onSecondary             = Color::lerp(a.onSecondary, b.onSecondary, t);
        p.tertiary                = Color::lerp(a.tertiary, b.tertiary, t);
        p.onTertiary              = Color::lerp(a.onTertiary, b.onTertiary, t);
        p.error                   = Color::lerp(a.error, b.error, t);
        p.onError                 = Color::lerp(a.onError, b.onError, t);
        p.onSurface               = Color::lerp(a.onSurface, b.onSurface, t);
        p.onSurfaceVariant        = Color::lerp(a.onSurfaceVariant, b.onSurfaceVariant, t);
        p.outlineVariant          = Color::lerp(a.outlineVariant, b.outlineVariant, t);
        p.shadow                  = Color::lerp(a.shadow, b.shadow, t);
        return p;
    }

    bool approxEqual(const Palette& o, float eps = 0.002f) const noexcept {
        return surface.approxEqual(o.surface, eps) &&
               primary.approxEqual(o.primary, eps) &&
               primaryContainer.approxEqual(o.primaryContainer, eps) &&
               onSurface.approxEqual(o.onSurface, eps) &&
               surfaceContainer.approxEqual(o.surfaceContainer, eps) &&
               tertiary.approxEqual(o.tertiary, eps);
    }
};

// ============================================================================
// Configuration
// ============================================================================

struct HotkeyConfig {
    std::wstring launcher      = L"Alt+Space";
    std::wstring dashboard     = L"Alt+D";
    std::wstring controlCenter = L"Alt+C";
    std::wstring session       = L"Alt+X";
    std::wstring toggleShell   = L"Alt+Shift+S";
    std::wstring exitShell     = L"Alt+Shift+Q";
    std::wstring toggleTiling  = L"Win+Shift+T";
};

struct ShellConfig {
    // Theme & frame
    bool darkMode                  = true;
    bool dynamicWallpaper          = true;
    bool borderEnabled             = true;
    float borderThickness          = 6.0f;
    float borderRounding           = 18.0f;
    float barWidth                 = 46.0f;
    float surfaceAlpha             = 0.94f;
    float animScale                = 1.0f;
    bool hideTaskbar               = true;
    bool autoHideFullscreen        = true;
    bool edgeTriggers              = true;
    float edgeTriggerHeight        = 6.0f;
    bool customAltTab              = true;
    bool taskbarHotkeys            = true;
    bool reserveWorkArea           = true;
    bool suppressWinShellKeys      = true;
    bool suppressNativeVolumeOsd   = true;
    bool dockEnabled               = true;
    bool dockWinHotkeys            = true;
    int toastDurationMs            = 2200;
    bool altHotkeys                = false;
    bool showWeather               = false;
    bool showMedia                 = true;
    bool showClockSeconds          = false;
    int maxWorkspaces              = 5;
    float fallbackSeedHue          = 230.0f; // Cool slate-violet fallback
    std::wstring weatherCity       = L"";    // Empty = IP-based geolocation via wttr.in when showWeather is enabled
    std::wstring fontSans          = L"Inter";
    std::wstring fontMono          = L"Consolas";
    std::wstring fontIcon          = L"Segoe MDL2 Assets";

    // Bar & Clock
    bool clock24Hour               = false;
    bool showActiveWindowTitle     = true;
    bool showActiveWindowIcon      = true;
    bool showWorkspaceNumbers      = true;
    bool showStatusPill            = true;
    bool showPowerButton           = true;

    // Dock
    bool dockAutoHide              = true;
    float dockIconSize             = 38.0f;  // 28..56
    int dockMaxPinned              = 9;      // 1..15
    int dockMaxRunning             = 6;      // 0..12
    bool dockShowTooltips          = true;
    bool dockShowWindowCount       = true;
    int dockRevealDelayMs          = 0;      // 0..1000
    int dockHideDelayMs            = 280;    // 0..3000
    float dockEdgeTriggerWidth     = 3.0f;   // 1..16

    // Appearance & Feedback
    float drawerCornerRadius       = 22.0f;  // 0..36
    float fontScale                = 1.0f;   // 0.75..1.5
    bool osdEnabled                = true;
    int osdDurationMs              = 1600;   // 400..6000
    bool toastsEnabled             = true;
    int maxToasts                  = 4;      // 1..10
    bool captureWindowsNotifications = true;
    bool suppressNativeNotifications = true;

    // Launcher & Session
    int launcherMaxResults         = 12;     // 4..32
    bool launcherShowMath          = true;
    bool launcherShowCommands      = true;
    float sessionConfirmTimeoutSec = 3.0f;   // 1.0..10.0

    // Behavior & System
    bool keepTaskbarHiddenInFullscreen  = true;
    bool enableTaskbarHookDll           = true;
    int fullscreenDetectionTolerancePx  = 2;     // 0..16
    bool altTabShowAllDesktops          = true;
    int edgeTriggerDelayMs              = 80;    // 0..1000
    std::wstring weatherUnit            = L"C";  // "C" or "F"
    int weatherRefreshMinutes           = 30;    // 5..240
    bool diagnosticsLog                 = false;

    // Tiling Window Manager
    bool tilingEnabled                  = false;
    int tilingGapPx                     = 4;     // 0..48
    int tilingOuterGapPx                = 4;     // 0..64
    float tilingMasterRatio             = 0.56f; // 0.25..0.80
    std::wstring tilingLayout           = L"master"; // "master" or "dwindle"
    bool tilingRespectMaximized         = true;
    bool tilingRestoreOnDisable         = true;

    HotkeyConfig hotkeys;
};

// ============================================================================
// Enums & Actions
// ============================================================================

enum class DrawerId {
    None = 0,
    Dashboard,
    Launcher,
    ControlCenter,
    Session,
    AltTab,
    Notifications,
    Tray,
};

enum class AnimCurve {
    ExpressiveFastSpatial,    // cubic-bezier(0.42, 1.67, 0.21, 0.90), 350ms
    ExpressiveDefaultSpatial, // cubic-bezier(0.38, 1.21, 0.22, 1.00), 500ms
    ExpressiveSlowSpatial,    // cubic-bezier(0.39, 1.29, 0.35, 0.98), 650ms
    ExpressiveFastEffects,    // cubic-bezier(0.31, 0.94, 0.34, 1.00), 150ms
    ExpressiveDefaultEffects, // cubic-bezier(0.34, 0.80, 0.34, 1.00), 200ms
    ExpressiveSlowEffects,    // cubic-bezier(0.34, 0.88, 0.34, 1.00), 300ms
    Linear,
};

enum class ToastKind {
    Info,
    Success,
    Warning,
    Error,
};

enum class OsdKind {
    Volume,
    Brightness,
    Tiling,
};

enum class ActionKind {
    None = 0,

    // Drawer & shell navigation
    ToggleDrawer,
    OpenDrawer,
    CloseDrawer,
    SetVisible,
    ExitShell,
    OpenSettings,
    ReloadConfig,

    // Workspaces & windows
    SwitchWorkspace,   // intVal = 0-based index
    CycleWorkspace,    // intVal = +1 or -1
    SwitchToWindow,    // hwndVal (or intVal index into state.windows)
    CloseWindow,       // hwndVal
    CreateDesktop,
    FocusBar,
    ToggleAltTabScope,

    // Tiling Window Manager
    ToggleTiling,
    SetTiling,                 // boolVal
    RetileNow,
    CycleTilingLayout,
    MoveActiveWindowToDesktop, // intVal = 0-based desktop index

    // Audio & brightness
    SetVolume,         // floatVal = 0..1
    AdjustVolume,      // floatVal = delta (-1..1)
    ToggleMute,
    SetBrightness,     // floatVal = 0..1 (or intVal 0..100)
    AdjustBrightness,  // floatVal = delta

    // Media
    MediaPrev,
    MediaPlayPause,
    MediaNext,
    MediaSeek,         // floatVal = seconds

    // Apps & Commands
    LaunchApp,         // strVal = path, strVal2 = args
    LaunchAppElevated, // strVal = path, strVal2 = args
    OpenFileLocation,  // strVal = path
    RunCommand,        // strVal = command string (e.g. "dark", "wall", "calc")
    OpenUrl,           // strVal = url
    CopyToClipboard,   // strVal = text

    // Quick settings toggles
    ToggleDarkMode,
    SetDarkMode,       // boolVal
    ReloadWallpaper,
    ToggleTaskbar,
    ToggleBorder,
    ToggleDnd,
    ToggleKeepAwake,
    ToggleWifi,
    ToggleBluetooth,
    ToggleNightLight,
    ToggleAutoStart,
    ConnectNetwork,    // strVal = ssid / adapter name
    RefreshNetworks,
    SetWifiEnabled,    // boolVal
    RefreshWeather,

    // Power / session
    PowerLock,
    PowerSleep,
    PowerSignOut,
    PowerRestart,
    PowerShutdown,
    RestartElevated,
    InstallStartup,

    // Passive feedback & notifications
    ShowOsd,           // intVal = (int)OsdKind, floatVal = 0..1, boolVal = muted
    PushToast,         // strVal = title, strVal2 = body, intVal = (int)ToastKind
    DismissToast,      // intVal = toast id
    DismissNotification,   // intVal = notification id
    ClearAllNotifications,
    MarkNotificationsRead,

    // Dock & Tray
    LaunchOrFocusDock,     // intVal = 0-based slot
    PinToDock,             // strVal = path, strVal2 = name
    UnpinFromDock,         // intVal = 0-based slot
    PinActiveWindowToDock,
    TrayIconClick,         // hwndVal=hwnd, intVal=uid, floatVal=button(0=L,1=R,2=Dbl), strVal=callbackMsg
    RefreshTray,
    OpenBarContextMenu,    // intVal=zone (0=Brand,2=Clock,3=Bell,4=Status,5=Power)
};

struct Action {
    ActionKind kind = ActionKind::None;
    DrawerId drawer = DrawerId::None;
    int intVal      = 0;
    float floatVal  = 0.0f;
    bool boolVal    = false;
    HWND hwndVal    = nullptr;
    std::wstring strVal;
    std::wstring strVal2;

    static Action toggleDrawer(DrawerId d) {
        Action a; a.kind = ActionKind::ToggleDrawer; a.drawer = d; return a;
    }
    static Action openDrawer(DrawerId d) {
        Action a; a.kind = ActionKind::OpenDrawer; a.drawer = d; return a;
    }
    static Action closeDrawer() {
        Action a; a.kind = ActionKind::CloseDrawer; return a;
    }
    static Action switchWorkspace(int idx) {
        Action a; a.kind = ActionKind::SwitchWorkspace; a.intVal = idx; return a;
    }
    static Action cycleWorkspace(int delta) {
        Action a; a.kind = ActionKind::CycleWorkspace; a.intVal = delta; return a;
    }
    static Action setVolume(float v) {
        Action a; a.kind = ActionKind::SetVolume; a.floatVal = v; return a;
    }
    static Action toggleMute() {
        Action a; a.kind = ActionKind::ToggleMute; return a;
    }
    static Action setBrightness(float v) {
        Action a; a.kind = ActionKind::SetBrightness; a.floatVal = v; return a;
    }
    static Action launchApp(const std::wstring& path, const std::wstring& args = L"") {
        Action a; a.kind = ActionKind::LaunchApp; a.strVal = path; a.strVal2 = args; return a;
    }
    static Action runCommand(const std::wstring& cmd) {
        Action a; a.kind = ActionKind::RunCommand; a.strVal = cmd; return a;
    }
    static Action pushToast(const std::wstring& title, const std::wstring& body, ToastKind k = ToastKind::Info) {
        Action a; a.kind = ActionKind::PushToast; a.strVal = title; a.strVal2 = body; a.intVal = static_cast<int>(k); return a;
    }
    static Action showOsd(OsdKind k, float value, bool muted = false) {
        Action a; a.kind = ActionKind::ShowOsd; a.intVal = static_cast<int>(k); a.floatVal = value; a.boolVal = muted; return a;
    }
    static Action simple(ActionKind k) {
        Action a; a.kind = k; return a;
    }
    static Action switchToWindow(HWND hwnd, int idx = -1) {
        Action a; a.kind = ActionKind::SwitchToWindow; a.hwndVal = hwnd; a.intVal = idx; return a;
    }
    static Action closeWindow(HWND hwnd) {
        Action a; a.kind = ActionKind::CloseWindow; a.hwndVal = hwnd; return a;
    }
};

// ============================================================================
// Runtime State Snapshots
// ============================================================================

struct NetworkConnection {
    std::wstring name;
    std::wstring detail;
    bool isWifi                = false;
    bool connected             = false;
    bool secured               = false;
    int signalPercent          = 0;
};

struct SysMetrics {
    float cpuPercent          = 0.0f;   // 0..100
    float ramPercent          = 0.0f;   // 0..100
    float ramUsedGB           = 0.0f;
    float ramTotalGB          = 0.0f;
    float diskPercent         = 0.0f;   // 0..100
    float diskUsedGB          = 0.0f;
    float diskTotalGB         = 0.0f;

    bool hasBattery           = false;  // Hide battery UI when false!
    float batteryPercent      = 0.0f;   // 0..100
    bool batteryCharging      = false;

    bool netConnected         = false;
    bool netIsWifi            = false;
    std::wstring netName;               // SSID or "Ethernet"
    bool wifiAvailable        = false;
    bool wifiEnabled          = false;
    bool btAvailable          = false;
    bool btEnabled            = false;

    bool brightnessSupported  = false;
    float brightnessPercent   = 100.0f; // 0..100

    bool nightLightEnabled    = false;
    bool nightLightSupported  = true;

    uint64_t uptimeSeconds    = 0;
    std::wstring userName;
    std::wstring computerName;
};

struct WorkspaceInfo {
    int count                  = 4;
    int current                = 0;
    std::vector<bool> occupied;        // length == count
    std::wstring activeTitle;
    std::wstring activeExe;
    HICON activeIconHandle     = nullptr;
    HWND activeHwnd            = nullptr;
};

struct WindowItem {
    HWND hwnd                  = nullptr;
    std::wstring title;
    std::wstring appName;
    std::wstring exePath;
    HICON iconHandle           = nullptr;
    int desktopIndex           = 0;
    bool isCurrentDesktop      = true;
    bool minimized             = false;
    bool active                = false;
};

struct AudioInfo {
    float volume               = 0.5f;  // 0..1
    bool muted                 = false;
    std::wstring deviceName;
};

struct MediaInfo {
    bool available             = false;
    bool playing               = false;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring sourceApp;
    double positionSec         = 0.0;
    double durationSec         = 0.0;
};

struct WeatherInfo {
    bool available             = false;
    bool loading               = false;
    float tempC                = 0.0f;
    float feelsLikeC           = 0.0f;
    float highC                = 0.0f;
    float lowC                 = 0.0f;
    int humidity               = 0;
    float windKmh              = 0.0f;
    std::wstring condition;
    WeatherIconKind iconKind   = WeatherIconKind::Unknown;
    std::wstring city;
    uint64_t updatedAtMs       = 0;
};

struct AppEntry {
    std::wstring name;
    std::wstring path;
    std::wstring args;
    std::wstring category;
    int launchCount            = 0;
    bool isCommand             = false;
    bool isMath                = false;
    HICON iconHandle           = nullptr;
    int matchScore             = 0;
    std::vector<int> matchIndices;
};

struct ToastItem {
    int id                     = 0;
    std::wstring title;
    std::wstring body;
    ToastKind kind             = ToastKind::Info;
    uint64_t createdAtMs       = 0;
    uint64_t durationMs        = 4000;
    float progress             = 0.0f;  // 0..1 remaining or elapsed
    float enterT               = 0.0f;  // animation helper (owned by ToastsModule)
    bool dismissing            = false;
};

struct DockItem {
    std::wstring name;
    std::wstring path;
    std::wstring args;
    HICON iconHandle           = nullptr;
    bool running               = false;
    bool active                = false;
    HWND lastHwnd              = nullptr;
    std::vector<HWND> hwnds;
};

struct TrayIconItem {
    HWND hwnd                  = nullptr;
    UINT uid                   = 0;
    UINT callbackMsg           = 0;
    HICON icon                 = nullptr;
    std::wstring tooltip;
    std::wstring exePath;
    bool overflow              = false;
};

struct NotificationItem {
    int id                     = 0;
    std::wstring app;
    std::wstring title;
    std::wstring body;
    ToastKind kind             = ToastKind::Info;
    uint64_t timestampMs       = 0;
    bool read                  = false;
};

struct OsdState {
    OsdKind kind               = OsdKind::Volume;
    float value                = 0.0f;  // 0..1
    bool muted                 = false;
    bool active                = false;
    uint64_t hideAtMs          = 0;
};

struct AppState {
    ShellConfig config;
    Palette palette;
    Palette targetPalette;

    float monitorW             = 1920.0f;
    float monitorH             = 1080.0f;
    float dpiScale             = 1.0f;

    bool shellVisible          = true;
    bool fullscreenHidden      = false;
    DrawerId activeDrawer      = DrawerId::None;

    bool dnd                   = false;
    bool keepAwake             = false;
    bool isDark                = true;
    bool taskbarHidden         = false;
    bool tilingEnabled         = false;
    int tiledWindowCount       = 0;
    bool autoStart             = false;
    bool isElevated            = false;
    float seedHue              = 230.0f;
    bool usingWallpaperSeed    = false;

    SysMetrics sys;
    std::vector<NetworkConnection> networks;
    WorkspaceInfo ws;
    std::vector<WindowItem> windows;
    int altTabSelectedIndex    = 0;
    bool altTabAllDesktops     = true;
    int altTabDesktopFilter    = -1;   // -1 = all, 0..N-1 = specific desktop
    std::vector<std::wstring> desktopNames;
    AudioInfo audio;
    MediaInfo media;
    WeatherInfo weather;
    std::vector<AppEntry> apps;
    std::vector<DockItem> dockItems;
    std::vector<TrayIconItem> trayIcons;
    std::vector<NotificationItem> notifications;
    int unreadNotifications    = 0;
    bool isOnDesktop           = false;
    bool dashboardVisible      = false;
    std::vector<ToastItem> toasts;
    OsdState osd;

    double nowSec              = 0.0;
    uint64_t nowMs             = 0;
    float hoverX               = -1.0f;
    float hoverY               = -1.0f;

    // Callbacks wired by main.cpp
    std::function<void(const Action&)> dispatch;
    std::function<void()> requestRedraw;
    std::function<void()> requestAnimTick;

    void emit(const Action& a) const {
        if (dispatch) dispatch(a);
    }
    void redraw() const {
        if (requestRedraw) requestRedraw();
    }
    void animTick() const {
        if (requestAnimTick) requestAnimTick();
    }
};

// ============================================================================
// RenderCtx (Implemented in src/core/draw_surface.cpp via Direct2D/DirectWrite)
// ============================================================================

struct RenderCtxImpl;

class RenderCtx {
public:
    RenderCtx() = default;
    ~RenderCtx() = default;

    RenderCtx(const RenderCtx&) = delete;
    RenderCtx& operator=(const RenderCtx&) = delete;

    // Primitives
    void fillRect(const Rect& r, const Color& col);
    void strokeRect(const Rect& r, float strokeWidth, const Color& col);
    void fillRoundedRect(const Rect& r, float radius, const Color& col);
    void fillRoundedRect(const Rect& r, float rx, float ry, const Color& col);
    void strokeRoundedRect(const Rect& r, float radius, float strokeWidth, const Color& col);
    void fillLine(Vec2 a, Vec2 b, float strokeWidth, const Color& col, bool roundCap = true);
    void fillVerticalGradientRect(const Rect& r, const Color& topCol, const Color& bottomCol);
    void fillRadialGlow(float cx, float cy, float radius, const Color& innerCol, const Color& outerCol);
    void strokePolyline(const Vec2* pts, size_t count, float strokeWidth, const Color& col, bool roundCap = true);
    void fillWaveArea(const Vec2* ridgePts, size_t count, float bottomY,
                      const Color& topCol, const Color& bottomCol);

    void fillCircle(float cx, float cy, float radius, const Color& col);
    void strokeCircle(float cx, float cy, float radius, float strokeWidth, const Color& col);

    // Circular arc gauge (angles in degrees, 0 = 12 o'clock / top, clockwise positive)
    void strokeArc(float cx, float cy, float radius, float startDeg, float sweepDeg,
                   float strokeWidth, const Color& col, bool roundCap = true);

    // Signature WinLite++ concave (inverted quarter-circle) fillet!
    // Corner indicates which corner of the r x r square is FILLED (solid corner).
    // e.g. Corner::TL fills the top-left corner and curves concavely toward bottom-right.
    void fillConcaveFillet(float x, float y, float r, Corner solidCorner, const Color& col);

    // Single hollow screen frame with rounded inner cutout
    void drawFrameWithCutout(float w, float h, float thickness, float innerRounding, const Color& col);

    // Convenience UI helpers
    void fillPillToggle(const Rect& r, float progress, const Color& trackOff, const Color& trackOn,
                        const Color& knobOff, const Color& knobOn);
    void fillLinearBar(const Rect& r, float value01, const Color& trackCol, const Color& fillCol,
                       float radius = -1.0f);
    void fillVerticalBar(const Rect& r, float value01, const Color& trackCol, const Color& fillCol,
                         float radius = -1.0f);

    // Text & measurement (Inter -> Segoe UI, Consolas, Segoe MDL2 Assets)
    void drawText(const std::wstring& text, const Rect& r, float size,
                  FontWeight weight, const Color& col,
                  HAlign hAlign = HAlign::Left, VAlign vAlign = VAlign::Center,
                  FontFamily family = FontFamily::Sans,
                  bool ellipsis = true, bool tabularNums = false);

    Vec2 measureText(const std::wstring& text, float size,
                     FontWeight weight = FontWeight::Regular,
                     FontFamily family = FontFamily::Sans);

    void drawIconGlyph(wchar_t glyph, const Rect& r, float size, const Color& col,
                       HAlign hAlign = HAlign::Center, VAlign vAlign = VAlign::Center);

    // Crisp vector icons (avoids missing glyph tofu)
    void drawBrandIcon(BrandIcon icon, const Rect& r, const Color& col);
    void drawWeatherIcon(WeatherIconKind kind, const Rect& r, const Color& primary, const Color& accent);
    void drawMediaIcon(MediaIconKind kind, const Rect& r, const Color& col);

    // Cached HICON -> ID2D1Bitmap drawing
    void drawHIcon(HICON hIcon, const Rect& r, float alpha = 1.0f);

    // Clip & Transform stack
    void pushClipRect(const Rect& r);
    void popClipRect();
    void pushClipRounded(const Rect& r, float radius);
    void popClip();

    void pushTranslate(float dx, float dy);
    void pushScale(float sx, float sy, float cx = 0.0f, float cy = 0.0f);
    void pushRotate(float degrees, float cx, float cy);
    void pushOpacity(float alpha);
    void popOpacity();
    void popTransform();

    // Soft elevated drop shadow approximation (lightweight layered rounded rects, GT 710 friendly)
    void drawSoftShadow(const Rect& r, float radius, float spread = 10.0f, float alpha = 0.25f);

    // Surface info
    float width() const noexcept;
    float height() const noexcept;
    float dpiScale() const noexcept;

    // Internal handle (set exclusively by DrawSurface)
    RenderCtxImpl* impl() const noexcept { return impl_; }
    void setImpl(RenderCtxImpl* p) noexcept { impl_ = p; }

private:
    RenderCtxImpl* impl_ = nullptr;
};

// ============================================================================
// Common Segoe MDL2 Assets Codepoints (verified installed on Win10 19044)
// ============================================================================

namespace icons {
    inline constexpr wchar_t Search        = L'\uE721';
    inline constexpr wchar_t Close         = L'\uE711';
    inline constexpr wchar_t CheckMark     = L'\uE73E';
    inline constexpr wchar_t ChevronRight  = L'\uE76C';
    inline constexpr wchar_t ChevronLeft   = L'\uE76B';
    inline constexpr wchar_t ChevronUp     = L'\uE70E';
    inline constexpr wchar_t ChevronDown   = L'\uE70D';
    inline constexpr wchar_t Settings      = L'\uE713';
    inline constexpr wchar_t Wifi          = L'\uE701';
    inline constexpr wchar_t WifiOff       = L'\uF384';
    inline constexpr wchar_t Ethernet      = L'\uE839';
    inline constexpr wchar_t Bluetooth     = L'\uE702';
    inline constexpr wchar_t Volume3       = L'\uE995';
    inline constexpr wchar_t Volume2       = L'\uE994';
    inline constexpr wchar_t Volume1       = L'\uE993';
    inline constexpr wchar_t Volume0       = L'\uE992';
    inline constexpr wchar_t Mute          = L'\uE74F';
    inline constexpr wchar_t Brightness    = L'\uE706';
    inline constexpr wchar_t QuietHours    = L'\uE708'; // Moon / DND / Dark
    inline constexpr wchar_t DarkMode      = L'\uE708';
    inline constexpr wchar_t LightMode     = L'\uE706';
    inline constexpr wchar_t Coffee        = L'\uE7C8'; // Keep awake (fallback Lightbulb/Timer)
    inline constexpr wchar_t Timer         = L'\uE916';
    inline constexpr wchar_t Power         = L'\uE7E8';
    inline constexpr wchar_t Lock          = L'\uE72E';
    inline constexpr wchar_t SignOut       = L'\uF3B1';
    inline constexpr wchar_t Refresh       = L'\uE72C';
    inline constexpr wchar_t Sleep         = L'\uE708';
    inline constexpr wchar_t Restart       = L'\uE777';
    inline constexpr wchar_t Battery       = L'\uE83F';
    inline constexpr wchar_t BatteryCharge = L'\uE83E';
    inline constexpr wchar_t Play          = L'\uE768';
    inline constexpr wchar_t Pause         = L'\uE769';
    inline constexpr wchar_t Previous      = L'\uE892';
    inline constexpr wchar_t Next          = L'\uE893';
    inline constexpr wchar_t Music         = L'\uEC4F';
    inline constexpr wchar_t Calendar      = L'\uE787';
    inline constexpr wchar_t Cpu           = L'\uE950';
    inline constexpr wchar_t Memory        = L'\uE964';
    inline constexpr wchar_t Disk          = L'\uEDA2';
    inline constexpr wchar_t Info          = L'\uE946';
    inline constexpr wchar_t Warning       = L'\uE7BA';
    inline constexpr wchar_t Error         = L'\uEA39';
    inline constexpr wchar_t Taskbar       = L'\uE737';
    inline constexpr wchar_t Border        = L'\uE740';
    inline constexpr wchar_t Wallpaper     = L'\uEB9F';
    inline constexpr wchar_t Calculator    = L'\uE8EF';
    inline constexpr wchar_t Terminal      = L'\uE756';
    inline constexpr wchar_t Apps          = L'\uE71D';
    inline constexpr wchar_t User          = L'\uE77B';
    inline constexpr wchar_t Globe         = L'\uE774';
    inline constexpr wchar_t Bell          = L'\uEA8F';
    inline constexpr wchar_t BellOff       = L'\uE7ED';
    inline constexpr wchar_t Shield        = L'\uEA18';
} // namespace icons

// ============================================================================
// UI Module Base Interface (for Bar, Drawers, Overlays)
// ============================================================================

class IUiModule {
public:
    virtual ~IUiModule() = default;

    // Update layout rects when screen size / config changes
    virtual void layout(const AppState& state) {}

    // Advance animations; returns true if still animating (keeps frame loop ticking)
    virtual bool update(float dt, const AppState& state) { return false; }

    // Draw into local coordinates of the surface passed in
    virtual void render(RenderCtx& ctx, const AppState& state) = 0;

    // Optional lifecycle hooks for drawers
    virtual void onOpen(const AppState& state) {}
    virtual void onClose() {}

    // Input (coordinates are in module/surface local space)
    virtual bool onMouseMove(float x, float y, const AppState& state) { return false; }
    virtual void onMouseLeave() {}
    virtual bool onMouseDown(float x, float y, int button, const AppState& state) { return false; }
    virtual bool onMouseUp(float x, float y, int button, const AppState& state) { return false; }
    virtual bool onMouseWheel(float x, float y, float delta, const AppState& state) { return false; }
    virtual bool onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) { return false; }
    virtual bool onChar(wchar_t ch, const AppState& state) { return false; }

    // Current desired rectangle in screen coordinates (for DrawerWindow sizing / fillets)
    virtual Rect getBounds(const AppState& state) const { return {}; }
    virtual bool wantsFocus() const { return false; }
};

// ============================================================================
// Forward Module & Service Entry Declarations
// ============================================================================

// Modules (src/modules/) — [worker: bar-and-drawers-left]
//   bar.hpp           -> class BarModule : public IUiModule
//   dashboard.hpp     -> class DashboardModule : public IUiModule
//   launcher.hpp      -> class LauncherModule : public IUiModule

// Overlays (src/overlays/) — [worker: overlays-and-controls]
//   controlcenter.hpp -> class ControlCenterModule : public IUiModule
//   session.hpp       -> class SessionModule : public IUiModule
//   osd.hpp           -> class OsdModule : public IUiModule
//   toasts.hpp        -> class ToastsModule : public IUiModule

// Platform (src/platform/) — [worker: win-services]
//   audio.hpp         -> class AudioService
//   workspaces.hpp    -> class WorkspaceService
//   sysinfo.hpp       -> class SysInfoService
//   apps.hpp          -> class AppIndexer
//   power.hpp         -> namespace power { lock/sleep/signOut/restart/shutdown/hideTaskbar/showTaskbar/isFullscreenActive/setKeepAwake/... }
//   media.hpp         -> class MediaService, class WeatherService

} // namespace winlite

#include "common.hpp"
#include "core/anim.hpp"
#include "core/config.hpp"
#include "core/draw_surface.hpp"
#include "core/geometry.hpp"
#include "core/theme.hpp"
#include "hook/taskbar_hook_ipc.hpp"
#include "modules/bar.hpp"
#include "modules/dashboard.hpp"
#include "modules/launcher.hpp"
#include "overlays/alttab.hpp"
#include "overlays/controlcenter.hpp"
#include "overlays/dock.hpp"
#include "overlays/notifications.hpp"
#include "overlays/osd.hpp"
#include "overlays/session.hpp"
#include "overlays/toasts.hpp"
#include "overlays/tray_popup.hpp"
#include "platform/apps.hpp"
#include "platform/audio.hpp"
#include "platform/media.hpp"
#include "platform/notifications.hpp"
#include "platform/power.hpp"
#include "platform/sysinfo.hpp"
#include "platform/tray.hpp"
#include "platform/wm.hpp"
#include "platform/workspaces.hpp"

#include <dwmapi.h>
#include <knownfolders.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace winlite {

namespace {

// ============================================================================
// Constants & Window Messages
// ============================================================================

constexpr wchar_t kMutexName[]     = L"Local\\WinLitePPShellMutex";
constexpr wchar_t kMsgClass[]      = L"WinLitePPMsgWnd";
constexpr wchar_t kFrameClass[]    = L"WinLitePPFrameWnd";
constexpr wchar_t kBarClass[]      = L"WinLitePPBarWnd";
constexpr wchar_t kDrawerClass[]   = L"WinLitePPDrawerWnd";
constexpr wchar_t kPassiveClass[]  = L"WinLitePPPassiveWnd";
constexpr wchar_t kDockClass[]     = L"WinLitePPDockWnd";
constexpr wchar_t kDashClass[]     = L"WinLitePPDashWnd";

constexpr UINT_PTR kTimerMetrics        = 1;
constexpr UINT_PTR kTimerEdge           = 2;
constexpr UINT_PTR kTimerRefreshWins    = 3;
constexpr UINT_PTR kTimerShellBootBurst = 4;
constexpr UINT_PTR kTimerWmSettle       = 5;
constexpr UINT_PTR kTimerAppsRescan     = 6;

constexpr UINT WM_APP_AUDIO            = WM_APP + 1;
constexpr UINT WM_APP_WORKSPACES       = WM_APP + 2;
constexpr UINT WM_APP_APPS_READY       = WM_APP + 3;
constexpr UINT WM_APP_MEDIA            = WM_APP + 4;
constexpr UINT WM_APP_WEATHER          = WM_APP + 5;
constexpr UINT WM_APP_THEME_READY      = WM_APP + 6;
constexpr UINT WM_APP_ALTTAB_STEP      = WM_APP + 7;
constexpr UINT WM_APP_ALTTAB_COMMIT    = WM_APP + 8;
constexpr UINT WM_APP_WIN_TAP          = WM_APP + 9;
constexpr UINT WM_APP_ALTTAB_CANCEL    = WM_APP + 10;
constexpr UINT WM_APP_APPBAR           = WM_APP + 11;
constexpr UINT WM_APP_VOLUME_KEY       = WM_APP + 12;
constexpr UINT WM_APP_WIN_COMBO        = WM_APP + 13;
constexpr UINT WM_APP_NETWORKS_READY   = WM_APP + 14;
constexpr UINT WM_APP_FULLSCREEN_CHECK = WM_APP + 15;
constexpr UINT WM_APP_SHELL_BOOT_HIDE  = WM_APP + 16;
constexpr UINT WM_APP_WM_STATE         = WM_APP + 17;
constexpr UINT WM_APP_TILING_TOGGLE    = WM_APP + 18;
constexpr UINT WM_APP_DESKTOP_SWITCH   = WM_APP + 19;
constexpr UINT WM_APP_APPS_CHANGED     = WM_APP + 20;
constexpr UINT WM_APP_WINDOWS_NOTIF    = WM_APP + 21;

constexpr int kHotkeyLauncher        = 101;
constexpr int kHotkeyDashboard       = 102;
constexpr int kHotkeyControlCenter   = 103;
constexpr int kHotkeySession         = 104;
constexpr int kHotkeyToggleShell     = 105;
constexpr int kHotkeyExitShell       = 106;
constexpr int kHotkeyFocusBar        = 107;
constexpr int kHotkeyFocusTray       = 108;
constexpr int kHotkeyControlCenterA  = 109;
constexpr int kHotkeyLauncherS       = 110;
constexpr int kHotkeyAltTabSticky    = 111;
constexpr int kHotkeyToggleTiling    = 112;
constexpr int kHotkeyDesktopBase     = 120; // 120..128 for Alt+1..9

constexpr ULONG_PTR kCopyDataCmdId   = 0xCAE10001;
constexpr ULONG_PTR kInjectedExtra   = 0xCAE100FF;
constexpr WORD kMaskVirtualKey       = 0xE8; // Unassigned VK used to cancel Start Menu cleanly

// ============================================================================
// Lightweight Lock-Free Flags for Low-Level Keyboard Hook
// ============================================================================

std::atomic<HWND> g_hookMsgHwnd{ nullptr };
std::atomic<bool> g_hookCustomAltTab{ true };
std::atomic<bool> g_hookTaskbarHidden{ false };
std::atomic<bool> g_hookSuppressWinShell{ true };
std::atomic<bool> g_hookSuppressVolOsd{ true };
std::atomic<bool> g_hookDockWinHotkeys{ true };
std::atomic<bool> g_hookAltTabActive{ false };
std::atomic<bool> g_hookAltTabPending{ false };
std::atomic<bool> g_hookAltTabSticky{ false };
std::atomic<bool> g_hookWinDown{ false };
std::atomic<bool> g_hookWinComboUsed{ false };
std::atomic<bool> g_hookAltDown{ false };
std::atomic<bool> g_hookFullscreenHidden{ false };
std::atomic<UINT> g_hookToggleTilingMods{ MOD_WIN | MOD_SHIFT };
std::atomic<UINT> g_hookToggleTilingVk{ 'T' };
std::atomic<bool> g_hookToggleTilingDown{ false };
std::atomic<uint8_t> g_hookDesktopSwitchDown{ 0 };
std::atomic<bool> g_fsAutoHideEnabled{ true };
std::atomic<bool> g_fsCheckPending{ false };
std::atomic<HWND> g_fsEventMsgHwnd{ nullptr };
std::atomic<bool> g_shellBootHideActive{ false };
std::atomic<uint64_t> g_hookUiHeartbeatMs{ 0 };

bool isTrayWindowClass(HWND hwnd) {
    wchar_t cls[64]{};
    int len = GetClassNameW(hwnd, cls, 64);
    if (len <= 0) return false;
    return wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

void CALLBACK ShellBootWinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                    LONG idObject, LONG idChild, DWORD, DWORD) {
    if (!g_shellBootHideActive.load(std::memory_order_relaxed)) return;
    if (event != EVENT_OBJECT_CREATE && event != EVENT_OBJECT_SHOW) return;
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) return;
    if (!isTrayWindowClass(hwnd)) return;

    ShowWindowAsync(hwnd, SW_HIDE);
    if (HWND target = g_fsEventMsgHwnd.load(std::memory_order_relaxed)) {
        PostMessageW(target, WM_APP_SHELL_BOOT_HIDE, 0, 0);
    }
}

void launchExplorerIfNeeded() {
    if (FindWindowW(L"Shell_TrayWnd", nullptr) != nullptr) return;
    wchar_t winDir[MAX_PATH]{};
    UINT n = GetWindowsDirectoryW(winDir, MAX_PATH);
    std::wstring explorerPath = (n > 0 && n < MAX_PATH)
        ? (std::wstring(winDir) + L"\\explorer.exe")
        : L"C:\\Windows\\explorer.exe";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + explorerPath + L"\"";
    if (CreateProcessW(explorerPath.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                       0, nullptr, (n > 0 && n < MAX_PATH) ? winDir : nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else {
        ShellExecuteW(nullptr, L"open", explorerPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void CALLBACK FullscreenWinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                     LONG idObject, LONG idChild, DWORD, DWORD) {
    if (!g_fsAutoHideEnabled.load(std::memory_order_relaxed)) return;
    HWND target = g_fsEventMsgHwnd.load(std::memory_order_relaxed);
    if (!target) return;
    if (event == EVENT_OBJECT_LOCATIONCHANGE) {
        if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) return;
        if (hwnd != GetForegroundWindow()) return;
    }
    if (!g_fsCheckPending.exchange(true, std::memory_order_acq_rel)) {
        PostMessageW(target, WM_APP_FULLSCREEN_CHECK, 0, 0);
    }
}

void sendMaskKey() {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = kMaskVirtualKey;
    inputs[0].ki.dwExtraInfo = kInjectedExtra;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = kMaskVirtualKey;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[1].ki.dwExtraInfo = kInjectedExtra;
    SendInput(2, inputs, sizeof(INPUT));
}

LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode != HC_ACTION || !lp) {
        return CallNextHookEx(nullptr, nCode, wp, lp);
    }

    const auto* kbd = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
    if (kbd->dwExtraInfo == kInjectedExtra) {
        return CallNextHookEx(nullptr, nCode, wp, lp);
    }

    const bool isDown = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
    const bool isUp   = (wp == WM_KEYUP || wp == WM_SYSKEYUP);
    const DWORD vk    = kbd->vkCode;
    HWND target       = g_hookMsgHwnd.load(std::memory_order_relaxed);

    // Safety bypass: if the UI thread hasn't ticked in >250ms, never swallow or stall input!
    // (Wait: while idle sleeping in GetMessageW, timer ticks run every 200ms and refresh heartbeat.)
    const uint64_t hb = g_hookUiHeartbeatMs.load(std::memory_order_relaxed);
    if (hb != 0 && (GetTickCount64() - hb) > 1500) {
        return CallNextHookEx(nullptr, nCode, wp, lp);
    }

    // Track Alt modifier state
    if (vk == VK_LMENU || vk == VK_RMENU || vk == VK_MENU) {
        if (isDown) {
            g_hookAltDown.store(true, std::memory_order_relaxed);
        } else if (isUp) {
            g_hookAltDown.store(false, std::memory_order_relaxed);
            const bool wasPending = g_hookAltTabPending.exchange(false, std::memory_order_acq_rel);
            if ((g_hookAltTabActive.load(std::memory_order_acquire) || wasPending) &&
                !g_hookAltTabSticky.load(std::memory_order_relaxed) && target) {
                PostMessageW(target, WM_APP_ALTTAB_COMMIT, 0, 0);
            }
        }
        return CallNextHookEx(nullptr, nCode, wp, lp);
    }

    // While hidden for a fullscreen app, let Windows handle Win-key shortcuts natively
    // so games/video players never get trapped or interrupted; custom Alt+Tab remains active below.
    const bool fsHidden = g_hookFullscreenHidden.load(std::memory_order_relaxed);

    // Always intercept Win+Shift+1/2/3 desktop switching and the tiling toggle hotkey
    // (when bound with MOD_WIN) even while hidden for fullscreen apps.
    if (target) {
        const UINT ttMods = g_hookToggleTilingMods.load(std::memory_order_relaxed);
        const UINT ttVk   = g_hookToggleTilingVk.load(std::memory_order_relaxed);
        if (isUp && ttVk != 0 && vk == ttVk) {
            g_hookToggleTilingDown.store(false, std::memory_order_relaxed);
        }
        if (isUp && vk >= '1' && vk <= '3') {
            const uint8_t bit = static_cast<uint8_t>(1u << (vk - '1'));
            g_hookDesktopSwitchDown.fetch_and(static_cast<uint8_t>(~bit), std::memory_order_relaxed);
        }
        if (isDown) {
            const bool winHeldNow   = g_hookWinDown.load(std::memory_order_relaxed) ||
                                      ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
                                      ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
            const bool shiftHeldNow = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool ctrlHeldNow  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool altHeldNow   = g_hookAltDown.load(std::memory_order_relaxed) ||
                                      ((kbd->flags & LLKHF_ALTDOWN) != 0) ||
                                      ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);

            if (winHeldNow && shiftHeldNow && !ctrlHeldNow && !altHeldNow &&
                vk >= '1' && vk <= '3') {
                const uint8_t bit = static_cast<uint8_t>(1u << (vk - '1'));
                g_hookWinComboUsed.store(true, std::memory_order_relaxed);
                if ((g_hookDesktopSwitchDown.fetch_or(bit, std::memory_order_relaxed) & bit) == 0) {
                    sendMaskKey();
                    PostMessageW(target, WM_APP_DESKTOP_SWITCH, static_cast<WPARAM>(vk - '1'), 0);
                }
                return 1;
            }

            if ((ttMods & MOD_WIN) != 0 && ttVk != 0 && vk == ttVk &&
                winHeldNow &&
                shiftHeldNow == ((ttMods & MOD_SHIFT) != 0) &&
                ctrlHeldNow  == ((ttMods & MOD_CONTROL) != 0) &&
                altHeldNow   == ((ttMods & MOD_ALT) != 0)) {
                g_hookWinComboUsed.store(true, std::memory_order_relaxed);
                if (!g_hookToggleTilingDown.exchange(true, std::memory_order_relaxed)) {
                    sendMaskKey();
                    PostMessageW(target, WM_APP_TILING_TOGGLE, 0, 0);
                }
                return 1;
            }
        }
    }

    // Custom desktop-linked Alt+Tab / Alt+Shift+Tab / Ctrl+Alt+Tab
    // Stay active over fullscreen apps so Alt+Tab never reverts to the native Windows switcher.
    if (vk == VK_TAB && isDown && target && g_hookCustomAltTab.load(std::memory_order_relaxed)) {
        const bool altHeld = ((kbd->flags & LLKHF_ALTDOWN) != 0) ||
                             ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
        if (!altHeld) {
            g_hookAltDown.store(false, std::memory_order_relaxed);
        }
        // Query physical Win key state directly so a stale g_hookWinDown (e.g. after
        // lock/UAC/fullscreen transitions) can never silently suppress custom Alt+Tab.
        const bool winHeld = ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
                             ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
        if (altHeld && !winHeld) {
            const bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool ctrlHeld  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            g_hookAltDown.store(true, std::memory_order_relaxed);
            if (ctrlHeld) {
                g_hookAltTabSticky.store(true, std::memory_order_relaxed);
                g_hookAltTabPending.store(false, std::memory_order_release);
            } else if (!g_hookAltTabActive.load(std::memory_order_acquire)) {
                g_hookAltTabPending.store(true, std::memory_order_release);
            }
            PostMessageW(target, WM_APP_ALTTAB_STEP,
                         static_cast<WPARAM>(shiftHeld ? -1 : 1),
                         static_cast<LPARAM>(ctrlHeld ? 1 : 0));
            return 1; // Swallow so Windows default switcher doesn't flicker behind us
        }
    }

    // Cancel Alt+Tab cleanly on Escape if active or opening
    if (vk == VK_ESCAPE && isDown && target &&
        (g_hookAltTabActive.load(std::memory_order_acquire) ||
         g_hookAltTabPending.load(std::memory_order_acquire))) {
        g_hookAltTabPending.store(false, std::memory_order_release);
        PostMessageW(target, WM_APP_ALTTAB_CANCEL, 0, 0);
        return 1;
    }

    // Suppress Windows native volume flyout (hardware media keys -> WinLite++ OSD)
    if (g_hookSuppressVolOsd.load(std::memory_order_relaxed) && target &&
        (vk == VK_VOLUME_UP || vk == VK_VOLUME_DOWN || vk == VK_VOLUME_MUTE)) {
        if (isDown) {
            PostMessageW(target, WM_APP_VOLUME_KEY, static_cast<WPARAM>(vk), 0);
        }
        return 1;
    }

    // Win modifier & shell combos (Win+A/N/S, Win+1..9 Dock, bare Win tap -> Launcher)
    const bool interceptWin = !fsHidden &&
                              (g_hookTaskbarHidden.load(std::memory_order_relaxed) ||
                               g_hookSuppressWinShell.load(std::memory_order_relaxed) ||
                               g_hookDockWinHotkeys.load(std::memory_order_relaxed));
    if (interceptWin && target) {
        if (vk == VK_LWIN || vk == VK_RWIN) {
            if (isDown) {
                if (!g_hookWinDown.load(std::memory_order_relaxed)) {
                    g_hookWinDown.store(true, std::memory_order_relaxed);
                    g_hookWinComboUsed.store(false, std::memory_order_relaxed);
                }
            } else if (isUp) {
                const bool wasDown = g_hookWinDown.exchange(false, std::memory_order_relaxed);
                const bool usedCombo = g_hookWinComboUsed.exchange(false, std::memory_order_relaxed);
                if (wasDown && !usedCombo &&
                    (g_hookTaskbarHidden.load(std::memory_order_relaxed) ||
                     g_hookSuppressWinShell.load(std::memory_order_relaxed))) {
                    sendMaskKey();
                    PostMessageW(target, WM_APP_WIN_TAP, 0, 0);
                }
            }
            return CallNextHookEx(nullptr, nCode, wp, lp);
        }

        if (isDown && g_hookWinDown.load(std::memory_order_relaxed)) {
            const bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool ctrlHeld  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool altHeld   = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;

            if (g_hookSuppressWinShell.load(std::memory_order_relaxed) && !ctrlHeld && !altHeld) {
                if ((vk == 'A' || vk == 'N' || vk == 'X') && !shiftHeld) {
                    g_hookWinComboUsed.store(true, std::memory_order_relaxed);
                    sendMaskKey();
                    PostMessageW(target, WM_APP_WIN_COMBO, static_cast<WPARAM>(vk), 0);
                    return 1;
                }
                if (vk == 'S' && !shiftHeld) { // Keep Win+Shift+S Snipping Tool 100% native!
                    g_hookWinComboUsed.store(true, std::memory_order_relaxed);
                    sendMaskKey();
                    PostMessageW(target, WM_APP_WIN_COMBO, static_cast<WPARAM>(vk), 0);
                    return 1;
                }
                if (vk == 'D' && shiftHeld) { // Win+Shift+D -> Dashboard (keeps bare Win+D native!)
                    g_hookWinComboUsed.store(true, std::memory_order_relaxed);
                    sendMaskKey();
                    PostMessageW(target, WM_APP_WIN_COMBO, static_cast<WPARAM>('D' | 0x100), 0);
                    return 1;
                }
            }

            if (g_hookDockWinHotkeys.load(std::memory_order_relaxed) && !ctrlHeld && !shiftHeld && !altHeld &&
                vk >= '1' && vk <= '9') {
                g_hookWinComboUsed.store(true, std::memory_order_relaxed);
                sendMaskKey();
                PostMessageW(target, WM_APP_WIN_COMBO, static_cast<WPARAM>(vk), 0);
                return 1;
            }

            g_hookWinComboUsed.store(true, std::memory_order_relaxed);
        }
    } else if (vk == VK_LWIN || vk == VK_RWIN) {
        if (isDown) g_hookWinDown.store(true, std::memory_order_relaxed);
        if (isUp)   g_hookWinDown.store(false, std::memory_order_relaxed);
    }

    return CallNextHookEx(nullptr, nCode, wp, lp);
}

// ============================================================================
// Global Shell Instance State
// ============================================================================

struct ShellApp {
    HINSTANCE hInstance = nullptr;
    HANDLE mutex = nullptr;
    UINT taskbarCreatedMsg = 0;
    UINT remoteWinTapMsg = 0;
    UINT remoteAltTabMsg = 0;
    HHOOK kbdHook = nullptr;
    HWINEVENTHOOK fsEventHookFg  = nullptr;
    HWINEVENTHOOK fsEventHookLoc = nullptr;
    HWINEVENTHOOK fsEventHookMin = nullptr;
    HWINEVENTHOOK shellBootHook  = nullptr;
    bool pendingTaskbarHide      = false;
    uint64_t shellBootDeadlineMs = 0;
    uint64_t lastWinTapMs        = 0;

    // Windows
    HWND msgHwnd     = nullptr;
    HWND frameHwnd   = nullptr;
    HWND barHwnd     = nullptr;
    HWND drawerHwnd  = nullptr;
    HWND passiveHwnd = nullptr;
    HWND dockHwnd    = nullptr;
    HWND dashHwnd    = nullptr;
    HWND dockAppBarHwnd = nullptr;
    bool appBarRegistered = false;
    RECT lastAppBarRc{};
    bool dockAppBarRegistered = false;
    RECT lastDockAppBarRc{};

    // Graphics
    GraphicsDevice gfx;
    DrawSurface frameSurface;
    DrawSurface barSurface;
    DrawSurface drawerSurface;
    DrawSurface passiveSurface;
    DrawSurface dockSurface;
    DrawSurface dashSurface;

    // Platform services
    AudioService audio;
    WorkspaceService workspaces;
    WmService wm;
    GUID lastDesktopId{};
    SysInfoService sysinfo;
    AppIndexService apps;
    PowerService power;
    MediaService media;
    WeatherService weather;
    WindowsNotificationService winNotifs;
    TrayService tray;

    // UI modules
    BarModule bar;
    DashboardModule dashboard;
    LauncherModule launcher;
    ControlCenterModule controlCenter;
    SessionModule session;
    OsdModule osd;
    ToastsModule toasts;
    AltTabModule altTab;
    DockModule dock;
    NotificationsModule notifications;
    TrayPopupModule trayPopup;

    // Shared runtime state
    AppState state;
    PaletteAnimator paletteAnim;
    Tween filletAnim{ 0.0f };

    // Dirty flags & animation state
    bool dirtyFrame   = true;
    bool dirtyBar     = true;
    bool dirtyDrawer  = false;
    bool dirtyPassive = false;
    bool dirtyDock    = false;
    bool dirtyDash    = false;
    bool animating    = false;
    bool quitting     = false;
    bool barMouseTracked    = false;
    bool drawerMouseTracked = false;
    bool dockMouseTracked   = false;
    bool dockForceReveal    = false;
    uint64_t dockRevealHoverMs = 0;
    uint64_t dockLeaveMs    = 0;
    bool dashMouseTracked   = false;
    bool dashForceReveal    = false;
    bool dashForceHideOnDesktop = false;
    uint64_t dashRevealHoverMs = 0;
    uint64_t dashLeaveMs    = 0;
    uint64_t lastWeatherRefreshMs = 0;
    uint64_t lastAppsScanMs = 0;
    bool appsDirty          = false;
    std::vector<ULONG> appNotifyIds;
    bool barKbFocusActive   = false;

    // Toggle race guard when clicking Bar icon closes Drawer via WA_INACTIVE
    uint64_t lastDeactivateMs = 0;
    DrawerId lastDeactivateDrawer = DrawerId::None;
    uint64_t lastDrawerOpenMs = 0;
    bool openingDrawer = false;
    HWND lastAltTabPrevFg = nullptr;

    // Edge trigger dwell & bottom-edge Launcher auto-hide state
    DrawerId edgeHoverTarget = DrawerId::None;
    uint64_t edgeHoverStartMs = 0;
    bool launcherEdgeOpened = false;
    bool launcherClosing = false;
    uint64_t launcherLeaveMs = 0;

    // Toast & Notification id counters
    int nextToastId = 1;
    int nextNotifId = 1;

    // Track last applied Frame region fillet state so we only call SetWindowRgn on discrete changes
    int lastRegionThick = -1;
    int lastRegionBarW  = -1;
    int lastRegionRound = -1;
    DrawerId lastRegionDrawer = DrawerId::None;
    bool lastRegionHasFillets = false;

    // Track last Passive region signature
    Rect lastPassiveOsd{};
    Rect lastPassiveToast{};
    bool lastPassiveVisible = false;
    Rect lastDockPanelLocal{};
    bool lastDockRegionExpanded = false;
    bool lastDockRegionActive = false;
    Rect lastDashPanelLocal{};
    bool lastDashRegionActive = false;
    int lastDashX = -1;
    int lastDashY = -1;

    // Frame pacing & high-res fallback waitable timer (only created if DwmFlush misbehaves)
    float monitorRefreshHz = 60.0f;
    HANDLE paceTimer = nullptr;
    int fastFlushStreak = 0;

    // Async wallpaper theme result
    std::mutex themeMutex;
    bool pendingThemeValid = false;
    bool pendingThemeFromWall = false;
    float pendingThemeHue = 230.0f;
    float pendingThemeSat = 0.55f;
    std::atomic<bool> themeTaskRunning{ false };

    // Async network scan result
    std::mutex netMutex;
    std::vector<NetworkConnection> pendingNetworks;
    bool pendingNetworksValid = false;
    std::atomic<bool> netTaskRunning{ false };

    // Deferred audio OSD flag
    std::atomic<bool> pendingAudioOsd{ false };

    // Timing
    std::chrono::steady_clock::time_point startTime;
    std::chrono::steady_clock::time_point lastFrameTime;

    // Track drawer window bounds
    Rect activeDrawerRect{};
};

ShellApp* g_app = nullptr;

void unregisterAppBar(ShellApp& app);

// Emergency taskbar & appbar restore handler
void emergencyRestoreTaskbar() {
    if (g_app) {
        unregisterAppBar(*g_app);
        g_app->power.restoreTaskbar();
    }
}

BOOL WINAPI consoleCtrlHandler(DWORD) {
    emergencyRestoreTaskbar();
    return FALSE;
}

LONG WINAPI unhandledExceptionFilter(EXCEPTION_POINTERS*) {
    emergencyRestoreTaskbar();
    return EXCEPTION_CONTINUE_SEARCH;
}

// ============================================================================
// Helpers
// ============================================================================

uint64_t nowMs() {
    return GetTickCount64();
}

std::wstring trimCopy(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && iswspace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring lowerCopy(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

bool copyTextToClipboard(HWND hwnd, const std::wstring& text) {
    if (!OpenClipboard(hwnd)) return false;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hMem) {
        CloseClipboard();
        return false;
    }
    void* dst = GlobalLock(hMem);
    if (dst) {
        memcpy(dst, text.c_str(), bytes);
        GlobalUnlock(hMem);
        SetClipboardData(CF_UNICODETEXT, hMem);
    } else {
        GlobalFree(hMem);
    }
    CloseClipboard();
    return true;
}

IUiModule* getDrawerModule(ShellApp& app, DrawerId id) {
    switch (id) {
        case DrawerId::Dashboard:     return &app.dashboard;
        case DrawerId::Launcher:      return &app.launcher;
        case DrawerId::ControlCenter: return &app.controlCenter;
        case DrawerId::Session:       return &app.session;
        case DrawerId::AltTab:        return &app.altTab;
        case DrawerId::Notifications: return &app.notifications;
        case DrawerId::Tray:          return &app.trayPopup;
        case DrawerId::None:
        default:                      return nullptr;
    }
}

void syncHookFlags(ShellApp& app);

void enforceTaskbarIfActive(ShellApp& app) {
    if (app.pendingTaskbarHide && app.state.config.hideTaskbar) {
        if (app.power.setTaskbarHidden(true)) {
            app.state.taskbarHidden = app.power.isTaskbarHidden();
            if (app.state.taskbarHidden) {
                app.pendingTaskbarHide = false;
                syncHookFlags(app);
            }
        }
    }
    if (app.state.taskbarHidden &&
        (!app.state.fullscreenHidden || app.state.config.keepTaskbarHiddenInFullscreen)) {
        app.power.enforceTaskbarHidden();
    }
}

void stopShellBootBurst(ShellApp& app) {
    g_shellBootHideActive.store(false, std::memory_order_relaxed);
    if (app.msgHwnd) KillTimer(app.msgHwnd, kTimerShellBootBurst);
    if (app.shellBootHook) {
        UnhookWinEvent(app.shellBootHook);
        app.shellBootHook = nullptr;
    }
    app.shellBootDeadlineMs = 0;
}

int expectedPrimaryBarLeft(const ShellApp& app) {
    return static_cast<int>(std::round(
        geom::effectiveBorderThickness(app.state.config, false) +
        std::max(36.0f, app.state.config.barWidth)));
}

int expectedPrimaryDockRight(const ShellApp& app) {
    if (!app.state.config.dockEnabled || app.state.config.dockAutoHide) return 0;
    const float slot = std::clamp(app.state.config.dockIconSize, 28.0f, 56.0f);
    const float dockW = slot + 20.0f;
    return static_cast<int>(std::round(
        geom::effectiveBorderThickness(app.state.config, false) + dockW));
}

void nudgeZoomedWindowsOutFromBar(ShellApp& app) {
    if (!app.state.config.reserveWorkArea || !app.state.shellVisible || app.state.fullscreenHidden) {
        return;
    }
    const GUID curDesk = app.workspaces.getCurrentDesktopId();
    if (app.wm.doesDesktopHaveFullscreen(curDesk)) return;

    HMONITOR primaryMon = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(primaryMon, &mi)) return;

    const int minLeft = mi.rcMonitor.left + expectedPrimaryBarLeft(app);
    const int t = static_cast<int>(std::round(geom::effectiveBorderThickness(app.state.config, false)));
    const int dockRight = expectedPrimaryDockRight(app);
    const int maxRight = mi.rcMonitor.right - std::max(t, dockRight);
    RECT targetWork = mi.rcWork;
    if (targetWork.left < minLeft) targetWork.left = minLeft;
    if (targetWork.top < mi.rcMonitor.top + t) targetWork.top = mi.rcMonitor.top + t;
    if (targetWork.right > maxRight) targetWork.right = maxRight;
    if (targetWork.bottom > mi.rcMonitor.bottom - t) targetWork.bottom = mi.rcMonitor.bottom - t;

    struct Ctx {
        ShellApp* app;
        HMONITOR primaryMon;
        RECT work;
        DWORD ownPid;
        bool checkRight;
    } ctx{ &app, primaryMon, targetWork, GetCurrentProcessId(), dockRight > 0 };

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (!hwnd || !IsWindowVisible(hwnd) || IsIconic(hwnd) || !IsZoomed(hwnd)) return TRUE;
        if (IsHungAppWindow(hwnd)) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == c->ownPid) return TRUE;

        if (c->app->workspaces.isWindowCloakedForDesktop(hwnd)) return TRUE;

        // Only adjust normal overlapped maximized windows — never borderless/fullscreen windows
        const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        if ((style & WS_CAPTION) != WS_CAPTION || (style & WS_THICKFRAME) == 0 || (style & WS_POPUP) != 0) {
            return TRUE;
        }

        if (MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL) != c->primaryMon) return TRUE;

        RECT winRc{};
        if (!GetWindowRect(hwnd, &winRc)) return TRUE;
        RECT extRc = winRc;
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &extRc, sizeof(extRc)))) {
            extRc = winRc;
        }

        // Already clear of the left bar (and pinned right dock, if active)? Leave it untouched
        const bool overlapsLeft = extRc.left < c->work.left - 2;
        const bool overlapsRight = c->checkRight && (extRc.right > c->work.right + 2);
        if (!overlapsLeft && !overlapsRight) return TRUE;

        const int padL = extRc.left - winRc.left;
        const int padT = extRc.top - winRc.top;
        const int padR = winRc.right - extRc.right;
        const int padB = winRc.bottom - extRc.bottom;

        const int nx = c->work.left - padL;
        const int ny = c->work.top - padT;
        const int nw = (c->work.right - c->work.left) + padL + padR;
        const int nh = (c->work.bottom - c->work.top) + padT + padB;
        if (nw > 100 && nh > 100) {
            SetWindowPos(hwnd, nullptr, nx, ny, nw, nh,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
}

bool primaryWorkAreaLostBar(const ShellApp& app) {
    HMONITOR primaryMon = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(primaryMon, &mi)) return false;
    if (mi.rcWork.left < (mi.rcMonitor.left + expectedPrimaryBarLeft(app) - 1)) {
        return true;
    }
    const int dockRight = expectedPrimaryDockRight(app);
    if (dockRight > 0 && mi.rcWork.right > (mi.rcMonitor.right - dockRight + 1)) {
        return true;
    }
    return false;
}

void updateAppBarPos(ShellApp& app, bool force = false);

LRESULT CALLBACK DockAppBarWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_app && msg == WM_APP_APPBAR && wp == ABN_POSCHANGED) {
        updateAppBarPos(*g_app);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void ensureDockAppBarHwnd(ShellApp& app) {
    if (app.dockAppBarHwnd && IsWindow(app.dockAppBarHwnd)) return;
    static constexpr wchar_t kDockAppBarClass[] = L"WinLitePPDockAppBarWnd";
    static bool s_registered = false;
    if (!s_registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DockAppBarWndProc;
        wc.hInstance = app.hInstance;
        wc.lpszClassName = kDockAppBarClass;
        RegisterClassExW(&wc);
        s_registered = true;
    }
    app.dockAppBarHwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kDockAppBarClass, L"WinLitePPDockAppBar",
        WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, app.hInstance, nullptr);
}

void unregisterDockAppBar(ShellApp& app) {
    if (!app.dockAppBarRegistered || !app.dockAppBarHwnd) return;
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    abd.hWnd = app.dockAppBarHwnd;
    SHAppBarMessage(ABM_REMOVE, &abd);
    app.dockAppBarRegistered = false;
    app.lastDockAppBarRc = {};
}

void updateDockAppBarPos(ShellApp& app, bool force = false) {
    const int rightReserve = expectedPrimaryDockRight(app);
    if (!app.state.config.reserveWorkArea || rightReserve <= 0) {
        unregisterDockAppBar(app);
        return;
    }
    ensureDockAppBarHwnd(app);
    if (!app.dockAppBarHwnd) return;

    if (!app.dockAppBarRegistered) {
        APPBARDATA abd{};
        abd.cbSize = sizeof(abd);
        abd.hWnd = app.dockAppBarHwnd;
        abd.uCallbackMessage = WM_APP_APPBAR;
        if (!SHAppBarMessage(ABM_NEW, &abd)) return;
        app.dockAppBarRegistered = true;
        app.lastDockAppBarRc = {};
        force = true;
    }

    HMONITOR primaryMon = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT mr{ 0, 0, static_cast<LONG>(std::round(app.state.monitorW)), static_cast<LONG>(std::round(app.state.monitorH)) };
    if (GetMonitorInfoW(primaryMon, &mi)) {
        mr = mi.rcMonitor;
    }

    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    abd.hWnd = app.dockAppBarHwnd;
    abd.uEdge = ABE_RIGHT;
    abd.rc = RECT{ mr.right - rightReserve, mr.top, mr.right, mr.bottom };
    SHAppBarMessage(ABM_QUERYPOS, &abd);
    abd.rc.left = abd.rc.right - rightReserve;

    const bool rcChanged = (abd.rc.left != app.lastDockAppBarRc.left ||
                            abd.rc.top != app.lastDockAppBarRc.top ||
                            abd.rc.right != app.lastDockAppBarRc.right ||
                            abd.rc.bottom != app.lastDockAppBarRc.bottom);
    const bool lostRight = GetMonitorInfoW(primaryMon, &mi) &&
                           (mi.rcWork.right > (mr.right - rightReserve + 1));
    if (force || rcChanged || lostRight) {
        SHAppBarMessage(ABM_SETPOS, &abd);
        app.lastDockAppBarRc = abd.rc;
    }
}

void updateAppBarPos(ShellApp& app, bool force) {
    if (!app.appBarRegistered || !app.msgHwnd) return;
    static bool s_inUpdateAppBar = false;
    if (s_inUpdateAppBar) return;
    s_inUpdateAppBar = true;
    struct ReentryGuard { bool& f; ~ReentryGuard() { f = false; } } guard{ s_inUpdateAppBar };

    const int leftReserve = expectedPrimaryBarLeft(app);

    HMONITOR primaryMon = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT mr{ 0, 0, static_cast<LONG>(std::round(app.state.monitorW)), static_cast<LONG>(std::round(app.state.monitorH)) };
    if (GetMonitorInfoW(primaryMon, &mi)) {
        mr = mi.rcMonitor;
    }

    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    abd.hWnd = app.msgHwnd;
    abd.uEdge = ABE_LEFT;
    abd.rc = RECT{ mr.left, mr.top, mr.left + leftReserve, mr.bottom };
    SHAppBarMessage(ABM_QUERYPOS, &abd);
    abd.rc.right = abd.rc.left + leftReserve;

    const bool rcChanged = (abd.rc.left != app.lastAppBarRc.left ||
                            abd.rc.top != app.lastAppBarRc.top ||
                            abd.rc.right != app.lastAppBarRc.right ||
                            abd.rc.bottom != app.lastAppBarRc.bottom);
    const bool lostLeft = GetMonitorInfoW(primaryMon, &mi) &&
                          (mi.rcWork.left < (mr.left + leftReserve - 1));
    if (force || rcChanged || lostLeft) {
        SHAppBarMessage(ABM_SETPOS, &abd);
        app.lastAppBarRc = abd.rc;
    }
    updateDockAppBarPos(app, force);
    app.wm.onWorkAreaChanged();
}

void registerAppBar(ShellApp& app) {
    if (!app.state.config.reserveWorkArea || !app.msgHwnd) return;
    if (app.appBarRegistered) {
        updateAppBarPos(app, primaryWorkAreaLostBar(app));
        return;
    }
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    abd.hWnd = app.msgHwnd;
    abd.uCallbackMessage = WM_APP_APPBAR;
    if (SHAppBarMessage(ABM_NEW, &abd)) {
        app.appBarRegistered = true;
        app.lastAppBarRc = {};
        updateAppBarPos(app, true);
    }
}

void unregisterAppBar(ShellApp& app) {
    unregisterDockAppBar(app);
    if (!app.appBarRegistered || !app.msgHwnd) return;
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    abd.hWnd = app.msgHwnd;
    SHAppBarMessage(ABM_REMOVE, &abd);
    app.appBarRegistered = false;
    app.lastAppBarRc = {};
}

void syncDesktopNames(ShellApp& app) {
    int count = std::max(1, app.state.ws.count);
    if (static_cast<int>(app.state.desktopNames.size()) != count) {
        app.state.desktopNames.clear();
        for (int i = 0; i < count; ++i) {
            app.state.desktopNames.push_back(L"Desktop " + std::to_wstring(i + 1));
        }
    }
}

void syncHookFlags(ShellApp& app) {
    g_hookCustomAltTab.store(app.state.config.customAltTab, std::memory_order_relaxed);
    g_hookTaskbarHidden.store(app.state.taskbarHidden, std::memory_order_relaxed);
    g_hookSuppressWinShell.store(app.state.config.suppressWinShellKeys, std::memory_order_relaxed);
    g_hookSuppressVolOsd.store(app.state.config.suppressNativeVolumeOsd, std::memory_order_relaxed);
    g_hookDockWinHotkeys.store(app.state.config.dockWinHotkeys, std::memory_order_relaxed);
    g_hookAltTabActive.store(app.state.activeDrawer == DrawerId::AltTab, std::memory_order_relaxed);
    g_hookFullscreenHidden.store(app.state.fullscreenHidden, std::memory_order_relaxed);
    g_fsAutoHideEnabled.store(app.state.config.autoHideFullscreen, std::memory_order_relaxed);
    app.power.setAltTabHookEnabled(app.state.config.customAltTab);
}

void pinShellWindowsToAllDesktops(ShellApp& app) {
    if (app.frameHwnd)   app.workspaces.pinWindowToAllDesktops(app.frameHwnd);
    if (app.barHwnd)     app.workspaces.pinWindowToAllDesktops(app.barHwnd);
    if (app.drawerHwnd)  app.workspaces.pinWindowToAllDesktops(app.drawerHwnd);
    if (app.passiveHwnd) app.workspaces.pinWindowToAllDesktops(app.passiveHwnd);
    if (app.dockHwnd)    app.workspaces.pinWindowToAllDesktops(app.dockHwnd);
    if (app.dashHwnd)    app.workspaces.pinWindowToAllDesktops(app.dashHwnd);
}

void updateMonitorMetrics(ShellApp& app) {
    HMONITOR hMon = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) {
        app.state.monitorW = static_cast<float>(mi.rcMonitor.right - mi.rcMonitor.left);
        app.state.monitorH = static_cast<float>(mi.rcMonitor.bottom - mi.rcMonitor.top);
    } else {
        app.state.monitorW = static_cast<float>(GetSystemMetrics(SM_CXSCREEN));
        app.state.monitorH = static_cast<float>(GetSystemMetrics(SM_CYSCREEN));
    }

    UINT dpi = 96;
    using GetDpiForSystemFn = UINT(WINAPI*)();
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        auto fn = reinterpret_cast<GetDpiForSystemFn>(reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForSystem")));
        if (fn) dpi = fn();
    }
    app.state.dpiScale = std::max(1.0f, static_cast<float>(dpi) / 96.0f);

    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 30 && dm.dmDisplayFrequency <= 360) {
        app.monitorRefreshHz = static_cast<float>(dm.dmDisplayFrequency);
    } else {
        app.monitorRefreshHz = 60.0f;
    }
}

Rect barWindowRect(const ShellApp& app) {
    float t = geom::effectiveBorderThickness(app.state.config, app.state.fullscreenHidden);
    float w = std::max(36.0f, app.state.config.barWidth);
    return { t, t, w, std::max(1.0f, app.state.monitorH - t * 2.0f) };
}

void getActiveFilletInfo(const ShellApp& app, DrawerId& outId, Rect& outRect, float& outProgress) {
    if (app.state.activeDrawer != DrawerId::None && app.state.activeDrawer != DrawerId::AltTab) {
        outId = app.state.activeDrawer;
        outRect = app.activeDrawerRect;
        outProgress = (app.state.activeDrawer == DrawerId::Launcher)
            ? app.launcher.revealProgress()
            : app.filletAnim.value();
        return;
    }
    if (app.dashboard.isVisibleOrAnimating()) {
        outId = DrawerId::Dashboard;
        outRect = DashboardModule::getNominalBounds(app.state);
        outProgress = app.dashboard.revealProgress();
        return;
    }
    outId = DrawerId::None;
    outRect = {};
    outProgress = 0.0f;
}

bool sameRoundedRect(const Rect& a, const Rect& b) noexcept {
    if (a.empty() && b.empty()) return true;
    if (a.empty() != b.empty()) return false;
    return std::lround(a.x) == std::lround(b.x) &&
           std::lround(a.y) == std::lround(b.y) &&
           std::lround(a.w) == std::lround(b.w) &&
           std::lround(a.h) == std::lround(b.h);
}

void updateFrameRegion(ShellApp& app, bool force = false) {
    if (!app.frameHwnd) return;
    int mw = std::max(1, static_cast<int>(std::round(app.state.monitorW)));
    int mh = std::max(1, static_cast<int>(std::round(app.state.monitorH)));
    int t  = static_cast<int>(std::round(geom::effectiveBorderThickness(app.state.config, app.state.fullscreenHidden)));
    int bw = static_cast<int>(std::round(std::max(36.0f, app.state.config.barWidth)));
    int r  = static_cast<int>(std::round(std::max(0.0f, app.state.config.borderRounding)));
    DrawerId filletId = DrawerId::None;
    Rect filletRect{};
    float fp = 0.0f;
    getActiveFilletInfo(app, filletId, filletRect, fp);
    const bool hasFillets = (filletId != DrawerId::None && fp > 0.01f && !filletRect.empty());

    // Only rebuild FrameWindow's HRGN on discrete open/close or geometry changes — never per pixel of animation
    if (!force && t == app.lastRegionThick && bw == app.lastRegionBarW && r == app.lastRegionRound &&
        filletId == app.lastRegionDrawer && hasFillets == app.lastRegionHasFillets) {
        return;
    }

    app.lastRegionThick = t;
    app.lastRegionBarW = bw;
    app.lastRegionRound = r;
    app.lastRegionDrawer = filletId;
    app.lastRegionHasFillets = hasFillets;

    std::vector<Rect> extra;
    if (hasFillets) {
        auto fillets = geom::getDrawerFillets(
            filletId, filletRect, app.state.config,
            app.state.monitorW, app.state.monitorH, 1.0f);
        extra.reserve(fillets.size());
        for (const auto& f : fillets) {
            extra.push_back({ f.x, f.y, f.r, f.r });
        }
    }
    applyHollowFrameRegion(app.frameHwnd, mw, mh, t, bw, r, extra);
}

void markAllDirty(ShellApp& app) {
    app.dirtyFrame = true;
    app.dirtyBar = true;
    if (app.state.activeDrawer != DrawerId::None) app.dirtyDrawer = true;
    if (app.osd.isVisible() || app.toasts.hasVisibleToasts() || app.state.osd.active || !app.state.toasts.empty()) {
        app.dirtyPassive = true;
    }
    if (app.dock.isVisibleOrAnimating()) {
        app.dirtyDock = true;
    }
    if (app.dashboard.isVisibleOrAnimating()) {
        app.dirtyDash = true;
    }
}

void pushToastInternal(ShellApp& app, const std::wstring& title, const std::wstring& body,
                       ToastKind kind = ToastKind::Info, uint64_t durationMs = 0,
                       const std::wstring& appName = L"System") {
    if (durationMs == 0) {
        durationMs = static_cast<uint64_t>(std::clamp(app.state.config.toastDurationMs, 800, 15000));
    }
    // Always record in Notification Center history (newest first, capped at 40)
    NotificationItem ni;
    ni.id = app.nextNotifId++;
    ni.app = appName;
    ni.title = title;
    ni.body = body;
    ni.kind = kind;
    ni.timestampMs = nowMs();
    ni.read = (app.state.activeDrawer == DrawerId::Notifications);
    app.state.notifications.insert(app.state.notifications.begin(), std::move(ni));
    if (app.state.notifications.size() > 40) {
        app.state.notifications.pop_back();
    }
    int unread = 0;
    for (const auto& item : app.state.notifications) {
        if (!item.read) ++unread;
    }
    app.state.unreadNotifications = unread;
    app.dirtyBar = true;
    if (app.state.activeDrawer == DrawerId::Notifications) app.dirtyDrawer = true;

    if (!app.state.config.toastsEnabled) return;
    if (app.state.dnd && kind == ToastKind::Info) return;
    ToastItem t;
    t.id = app.nextToastId++;
    t.title = title;
    t.body = body;
    t.kind = kind;
    t.createdAtMs = nowMs();
    t.durationMs = durationMs;
    t.progress = 1.0f;
    app.state.toasts.push_back(std::move(t));
    const size_t maxToasts = static_cast<size_t>(std::clamp(app.state.config.maxToasts, 1, 10));
    while (app.state.toasts.size() > maxToasts) {
        app.state.toasts.erase(app.state.toasts.begin());
    }
    app.dirtyPassive = true;
    app.animating = true;
}

void raisePassiveTopmost(ShellApp& app, bool show = false) {
    if (!app.passiveHwnd || !app.state.shellVisible || app.state.fullscreenHidden) return;
    const UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : 0);
    SetWindowPos(app.passiveHwnd, HWND_TOPMOST, 0, 0, 0, 0, flags);
}

void keepPassiveOnTop(ShellApp& app) {
    if (app.passiveHwnd && IsWindowVisible(app.passiveHwnd)) {
        raisePassiveTopmost(app, false);
    }
}

void showOsdInternal(ShellApp& app, OsdKind kind, float value01, bool muted = false) {
    if (!app.state.config.osdEnabled) return;
    app.state.osd.kind = kind;
    app.state.osd.value = std::clamp(value01, 0.0f, 1.0f);
    app.state.osd.muted = muted;
    app.state.osd.active = true;
    app.state.osd.hideAtMs = nowMs() + static_cast<uint64_t>(std::clamp(app.state.config.osdDurationMs, 400, 6000));
    app.dirtyPassive = true;
    app.animating = true;
    // Always re-raise passiveHwnd to HWND_TOPMOST (even when already visible for a toast or prior OSD)
    // so the volume/brightness/tiling OSD reliably appears above apps, dock, dashboard, and drawers.
    raisePassiveTopmost(app, true);
}

// ============================================================================
// Async Theme Extraction (never blocks startup!)
// ============================================================================

void triggerAsyncWallpaperExtract(ShellApp& app, bool forceReextract = false) {
    if (!app.state.config.dynamicWallpaper) {
        refreshTheme(app.state, false, false);
        app.paletteAnim.start(app.state.palette, app.state.targetPalette, app.state.config.animScale);
        app.animating = true;
        markAllDirty(app);
        return;
    }

    if (app.themeTaskRunning.exchange(true)) return;
    HWND targetHwnd = app.msgHwnd;
    (void)forceReextract;

    std::thread([targetHwnd]() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::wstring path = getWallpaperPath();
        float hue = 230.0f, sat = 0.55f;
        bool ok = false;
        if (!path.empty()) {
            ok = extractWallpaperSeed(path, hue, sat);
        }
        if (SUCCEEDED(hr)) CoUninitialize();

        if (g_app) {
            {
                std::lock_guard<std::mutex> lk(g_app->themeMutex);
                g_app->pendingThemeValid = true;
                g_app->pendingThemeFromWall = ok;
                g_app->pendingThemeHue = hue;
                g_app->pendingThemeSat = sat;
            }
            g_app->themeTaskRunning.store(false);
            if (targetHwnd) PostMessageW(targetHwnd, WM_APP_THEME_READY, 0, 0);
        }
    }).detach();
}

void applyPendingTheme(ShellApp& app) {
    bool valid = false, fromWall = false;
    float hue = 230.0f, sat = 0.55f;
    {
        std::lock_guard<std::mutex> lk(app.themeMutex);
        if (app.pendingThemeValid) {
            valid = true;
            fromWall = app.pendingThemeFromWall;
            hue = app.pendingThemeHue;
            sat = app.pendingThemeSat;
            app.pendingThemeValid = false;
        }
    }
    if (!valid) return;

    app.state.isDark = app.state.config.darkMode;
    if (fromWall && app.state.config.dynamicWallpaper) {
        app.state.seedHue = hue;
        app.state.usingWallpaperSeed = true;
        app.state.targetPalette = generatePaletteFromSeed(hue, sat, app.state.config.darkMode, app.state.config.surfaceAlpha);
    } else {
        app.state.seedHue = app.state.config.fallbackSeedHue;
        app.state.usingWallpaperSeed = false;
        app.state.targetPalette = app.state.config.darkMode
            ? defaultDarkPalette(app.state.config.surfaceAlpha)
            : defaultLightPalette(app.state.config.surfaceAlpha);
    }

    app.paletteAnim.start(app.state.palette, app.state.targetPalette, app.state.config.animScale);
    app.animating = true;
    markAllDirty(app);
}

// ============================================================================
// Hotkeys (kernel-dispatched RegisterHotKey — works across admin windows!)
// ============================================================================

void registerAllHotkeys(ShellApp& app) {
    if (!app.msgHwnd) return;
    int ids[] = { kHotkeyLauncher, kHotkeyDashboard, kHotkeyControlCenter,
                  kHotkeySession, kHotkeyToggleShell, kHotkeyExitShell,
                  kHotkeyFocusBar, kHotkeyFocusTray, kHotkeyControlCenterA,
                  kHotkeyLauncherS, kHotkeyAltTabSticky, kHotkeyToggleTiling };
    for (int id : ids) UnregisterHotKey(app.msgHwnd, id);
    for (int i = 0; i < 9; ++i) UnregisterHotKey(app.msgHwnd, kHotkeyDesktopBase + i);

    auto bind = [&](int id, const std::wstring& spec) {
        UINT mods = 0, vk = 0;
        if (parseHotkey(spec, mods, vk)) {
            RegisterHotKey(app.msgHwnd, id, mods, vk);
        }
    };

    // Always keep emergency/panic shell hotkeys registered
    bind(kHotkeyToggleShell,   app.state.config.hotkeys.toggleShell);
    bind(kHotkeyExitShell,     app.state.config.hotkeys.exitShell);

    // Tiling toggle hotkey: intercepted in LowLevelKeyboardProc when MOD_WIN is present
    // (works even when hidden for fullscreen); RegisterHotKey fallback otherwise.
    UINT ttMods = 0, ttVk = 0;
    if (parseHotkey(app.state.config.hotkeys.toggleTiling, ttMods, ttVk)) {
        const UINT cleanMods = ttMods & (MOD_WIN | MOD_SHIFT | MOD_CONTROL | MOD_ALT);
        g_hookToggleTilingMods.store(cleanMods, std::memory_order_relaxed);
        g_hookToggleTilingVk.store(ttVk, std::memory_order_relaxed);
        if ((cleanMods & MOD_WIN) == 0) {
            RegisterHotKey(app.msgHwnd, kHotkeyToggleTiling, ttMods, ttVk);
        }
    } else {
        g_hookToggleTilingMods.store(MOD_WIN | MOD_SHIFT, std::memory_order_relaxed);
        g_hookToggleTilingVk.store('T', std::memory_order_relaxed);
    }

    // Optional Alt+* hotkeys (OFF by default so apps like Antigravity keep all Alt+* bindings!)
    if (app.state.config.altHotkeys) {
        bind(kHotkeyLauncher,      app.state.config.hotkeys.launcher);
        bind(kHotkeyDashboard,     app.state.config.hotkeys.dashboard);
        bind(kHotkeyControlCenter, app.state.config.hotkeys.controlCenter);
        bind(kHotkeySession,       app.state.config.hotkeys.session);

        if (app.state.config.taskbarHotkeys) {
            RegisterHotKey(app.msgHwnd, kHotkeyFocusBar, MOD_ALT | MOD_NOREPEAT, 'T');
            RegisterHotKey(app.msgHwnd, kHotkeyFocusTray, MOD_ALT | MOD_NOREPEAT, 'B');
            RegisterHotKey(app.msgHwnd, kHotkeyControlCenterA, MOD_ALT | MOD_NOREPEAT, 'A');
            RegisterHotKey(app.msgHwnd, kHotkeyLauncherS, MOD_ALT | MOD_NOREPEAT, 'S');
            for (int i = 0; i < 9; ++i) {
                RegisterHotKey(app.msgHwnd, kHotkeyDesktopBase + i, MOD_ALT | MOD_NOREPEAT, '1' + i);
            }
        }
    }
    if (app.state.config.customAltTab) {
        RegisterHotKey(app.msgHwnd, kHotkeyAltTabSticky, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_TAB);
    }
}

void setBarNoActivate(ShellApp& app, bool noActivate) {
    if (!app.barHwnd) return;
    LONG_PTR ex = GetWindowLongPtrW(app.barHwnd, GWL_EXSTYLE);
    if (noActivate) ex |= WS_EX_NOACTIVATE;
    else ex &= ~WS_EX_NOACTIVATE;
    SetWindowLongPtrW(app.barHwnd, GWL_EXSTYLE, ex);
}

void logAltTabDiag(const ShellApp& app, const wchar_t* line);

void focusBarZone(ShellApp& app, int zone) {
    if (!app.barHwnd || app.state.fullscreenHidden) return;
    if (!app.state.shellVisible) {
        app.state.shellVisible = true;
    }
    if (app.state.activeDrawer != DrawerId::None) {
        app.state.activeDrawer = DrawerId::None;
        if (app.drawerHwnd) {
            if (app.state.config.diagnosticsLog && app.state.activeDrawer == DrawerId::AltTab) {
                logAltTabDiag(app, L"[WinLite++ AltTab] focusBarZone hiding drawerHwnd\r\n");
            }
            ShowWindow(app.drawerHwnd, SW_HIDE);
        }
    }
    app.bar.focusZone(zone);
    app.barKbFocusActive = true;
    setBarNoActivate(app, false);
    ShowWindow(app.barHwnd, SW_SHOW);
    SetForegroundWindow(app.barHwnd);
    SetFocus(app.barHwnd);
    keepPassiveOnTop(app);
    app.dirtyBar = true;
    app.animating = true;
}

void releaseBarKeyboardFocus(ShellApp& app) {
    if (!app.barKbFocusActive) return;
    app.barKbFocusActive = false;
    app.bar.clearKeyboardFocus();
    setBarNoActivate(app, true);
    app.dirtyBar = true;
    app.animating = true;
}

// ============================================================================
// Drawer & Window Management
// ============================================================================

void updateWindowVisibility(ShellApp& app) {
    bool showShell = app.state.shellVisible && !app.state.fullscreenHidden;

    if (!showShell) {
        // Demote from topmost before hiding so no fullscreen swapchain or driver quirk
        // can keep any shell surface layered over a fullscreen app.
        auto hideWin = [](HWND h) {
            if (!h) return;
            SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_HIDEWINDOW);
            ShowWindow(h, SW_HIDE);
        };
        hideWin(app.frameHwnd);
        hideWin(app.barHwnd);
        if (!(app.state.shellVisible && app.state.fullscreenHidden &&
              app.state.activeDrawer == DrawerId::AltTab)) {
            if (app.state.config.diagnosticsLog && app.state.activeDrawer == DrawerId::AltTab) {
                logAltTabDiag(app, L"[WinLite++ AltTab] updateWindowVisibility hiding drawerHwnd\r\n");
            }
            hideWin(app.drawerHwnd);
        }
        hideWin(app.passiveHwnd);
        hideWin(app.dockHwnd);
        hideWin(app.dashHwnd);
        return;
    }

    if (app.frameHwnd) {
        ShowWindow(app.frameHwnd, app.state.config.borderEnabled ? SW_SHOWNA : SW_HIDE);
        if (app.state.config.borderEnabled) {
            updateFrameRegion(app, false);
        }
    }
    if (app.barHwnd) {
        ShowWindow(app.barHwnd, SW_SHOWNA);
    }
    if (app.passiveHwnd) {
        bool passiveNeeded = app.osd.isVisible() || app.toasts.hasVisibleToasts() ||
                             app.state.osd.active || !app.state.toasts.empty();
        ShowWindow(app.passiveHwnd, passiveNeeded ? SW_SHOWNA : SW_HIDE);
    }
    if (app.dockHwnd && !app.state.config.dockEnabled) {
        ShowWindow(app.dockHwnd, SW_HIDE);
    }
}

void raiseTopmost(ShellApp& app) {
    if (!app.state.shellVisible || app.state.fullscreenHidden) return;
    auto raise = [](HWND h) {
        if (h && IsWindowVisible(h)) {
            SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    };
    // Place FrameWindow BELOW BarWindow so BarWindow always receives clicks cleanly
    raise(app.frameHwnd);
    raise(app.barHwnd);
    raise(app.dockHwnd);
    raise(app.dashHwnd);
    if (app.state.activeDrawer != DrawerId::None) raise(app.drawerHwnd);
    raise(app.passiveHwnd);
}

void closeActiveDrawer(ShellApp& app);
void setDockReveal(ShellApp& app, bool show);
void setDashReveal(ShellApp& app, bool show);

void updateFullscreenState(ShellApp& app) {
    if (!app.state.config.autoHideFullscreen) {
        if (app.state.fullscreenHidden) {
            app.state.fullscreenHidden = false;
            syncHookFlags(app);
            if (app.state.config.reserveWorkArea && app.state.shellVisible) {
                registerAppBar(app);
            }
            updateWindowVisibility(app);
            raiseTopmost(app);
            markAllDirty(app);
        }
        return;
    }

    // While the custom Alt+Tab overlay is open, drawerHwnd is our own PID so
    // isForegroundFullscreen() returns false. Do not treat that as exiting fullscreen
    // or close Alt+Tab — doing so would flash the bar/frame/AppBar behind it.
    if (app.state.activeDrawer == DrawerId::AltTab) {
        enforceTaskbarIfActive(app);
        return;
    }

    const bool fs = SysInfoService::isForegroundFullscreen(
        app.barHwnd, app.state.config.fullscreenDetectionTolerancePx);
    const GUID curDesktopId = app.workspaces.getCurrentDesktopId();
    const bool deskHasFs = app.wm.doesDesktopHaveFullscreen(curDesktopId);
    if (fs != app.state.fullscreenHidden) {
        app.state.fullscreenHidden = fs;
        syncHookFlags(app);
        if (fs) {
            closeActiveDrawer(app);
            unregisterAppBar(app);
            if (app.dock.isVisibleOrAnimating()) setDockReveal(app, false);
            if (app.dashboard.isVisibleOrAnimating()) setDashReveal(app, false);
        } else if (app.state.config.reserveWorkArea && app.state.shellVisible && !deskHasFs) {
            registerAppBar(app);
            nudgeZoomedWindowsOutFromBar(app);
        }
        updateWindowVisibility(app);
        if (!fs) {
            raiseTopmost(app);
        }
        markAllDirty(app);
    } else if (!fs && !deskHasFs && app.state.config.reserveWorkArea && app.state.shellVisible) {
        if (!app.appBarRegistered) {
            registerAppBar(app);
            nudgeZoomedWindowsOutFromBar(app);
        } else if (primaryWorkAreaLostBar(app)) {
            updateAppBarPos(app, true);
            nudgeZoomedWindowsOutFromBar(app);
        }
    }
    enforceTaskbarIfActive(app);
}

bool focusDrawerWindow(HWND hwnd) {
    if (!hwnd) return false;
    if (SetForegroundWindow(hwnd)) {
        SetFocus(hwnd);
        return true;
    }
    HWND curFg = GetForegroundWindow();
    DWORD curTid = GetCurrentThreadId();
    DWORD fgTid = curFg ? GetWindowThreadProcessId(curFg, nullptr) : 0;
    bool attached = (fgTid && fgTid != curTid)
        ? (AttachThreadInput(curTid, fgTid, TRUE) != FALSE)
        : false;
    bool ok = (SetForegroundWindow(hwnd) != FALSE);
    SetFocus(hwnd);
    if (attached) AttachThreadInput(curTid, fgTid, FALSE);
    return ok;
}

void openDrawer(ShellApp& app, DrawerId id);

void logAltTabDiag(const ShellApp& app, const wchar_t* line) {
    if (!app.state.config.diagnosticsLog || !line) return;
    OutputDebugStringW(line);
}

void handleAltTabStep(ShellApp& app, int delta, bool sticky, bool fromRemoteHook) {
    if (app.state.config.diagnosticsLog) {
        wchar_t dbg[192]{};
        swprintf_s(dbg, L"[WinLite++ AltTab] step delta=%d sticky=%d remote=%d activeDrawer=%d vis=%d fg=0x%p altHook=%d altAsync=%d\r\n",
                   delta, sticky ? 1 : 0, fromRemoteHook ? 1 : 0,
                   static_cast<int>(app.state.activeDrawer),
                   (app.drawerHwnd && IsWindowVisible(app.drawerHwnd)) ? 1 : 0,
                   GetForegroundWindow(),
                   g_hookAltDown.load(std::memory_order_relaxed) ? 1 : 0,
                   ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0) ? 1 : 0);
        logAltTabDiag(app, dbg);
    }
    if (sticky) g_hookAltTabSticky.store(true, std::memory_order_relaxed);
    if (app.state.activeDrawer != DrawerId::AltTab) {
        g_hookAltTabSticky.store(sticky, std::memory_order_relaxed);
        openDrawer(app, DrawerId::AltTab);
        if (app.state.windows.size() > 1) {
            app.altTab.stepSelection(delta, app.state);
        }
        // Detect quick Alt+Tab taps where Alt was released before openDrawer finished.
        // For remote Explorer hook triggers (e.g., over Task Manager / admin windows),
        // only trust GetAsyncKeyState(VK_MENU) once drawerHwnd owns foreground (otherwise
        // UIPI returns 0 even while Alt is still held).
        if (!sticky) {
            if (fromRemoteHook) {
                if (app.drawerHwnd && GetForegroundWindow() == app.drawerHwnd) {
                    const bool altStillDown = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
                    if (altStillDown) {
                        g_hookAltDown.store(true, std::memory_order_relaxed);
                    } else if (app.altTab.selectedHwnd() != nullptr) {
                        app.altTab.commitSelection(app.state);
                        return;
                    }
                }
            } else if (!g_hookAltDown.load(std::memory_order_relaxed) &&
                       (GetAsyncKeyState(VK_MENU) & 0x8000) == 0 &&
                       app.altTab.selectedHwnd() != nullptr) {
                app.altTab.commitSelection(app.state);
                return;
            }
        }
    } else {
        // Ensure drawer window is actually visible if it somehow got hidden while AltTab remained active.
        if (app.drawerHwnd && !IsWindowVisible(app.drawerHwnd)) {
            SetWindowPos(app.drawerHwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        }
        app.altTab.stepSelection(delta, app.state);
    }
    app.dirtyDrawer = true;
    app.animating = true;
}

void closeActiveDrawer(ShellApp& app) {
    if (app.drawerHwnd && GetCapture() == app.drawerHwnd) {
        ReleaseCapture();
    }

    DrawerId prev = app.state.activeDrawer;
    if (prev == DrawerId::None) return;

    if (auto* mod = getDrawerModule(app, prev)) {
        mod->onClose();
    }
    if (prev == DrawerId::Launcher) {
        app.launcher.resetReveal();
    }
    app.state.activeDrawer = DrawerId::None;
    app.launcherEdgeOpened = false;
    app.launcherClosing = false;
    app.launcherLeaveMs = 0;
    g_hookAltTabActive.store(false, std::memory_order_release);
    g_hookAltTabPending.store(false, std::memory_order_release);
    g_hookAltTabSticky.store(false, std::memory_order_relaxed);
    app.activeDrawerRect = {};
    app.filletAnim.to(0.0f, AnimCurve::ExpressiveFastEffects, app.state.config.animScale);

    HWND restoreAltTabFg = nullptr;
    if (prev == DrawerId::AltTab) {
        if (app.state.fullscreenHidden && app.drawerHwnd &&
            GetForegroundWindow() == app.drawerHwnd &&
            app.lastAltTabPrevFg && IsWindow(app.lastAltTabPrevFg)) {
            restoreAltTabFg = app.lastAltTabPrevFg;
        }
        app.lastAltTabPrevFg = nullptr;
    }

    // Restore foreground to the fullscreen window BEFORE hiding drawerHwnd so Windows
    // preserves foreground permission and updateFullscreenState never falsely unhides the bar.
    if (restoreAltTabFg) {
        SetForegroundWindow(restoreAltTabFg);
    }

    if (app.drawerHwnd) {
        if (app.state.config.diagnosticsLog && prev == DrawerId::AltTab) {
            wchar_t dbg[128]{};
            swprintf_s(dbg, L"[WinLite++ AltTab] closeActiveDrawer fsHidden=%d fg=0x%p\r\n",
                       app.state.fullscreenHidden ? 1 : 0, GetForegroundWindow());
            logAltTabDiag(app, dbg);
        }
        if (app.state.fullscreenHidden) {
            SetWindowPos(app.drawerHwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_HIDEWINDOW);
        }
        ShowWindow(app.drawerHwnd, SW_HIDE);
    }
    updateFrameRegion(app, true);
    app.dirtyFrame = true;
    app.dirtyBar = true;
    app.dirtyDrawer = false;
    app.animating = true;

    if (prev == DrawerId::AltTab && app.state.config.autoHideFullscreen && app.msgHwnd) {
        if (!g_fsCheckPending.exchange(true, std::memory_order_acq_rel)) {
            PostMessageW(app.msgHwnd, WM_APP_FULLSCREEN_CHECK, 0, 0);
        }
    }
}

void openDrawer(ShellApp& app, DrawerId id) {
    if (id == DrawerId::None) {
        closeActiveDrawer(app);
        return;
    }
    if (id == DrawerId::Dashboard) {
        if (app.barKbFocusActive) {
            releaseBarKeyboardFocus(app);
        }
        if (app.state.fullscreenHidden) {
            return;
        }
        if (!app.state.shellVisible) {
            app.state.shellVisible = true;
            updateWindowVisibility(app);
            raiseTopmost(app);
        }
        if (app.state.activeDrawer != DrawerId::None) {
            closeActiveDrawer(app);
        }
        app.dashForceHideOnDesktop = false;
        app.dashForceReveal = true;
        setDashReveal(app, true);
        return;
    }
    if (app.barKbFocusActive) {
        releaseBarKeyboardFocus(app);
    }
    if (app.state.fullscreenHidden && id != DrawerId::AltTab) {
        return;
    }
    if (!app.state.shellVisible) {
        app.state.shellVisible = true;
        updateWindowVisibility(app);
        raiseTopmost(app);
    }

    if (app.state.activeDrawer != DrawerId::None && app.state.activeDrawer != id) {
        if (auto* oldMod = getDrawerModule(app, app.state.activeDrawer)) {
            oldMod->onClose();
        }
    }

    if (id == DrawerId::AltTab) {
        HWND fg = GetForegroundWindow();
        if (fg && fg != app.drawerHwnd) {
            app.lastAltTabPrevFg = fg;
        }
        app.state.windows = app.workspaces.enumerateWindows();
        syncDesktopNames(app);
    } else if (id == DrawerId::Tray) {
        app.state.trayIcons = app.tray.enumerate();
    }
    // Hide auto-hide Dock and Dashboard cleanly whenever any modal drawer opens
    if (app.dock.isVisibleOrAnimating()) {
        app.dockForceReveal = false;
        app.dock.setRevealTarget(false, app.state);
        app.dirtyDock = true;
    }
    if (app.dashboard.isVisibleOrAnimating()) {
        app.dashForceReveal = false;
        app.state.dashboardVisible = false;
        app.dashboard.setRevealTarget(false, app.state);
        app.dirtyDash = true;
        app.dirtyFrame = true;
        app.dirtyBar = true;
    }

    app.state.activeDrawer = id;
    if (id == DrawerId::Launcher) {
        app.launcherEdgeOpened = false;
        app.launcherClosing = false;
        app.launcherLeaveMs = 0;
        if (app.appsDirty) {
            app.appsDirty = false;
            if (app.msgHwnd) KillTimer(app.msgHwnd, kTimerAppsRescan);
            app.lastAppsScanMs = nowMs();
            app.apps.rescanAsync();
        } else if (nowMs() - app.lastAppsScanMs > 3000) {
            app.lastAppsScanMs = nowMs();
            app.apps.rescanIfChangedAsync();
        }
    }
    g_hookAltTabActive.store(id == DrawerId::AltTab, std::memory_order_release);
    g_hookAltTabPending.store(false, std::memory_order_release);

    IUiModule* mod = getDrawerModule(app, id);
    if (!mod || !app.drawerHwnd) {
        g_hookAltTabActive.store(false, std::memory_order_release);
        return;
    }

    mod->layout(app.state);
    mod->onOpen(app.state);

    Rect r = mod->getBounds(app.state);
    if (r.empty()) r = geom::drawerRect(id, app.state.monitorW, app.state.monitorH, app.state.config);
    app.activeDrawerRect = r;

    int x = static_cast<int>(std::round(r.x));
    int y = static_cast<int>(std::round(r.y));
    int w = std::max(1, static_cast<int>(std::round(r.w)));
    int h = std::max(1, static_cast<int>(std::round(r.h)));

    struct OpeningGuard {
        bool& flag;
        explicit OpeningGuard(bool& f) : flag(f) { flag = true; }
        ~OpeningGuard() { flag = false; }
    } openingGuard(app.openingDrawer);
    app.lastDrawerOpenMs = nowMs();

    SetWindowPos(app.drawerHwnd, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW);
    if (app.state.config.diagnosticsLog && id == DrawerId::AltTab) {
        wchar_t dbg[192]{};
        swprintf_s(dbg, L"[WinLite++ AltTab] openDrawer afterSWP vis=%d fg=0x%p rect=(%d,%d,%d,%d) err=%lu\r\n",
                   IsWindowVisible(app.drawerHwnd) ? 1 : 0, GetForegroundWindow(), x, y, w, h, GetLastError());
        logAltTabDiag(app, dbg);
    }
    keepPassiveOnTop(app);
    app.drawerSurface.resize(w, h, app.state.dpiScale);

    if (id == DrawerId::AltTab) {
        app.filletAnim.snap(0.0f);
    } else {
        app.filletAnim.to(1.0f, AnimCurve::ExpressiveDefaultSpatial, app.state.config.animScale);
    }
    updateFrameRegion(app, true);

    if (mod->wantsFocus()) {
        focusDrawerWindow(app.drawerHwnd);
    }
    // Defensive: guarantee drawer stays visible if Win32/DXGI cleared WS_VISIBLE during focus handoff.
    if (app.state.activeDrawer != DrawerId::None && app.drawerHwnd && !IsWindowVisible(app.drawerHwnd)) {
        SetWindowPos(app.drawerHwnd, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW);
    }
    if (app.state.config.diagnosticsLog && id == DrawerId::AltTab) {
        wchar_t dbg[128]{};
        swprintf_s(dbg, L"[WinLite++ AltTab] openDrawer end vis=%d fg=0x%p\r\n",
                   IsWindowVisible(app.drawerHwnd) ? 1 : 0, GetForegroundWindow());
        logAltTabDiag(app, dbg);
    }

    app.dirtyFrame = true;
    app.dirtyBar = true;
    app.dirtyDrawer = true;
    app.animating = true;
}

void toggleDrawer(ShellApp& app, DrawerId id) {
    if (id == DrawerId::Dashboard) {
        if (app.state.dashboardVisible) {
            app.dashForceReveal = false;
            if (app.state.isOnDesktop) {
                app.dashForceHideOnDesktop = true;
            }
            setDashReveal(app, false);
        } else {
            openDrawer(app, DrawerId::Dashboard);
        }
        return;
    }
    if (app.state.activeDrawer == id) {
        closeActiveDrawer(app);
        return;
    }
    if (app.lastDeactivateDrawer == id && (nowMs() - app.lastDeactivateMs) < 180) {
        app.lastDeactivateDrawer = DrawerId::None;
        return;
    }
    openDrawer(app, id);
}

void resizeStaticSurfaces(ShellApp& app) {
    updateMonitorMetrics(app);
    int mw = std::max(1, static_cast<int>(std::round(app.state.monitorW)));
    int mh = std::max(1, static_cast<int>(std::round(app.state.monitorH)));
    const bool canTopmost = app.state.shellVisible && !app.state.fullscreenHidden;
    const HWND zAfter = canTopmost ? HWND_TOPMOST : HWND_NOTOPMOST;
    const UINT zFlags = SWP_NOACTIVATE | (canTopmost ? 0 : SWP_NOZORDER);

    if (app.frameHwnd) {
        SetWindowPos(app.frameHwnd, zAfter, 0, 0, mw, mh, zFlags);
        app.frameSurface.resize(mw, mh, app.state.dpiScale);
        updateFrameRegion(app, true);
    }

    Rect br = barWindowRect(app);
    int bx = static_cast<int>(std::round(br.x));
    int by = static_cast<int>(std::round(br.y));
    int bw = std::max(1, static_cast<int>(std::round(br.w)));
    int bh = std::max(1, static_cast<int>(std::round(br.h)));
    if (app.barHwnd) {
        SetWindowPos(app.barHwnd, zAfter, bx, by, bw, bh, zFlags);
        app.barSurface.resize(bw, bh, app.state.dpiScale);
    }

    if (app.passiveHwnd) {
        SetWindowPos(app.passiveHwnd, zAfter, 0, 0, mw, mh, zFlags);
        app.passiveSurface.resize(mw, mh, app.state.dpiScale);
    }

    app.bar.layout(app.state);
    app.dashboard.layout(app.state);
    app.launcher.layout(app.state);
    app.controlCenter.layout(app.state);
    app.session.layout(app.state);
    app.osd.layout(app.state);
    app.toasts.layout(app.state);
    app.altTab.layout(app.state);
    app.notifications.layout(app.state);
    app.trayPopup.layout(app.state);
    app.dock.layout(app.state);
    updateAppBarPos(app);

    if (app.state.activeDrawer != DrawerId::None) {
        if (auto* mod = getDrawerModule(app, app.state.activeDrawer)) {
            Rect r = mod->getBounds(app.state);
            app.activeDrawerRect = r;
            SetWindowPos(app.drawerHwnd, zAfter,
                         static_cast<int>(std::round(r.x)),
                         static_cast<int>(std::round(r.y)),
                         std::max(1, static_cast<int>(std::round(r.w))),
                         std::max(1, static_cast<int>(std::round(r.h))),
                         zFlags);
            app.drawerSurface.resize(
                std::max(1, static_cast<int>(std::round(r.w))),
                std::max(1, static_cast<int>(std::round(r.h))),
                app.state.dpiScale);
        }
    }

    if (canTopmost) {
        keepPassiveOnTop(app);
    }
    updateFullscreenState(app);
    markAllDirty(app);
}

// ============================================================================
// Rendering
// ============================================================================

bool renderFrame(ShellApp& app) {
    if (!app.dirtyFrame || !app.frameSurface.isValid()) return false;
    if (!app.state.shellVisible || app.state.fullscreenHidden || !app.state.config.borderEnabled) {
        app.dirtyFrame = false;
        return false;
    }

    updateFrameRegion(app, false);

    RenderCtx* ctx = app.frameSurface.beginDraw(Color::transparent());
    if (!ctx) return false;

    float w = app.state.monitorW;
    float h = app.state.monitorH;
    float t = geom::effectiveBorderThickness(app.state.config, app.state.fullscreenHidden);
    float r = std::max(0.0f, app.state.config.borderRounding);
    float barW = std::max(36.0f, app.state.config.barWidth);
    Color col = app.state.palette.surface;

    if (t > 0.0f) {
        ctx->fillRect({ 0.0f, 0.0f, w, t }, col);             // Top
        ctx->fillRect({ 0.0f, h - t, w, t }, col);            // Bottom
        ctx->fillRect({ 0.0f, t, t, h - t * 2.0f }, col);     // Left
        ctx->fillRect({ w - t, t, t, h - t * 2.0f }, col);    // Right

        if (r > 0.5f) {
            ctx->fillConcaveFillet(t + barW, t, r, Corner::TL, col);
            ctx->fillConcaveFillet(w - t - r, t, r, Corner::TR, col);
            ctx->fillConcaveFillet(w - t - r, h - t - r, r, Corner::BR, col);
            ctx->fillConcaveFillet(t + barW, h - t - r, r, Corner::BL, col);
        }
    }

    DrawerId filletId = DrawerId::None;
    Rect filletRect{};
    float fp = 0.0f;
    getActiveFilletInfo(app, filletId, filletRect, fp);
    if (fp > 0.01f && !filletRect.empty()) {
        auto fillets = geom::getDrawerFillets(
            filletId, filletRect, app.state.config, w, h, fp);
        for (const auto& f : fillets) {
            ctx->fillConcaveFillet(f.x, f.y, f.r, f.solidCorner, col);
        }
    }

    const bool presented = app.frameSurface.endDraw(false, false);
    if (!presented) {
        app.frameSurface.init(app.gfx, app.frameHwnd,
                              static_cast<int>(std::round(w)),
                              static_cast<int>(std::round(h)),
                              app.state.dpiScale);
    }
    app.dirtyFrame = false;
    return presented;
}

bool renderBar(ShellApp& app) {
    if (!app.dirtyBar || !app.barSurface.isValid()) return false;
    if (!app.state.shellVisible || app.state.fullscreenHidden) {
        app.dirtyBar = false;
        return false;
    }

    RenderCtx* ctx = app.barSurface.beginDraw(Color::transparent());
    if (!ctx) return false;

    app.bar.render(*ctx, app.state);

    const bool presented = app.barSurface.endDraw(false, false);
    if (!presented) {
        Rect br = barWindowRect(app);
        app.barSurface.init(app.gfx, app.barHwnd,
                            static_cast<int>(std::round(br.w)),
                            static_cast<int>(std::round(br.h)),
                            app.state.dpiScale);
    }
    app.dirtyBar = false;
    return presented;
}

bool renderDrawer(ShellApp& app) {
    if (!app.dirtyDrawer || app.state.activeDrawer == DrawerId::None || !app.drawerSurface.isValid()) {
        app.dirtyDrawer = false;
        return false;
    }
    const bool allowFullscreenAltTab =
        (app.state.activeDrawer == DrawerId::AltTab && app.state.shellVisible);
    if (!app.state.shellVisible || (app.state.fullscreenHidden && !allowFullscreenAltTab)) {
        if (app.state.config.diagnosticsLog && app.state.activeDrawer == DrawerId::AltTab) {
            wchar_t dbg[128]{};
            swprintf_s(dbg, L"[WinLite++ AltTab] renderDrawer hiding shellVis=%d fsHidden=%d\r\n",
                       app.state.shellVisible ? 1 : 0, app.state.fullscreenHidden ? 1 : 0);
            logAltTabDiag(app, dbg);
        }
        if (app.drawerHwnd && IsWindowVisible(app.drawerHwnd)) {
            ShowWindow(app.drawerHwnd, SW_HIDE);
        }
        app.dirtyDrawer = false;
        return false;
    }

    IUiModule* mod = getDrawerModule(app, app.state.activeDrawer);
    if (!mod) {
        app.dirtyDrawer = false;
        return false;
    }

    // Re-size drawer window dynamically if AltTab or Tray card/icon count changes!
    if (app.state.activeDrawer == DrawerId::AltTab || app.state.activeDrawer == DrawerId::Tray) {
        Rect desired = mod->getBounds(app.state);
        if (!desired.empty() &&
            (std::fabs(desired.w - app.activeDrawerRect.w) > 1.0f ||
             std::fabs(desired.h - app.activeDrawerRect.h) > 1.0f ||
             std::fabs(desired.x - app.activeDrawerRect.x) > 1.0f ||
             std::fabs(desired.y - app.activeDrawerRect.y) > 1.0f)) {
            app.activeDrawerRect = desired;
            int w = std::max(1, static_cast<int>(std::round(desired.w)));
            int h = std::max(1, static_cast<int>(std::round(desired.h)));
            SetWindowPos(app.drawerHwnd, HWND_TOPMOST,
                         static_cast<int>(std::round(desired.x)),
                         static_cast<int>(std::round(desired.y)),
                         w, h, SWP_NOACTIVATE);
            keepPassiveOnTop(app);
            app.drawerSurface.resize(w, h, app.state.dpiScale);
        }
    }

    RenderCtx* ctx = app.drawerSurface.beginDraw(Color::transparent());
    if (!ctx) return false;

    mod->render(*ctx, app.state);

    const bool presented = app.drawerSurface.endDraw(false, false);
    if (!presented) {
        Rect r = app.activeDrawerRect;
        app.drawerSurface.init(app.gfx, app.drawerHwnd,
                               std::max(1, static_cast<int>(std::round(r.w))),
                               std::max(1, static_cast<int>(std::round(r.h))),
                               app.state.dpiScale);
    }
    app.dirtyDrawer = false;
    return presented;
}

bool renderPassive(ShellApp& app) {
    if (!app.dirtyPassive || !app.passiveSurface.isValid()) return false;

    bool showShell = app.state.shellVisible && !app.state.fullscreenHidden;
    bool hasOsd = app.osd.isVisible() || app.state.osd.active;
    bool hasToasts = app.toasts.hasVisibleToasts() || !app.state.toasts.empty();

    if (!showShell || (!hasOsd && !hasToasts)) {
        if (app.lastPassiveVisible && app.passiveHwnd) {
            ShowWindow(app.passiveHwnd, SW_HIDE);
            applyRectsRegion(app.passiveHwnd, {});
        }
        app.lastPassiveVisible = false;
        app.lastPassiveOsd = {};
        app.lastPassiveToast = {};
        app.dirtyPassive = false;
        return false;
    }

    Rect ob = hasOsd ? app.osd.getBounds(app.state) : Rect{};
    Rect tb = hasToasts ? app.toasts.getBounds(app.state) : Rect{};

    if (!app.lastPassiveVisible || !sameRoundedRect(ob, app.lastPassiveOsd) || !sameRoundedRect(tb, app.lastPassiveToast)) {
        std::vector<Rect> regionRects;
        if (!ob.empty()) regionRects.push_back(ob);
        if (!tb.empty()) regionRects.push_back(tb);
        applyRectsRegion(app.passiveHwnd, regionRects);
        app.lastPassiveVisible = true;
        app.lastPassiveOsd = ob;
        app.lastPassiveToast = tb;
    }

    const bool isTopmost = app.passiveHwnd &&
        ((GetWindowLongPtrW(app.passiveHwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
    if (app.passiveHwnd && (!IsWindowVisible(app.passiveHwnd) || !isTopmost)) {
        raisePassiveTopmost(app, true);
    }

    RenderCtx* ctx = app.passiveSurface.beginDraw(Color::transparent());
    if (!ctx) return false;

    if (!ob.empty()) {
        ctx->pushTranslate(ob.x, ob.y);
        app.osd.render(*ctx, app.state);
        ctx->popTransform();
    }

    if (!tb.empty()) {
        ctx->pushTranslate(tb.x, tb.y);
        app.toasts.render(*ctx, app.state);
        ctx->popTransform();
    }

    const bool presented = app.passiveSurface.endDraw(false, false);
    if (!presented) {
        app.passiveSurface.init(app.gfx, app.passiveHwnd,
                                static_cast<int>(std::round(app.state.monitorW)),
                                static_cast<int>(std::round(app.state.monitorH)),
                                app.state.dpiScale);
    }
    app.dirtyPassive = false;
    return presented;
}

void updateDockRegion(ShellApp& app, const Rect& dockBounds, bool force = false) {
    if (!app.dockHwnd || dockBounds.empty()) return;
    const bool active = app.dock.isVisibleOrAnimating();
    const bool expanded = active && app.dock.isHoveringPanel();
    Rect targetPanel = active ? app.dock.getTargetPanelRect(app.state) : Rect{};
    Rect local = targetPanel.empty()
        ? Rect{}
        : Rect{ targetPanel.x - dockBounds.x, targetPanel.y - dockBounds.y, targetPanel.w, targetPanel.h };

    // Update HRGN strictly on discrete state changes (hidden/visible, expanded/collapsed, target box resize) — never per 1px of slide
    if (!force && active == app.lastDockRegionActive && expanded == app.lastDockRegionExpanded &&
        sameRoundedRect(local, app.lastDockPanelLocal)) {
        return;
    }

    if (!active) {
        applyRectsRegion(app.dockHwnd, {});
    } else if (expanded) {
        // Allow full DockWindow rect while hovering so left tooltip/flyout renders crisply
        applyRectsRegion(app.dockHwnd, { { 0.0f, 0.0f, dockBounds.w, dockBounds.h } });
    } else if (!local.empty()) {
        // Restrict hit-test & region to the full target right-edge dock pill
        // so the tooltip gutter NEVER blocks clicks and HRGN never thrashes during slide
        applyRectsRegion(app.dockHwnd, { local });
    } else {
        applyRectsRegion(app.dockHwnd, {});
    }
    app.lastDockRegionActive = active;
    app.lastDockRegionExpanded = expanded;
    app.lastDockPanelLocal = local;
}

void setDockReveal(ShellApp& app, bool show) {
    if (!app.dockHwnd || !app.state.config.dockEnabled) return;
    bool target = show && app.state.shellVisible && !app.state.fullscreenHidden &&
                  app.state.activeDrawer == DrawerId::None;
    if (target) {
        app.state.windows = app.workspaces.enumerateWindows();
        AppIndexService::refreshDockItemIconsAndStatus(app.state.dockItems, app.state.windows);
        app.dock.layout(app.state);
    }
    // CRITICAL: setRevealTarget FIRST so getBounds() returns real non-empty dimensions!
    app.dock.setRevealTarget(target, app.state);
    if (target) {
        Rect b = app.dock.getBounds(app.state);
        if (!b.empty()) {
            int x = static_cast<int>(std::round(b.x));
            int y = static_cast<int>(std::round(b.y));
            int w = std::max(1, static_cast<int>(std::round(b.w)));
            int h = std::max(1, static_cast<int>(std::round(b.h)));
            SetWindowPos(app.dockHwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            keepPassiveOnTop(app);
            app.dockSurface.resize(w, h, app.state.dpiScale);
            updateDockRegion(app, b, true);
        }
    }
    app.dirtyDock = true;
    app.animating = true;
}

bool renderDock(ShellApp& app) {
    if (!app.dirtyDock || !app.dockSurface.isValid() || !app.dockHwnd) return false;

    if (!app.state.config.dockEnabled || !app.state.shellVisible || app.state.fullscreenHidden ||
        !app.dock.isVisibleOrAnimating()) {
        if (IsWindowVisible(app.dockHwnd)) ShowWindow(app.dockHwnd, SW_HIDE);
        if (app.lastDockRegionActive) {
            applyRectsRegion(app.dockHwnd, {});
            app.lastDockRegionActive = false;
            app.lastDockRegionExpanded = false;
            app.lastDockPanelLocal = {};
        }
        app.dirtyDock = false;
        return false;
    }

    Rect b = app.dock.getBounds(app.state);
    if (b.empty()) {
        app.dirtyDock = false;
        return false;
    }
    int w = std::max(1, static_cast<int>(std::round(b.w)));
    int h = std::max(1, static_cast<int>(std::round(b.h)));
    bool resized = false;
    if (w != app.dockSurface.width() || h != app.dockSurface.height()) {
        SetWindowPos(app.dockHwnd, HWND_TOPMOST,
                     static_cast<int>(std::round(b.x)),
                     static_cast<int>(std::round(b.y)),
                     w, h, SWP_NOACTIVATE);
        keepPassiveOnTop(app);
        app.dockSurface.resize(w, h, app.state.dpiScale);
        resized = true;
    }

    updateDockRegion(app, b, resized);

    if (!IsWindowVisible(app.dockHwnd)) {
        ShowWindow(app.dockHwnd, SW_SHOWNA);
        keepPassiveOnTop(app);
    }

    RenderCtx* ctx = app.dockSurface.beginDraw(Color::transparent());
    if (!ctx) return false;

    app.dock.render(*ctx, app.state);

    const bool presented = app.dockSurface.endDraw(false, false);
    if (!presented) {
        app.dockSurface.init(app.gfx, app.dockHwnd, w, h, app.state.dpiScale);
    }
    app.dirtyDock = false;
    return presented;
}

void updateDashRegion(ShellApp& app, const Rect& dashBounds, bool force = false) {
    if (!app.dashHwnd || dashBounds.empty()) return;
    const bool active = app.dashboard.isVisibleOrAnimating();
    const Rect nom = active ? DashboardModule::getNominalBounds(app.state) : Rect{};
    Rect local = (active && !nom.empty()) ? Rect{ 0.0f, 0.0f, nom.w, nom.h } : Rect{};

    // Update HRGN strictly on discrete state changes (hidden/visible or resize) — never per 1px of slide
    // Use nominal panel height (excludes transparent 14px kOvershootPad strip) so clicks below pass through
    if (!force && active == app.lastDashRegionActive && sameRoundedRect(local, app.lastDashPanelLocal)) {
        return;
    }

    if (active && !local.empty()) {
        applyRectsRegion(app.dashHwnd, { local });
    } else {
        applyRectsRegion(app.dashHwnd, {});
    }
    app.lastDashRegionActive = active;
    app.lastDashPanelLocal = local;
}

void setDashReveal(ShellApp& app, bool show) {
    if (!app.dashHwnd) return;
    const bool target = show && app.state.shellVisible && !app.state.fullscreenHidden &&
                        app.state.activeDrawer == DrawerId::None;
    const bool visChanged = (app.state.dashboardVisible != target);
    app.state.dashboardVisible = target;
    if (visChanged) {
        app.dirtyBar = true;
    }
    app.dashboard.setRevealTarget(target, app.state);
    if (target) {
        app.dashboard.layout(app.state);
        Rect b = app.dashboard.getBounds(app.state);
        if (!b.empty()) {
            int x = static_cast<int>(std::round(b.x));
            int y = static_cast<int>(std::round(b.y));
            int w = std::max(1, static_cast<int>(std::round(b.w)));
            int h = std::max(1, static_cast<int>(std::round(b.h)));
            SetWindowPos(app.dashHwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            keepPassiveOnTop(app);
            app.lastDashX = x;
            app.lastDashY = y;
            app.dashSurface.resize(w, h, app.state.dpiScale);
            updateDashRegion(app, b, true);
        }
    }
    app.dirtyDash = true;
    app.dirtyFrame = true;
    app.animating = true;
}

bool renderDash(ShellApp& app) {
    if (!app.dirtyDash || !app.dashSurface.isValid() || !app.dashHwnd) return false;

    if (!app.state.shellVisible || app.state.fullscreenHidden ||
        !app.dashboard.isVisibleOrAnimating()) {
        if (IsWindowVisible(app.dashHwnd)) ShowWindow(app.dashHwnd, SW_HIDE);
        if (app.lastDashRegionActive) {
            applyRectsRegion(app.dashHwnd, {});
            app.lastDashRegionActive = false;
            app.lastDashPanelLocal = {};
        }
        app.lastDashX = -1;
        app.lastDashY = -1;
        app.dirtyDash = false;
        return false;
    }

    Rect b = app.dashboard.getBounds(app.state);
    if (b.empty()) {
        app.dirtyDash = false;
        return false;
    }
    int x = static_cast<int>(std::round(b.x));
    int y = static_cast<int>(std::round(b.y));
    int w = std::max(1, static_cast<int>(std::round(b.w)));
    int h = std::max(1, static_cast<int>(std::round(b.h)));
    const bool sizeChanged = (w != app.dashSurface.width() || h != app.dashSurface.height());
    const bool posChanged = (x != app.lastDashX || y != app.lastDashY);
    if (sizeChanged || posChanged) {
        SetWindowPos(app.dashHwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
        keepPassiveOnTop(app);
        app.lastDashX = x;
        app.lastDashY = y;
        if (sizeChanged) {
            app.dashSurface.resize(w, h, app.state.dpiScale);
        }
    }

    updateDashRegion(app, b, sizeChanged || posChanged);

    if (!IsWindowVisible(app.dashHwnd)) {
        ShowWindow(app.dashHwnd, SW_SHOWNA);
        keepPassiveOnTop(app);
    }

    RenderCtx* ctx = app.dashSurface.beginDraw(Color::transparent());
    if (!ctx) return false;

    app.dashboard.render(*ctx, app.state);

    const bool presented = app.dashSurface.endDraw(false, false);
    if (!presented) {
        app.dashSurface.init(app.gfx, app.dashHwnd, w, h, app.state.dpiScale);
    }
    app.dirtyDash = false;
    return presented;
}

void renderDirty(ShellApp& app) {
    bool anyPresented = false;
    anyPresented |= renderFrame(app);
    anyPresented |= renderBar(app);
    anyPresented |= renderDrawer(app);
    anyPresented |= renderPassive(app);
    anyPresented |= renderDock(app);
    anyPresented |= renderDash(app);
    if (anyPresented) {
        app.gfx.commit();
    }
}

// ============================================================================
// Tiling WM & Safe Desktop Switch Helpers
// ============================================================================

WmConfig buildWmConfig(const ShellConfig& cfg) {
    WmConfig wc;
    wc.enabled = cfg.tilingEnabled;
    wc.innerGapPx = std::clamp(cfg.tilingGapPx, 0, 48);
    wc.outerGapPx = std::clamp(cfg.tilingOuterGapPx, 0, 64);
    wc.masterRatio = std::clamp(cfg.tilingMasterRatio, 0.25f, 0.80f);
    std::wstring low = lowerCopy(cfg.tilingLayout);
    wc.layout = (low == L"dwindle") ? WmLayout::Dwindle : WmLayout::MasterStack;
    wc.respectMaximized = cfg.tilingRespectMaximized;
    wc.restoreOnDisable = cfg.tilingRestoreOnDisable;
    wc.fullscreenTolPx = std::clamp(cfg.fullscreenDetectionTolerancePx, 0, 16);
    return wc;
}

void syncWmStatus(ShellApp& app) {
    WmStatus st = app.wm.getStatus();
    bool changed = (app.state.tilingEnabled != st.enabled) ||
                   (app.state.tiledWindowCount != st.managedCount);
    app.state.tilingEnabled = st.enabled;
    app.state.tiledWindowCount = st.managedCount;
    if (changed) {
        app.dirtyBar = true;
        app.animating = true;
    }
}

bool switchDesktopSafe(ShellApp& app, int idx) {
    const int realCount = app.workspaces.getRealCount();
    if (idx < 0 || idx >= realCount) {
        pushToastInternal(app, L"Virtual Desktop",
                          L"Desktop " + std::to_wstring(idx + 1) + L" does not exist",
                          ToastKind::Warning, 1800);
        return false;
    }
    if (idx == app.workspaces.getCurrent()) {
        return true;
    }
    const GUID prevId = app.workspaces.getCurrentDesktopId();
    app.wm.onDesktopWillSwitch(prevId);
    if (!app.workspaces.switchTo(idx)) {
        return false;
    }
    const GUID newId = app.workspaces.getCurrentDesktopId();
    if (!IsEqualGUID(newId, prevId)) {
        app.lastDesktopId = newId;
        app.wm.onDesktopChanged(newId, idx);
    }
    app.state.ws = app.workspaces.getInfo();
    syncDesktopNames(app);
    pinShellWindowsToAllDesktops(app);
    enforceTaskbarIfActive(app);
    updateFullscreenState(app);
    raiseTopmost(app);
    app.dirtyBar = true;
    app.animating = true;
    return true;
}

// ============================================================================
// Action Dispatcher
// ============================================================================

void dispatchAction(ShellApp& app, const Action& a) {
    switch (a.kind) {
        case ActionKind::None:
            break;

        case ActionKind::ToggleDrawer:
            toggleDrawer(app, a.drawer);
            break;

        case ActionKind::OpenDrawer:
            openDrawer(app, a.drawer);
            break;

        case ActionKind::CloseDrawer:
            if (app.state.activeDrawer != DrawerId::None) {
                closeActiveDrawer(app);
            } else if (app.state.dashboardVisible) {
                app.dashForceReveal = false;
                if (app.state.isOnDesktop) app.dashForceHideOnDesktop = true;
                setDashReveal(app, false);
            }
            break;

        case ActionKind::SetVisible:
            app.state.shellVisible = a.boolVal;
            if (!app.state.shellVisible) {
                closeActiveDrawer(app);
                unregisterAppBar(app);
            } else if (app.state.config.reserveWorkArea && !app.state.fullscreenHidden) {
                registerAppBar(app);
            }
            updateWindowVisibility(app);
            if (app.state.shellVisible && !app.state.fullscreenHidden) {
                raiseTopmost(app);
            }
            markAllDirty(app);
            break;

        case ActionKind::ExitShell:
            app.quitting = true;
            unregisterAppBar(app);
            app.power.restoreTaskbar();
            PostQuitMessage(0);
            break;

        case ActionKind::OpenSettings: {
            if (!a.strVal.empty()) {
                PowerService::openWindowsSettings(a.strVal);
            } else {
                ensureConfigExists(app.state.config);
                std::wstring cfgPath = getConfigPath();
                AppIndexService::launch(cfgPath);
            }
            closeActiveDrawer(app);
            break;
        }

        case ActionKind::ReloadConfig: {
            const bool prevShowWeather = app.state.config.showWeather;
            const std::wstring prevWeatherCity = app.state.config.weatherCity;
            loadConfig(app.state.config);
            if (app.state.config.showWeather) {
                if (!prevShowWeather) {
                    app.weather.start(app.state.config.weatherCity, [&app](const WeatherInfo&) {
                        if (app.msgHwnd) PostMessageW(app.msgHwnd, WM_APP_WEATHER, 0, 0);
                    });
                    app.lastWeatherRefreshMs = nowMs();
                    app.state.weather = app.weather.getInfo();
                } else if (app.state.config.weatherCity != prevWeatherCity) {
                    app.weather.setCity(app.state.config.weatherCity);
                    app.lastWeatherRefreshMs = nowMs();
                }
            } else if (prevShowWeather) {
                app.winNotifs.stop();
    app.weather.stop();
                app.lastWeatherRefreshMs = 0;
                app.state.weather = WeatherInfo{};
            }
            if (app.dashboard.isVisibleOrAnimating()) app.dirtyDash = true;
            app.state.autoStart = PowerService::isAutoStartEnabled();
            app.gfx.setFontConfig(app.state.config.fontSans, app.state.config.fontMono, app.state.config.fontIcon);
            app.power.setHookDllEnabled(app.state.config.enableTaskbarHookDll);
            app.power.setDiagnosticsLog(app.state.config.diagnosticsLog);
            app.winNotifs.setCaptureEnabled(app.state.config.captureWindowsNotifications);
            app.winNotifs.setSuppressNativeEnabled(app.state.config.suppressNativeNotifications);
            if (app.state.taskbarHidden) {
                app.power.reinstallTaskbarHook();
                enforceTaskbarIfActive(app);
            }
            registerAllHotkeys(app);
            syncHookFlags(app);
            app.wm.updateConfig(buildWmConfig(app.state.config));
            syncWmStatus(app);
            if (app.state.config.reserveWorkArea && app.state.shellVisible && !app.state.fullscreenHidden) {
                registerAppBar(app);
                updateAppBarPos(app, true);
                nudgeZoomedWindowsOutFromBar(app);
            } else {
                unregisterAppBar(app);
            }
            resizeStaticSurfaces(app);
            triggerAsyncWallpaperExtract(app, true);
            break;
        }

        case ActionKind::SwitchWorkspace:
            switchDesktopSafe(app, a.intVal);
            break;

        case ActionKind::CycleWorkspace: {
            const GUID prevId = app.workspaces.getCurrentDesktopId();
            app.wm.onDesktopWillSwitch(prevId);
            if (app.workspaces.cycle(a.intVal)) {
                const GUID newId = app.workspaces.getCurrentDesktopId();
                if (!IsEqualGUID(newId, prevId)) {
                    app.lastDesktopId = newId;
                    app.wm.onDesktopChanged(newId, app.workspaces.getCurrent());
                }
                app.state.ws = app.workspaces.getInfo();
                syncDesktopNames(app);
                pinShellWindowsToAllDesktops(app);
                enforceTaskbarIfActive(app);
                updateFullscreenState(app);
                raiseTopmost(app);
                app.dirtyBar = true;
                app.animating = true;
            }
            break;
        }

        case ActionKind::SwitchToWindow: {
            HWND target = a.hwndVal;
            if (!target && a.intVal >= 0 && a.intVal < static_cast<int>(app.state.windows.size())) {
                target = app.state.windows[a.intVal].hwnd;
            }
            app.lastAltTabPrevFg = nullptr;
            closeActiveDrawer(app);
            if (target) {
                app.workspaces.activateWindow(target);
                pinShellWindowsToAllDesktops(app);
                app.power.enforceTaskbarHidden();
                raiseTopmost(app);
                app.state.ws = app.workspaces.getInfo();
                app.dirtyBar = true;
            }
            break;
        }

        case ActionKind::CloseWindow:
            if (a.hwndVal) {
                app.workspaces.closeWindow(a.hwndVal);
                SetTimer(app.msgHwnd, kTimerRefreshWins, 120, nullptr);
            }
            break;

        case ActionKind::CreateDesktop:
            if (app.workspaces.createDesktop()) {
                app.state.ws = app.workspaces.getInfo();
                syncDesktopNames(app);
                pinShellWindowsToAllDesktops(app);
                app.state.windows = app.workspaces.enumerateWindows();
                app.dirtyBar = true;
                if (app.state.activeDrawer == DrawerId::AltTab) app.dirtyDrawer = true;
                pushToastInternal(app, L"Virtual Desktop", L"Created " + app.state.desktopNames.back(), ToastKind::Success, 2400);
            }
            break;

        case ActionKind::FocusBar:
            focusBarZone(app, a.intVal);
            break;

        case ActionKind::ToggleAltTabScope:
            app.state.altTabAllDesktops = !app.state.altTabAllDesktops;
            app.altTab.setDesktopFilter(app.state.altTabAllDesktops ? -1 : app.state.ws.current, app.state);
            app.dirtyDrawer = true;
            app.animating = true;
            break;

        case ActionKind::ToggleTiling: {
            const bool enabled = app.wm.toggleEnabled();
            app.state.config.tilingEnabled = enabled;
            saveConfig(app.state.config);
            syncWmStatus(app);
            showOsdInternal(app, OsdKind::Tiling, enabled ? 1.0f : 0.0f, !enabled);
            app.dirtyBar = true;
            app.animating = true;
            break;
        }

        case ActionKind::SetTiling: {
            app.wm.setEnabled(a.boolVal);
            app.state.config.tilingEnabled = a.boolVal;
            saveConfig(app.state.config);
            syncWmStatus(app);
            showOsdInternal(app, OsdKind::Tiling, a.boolVal ? 1.0f : 0.0f, !a.boolVal);
            app.dirtyBar = true;
            app.animating = true;
            break;
        }

        case ActionKind::RetileNow:
            app.wm.retileNow();
            syncWmStatus(app);
            app.dirtyBar = true;
            break;

        case ActionKind::CycleTilingLayout: {
            WmLayout next = app.wm.cycleLayout();
            app.state.config.tilingLayout = (next == WmLayout::Dwindle) ? L"dwindle" : L"master";
            saveConfig(app.state.config);
            syncWmStatus(app);
            pushToastInternal(app, L"Tiling Layout",
                              next == WmLayout::Dwindle ? L"Dwindle" : L"Master-Stack",
                              ToastKind::Info, 2000);
            break;
        }

        case ActionKind::MoveActiveWindowToDesktop: {
            const int realCount = app.workspaces.getRealCount();
            if (a.intVal < 0 || a.intVal >= realCount) {
                pushToastInternal(app, L"Virtual Desktop",
                                  L"Desktop " + std::to_wstring(a.intVal + 1) + L" does not exist",
                                  ToastKind::Warning, 1800);
                break;
            }
            if (app.workspaces.moveActiveWindowToDesktop(a.intVal)) {
                app.wm.onWorkAreaChanged();
                app.state.ws = app.workspaces.getInfo();
                syncDesktopNames(app);
                syncWmStatus(app);
                app.dirtyBar = true;
                pushToastInternal(app, L"Moved Window",
                                  L"Sent active window to Desktop " + std::to_wstring(a.intVal + 1),
                                  ToastKind::Success, 1800);
            } else {
                pushToastInternal(app, L"Move Window",
                                  L"Could not move active window.",
                                  ToastKind::Warning, 1800);
            }
            break;
        }

        case ActionKind::SetVolume:
            app.audio.setVolume(a.floatVal);
            app.state.audio = app.audio.getInfo();
            showOsdInternal(app, OsdKind::Volume, app.state.audio.volume, app.state.audio.muted);
            app.dirtyBar = true;
            if (app.state.activeDrawer == DrawerId::ControlCenter) app.dirtyDrawer = true;
            break;

        case ActionKind::AdjustVolume:
            app.audio.adjustVolume(a.floatVal);
            app.state.audio = app.audio.getInfo();
            showOsdInternal(app, OsdKind::Volume, app.state.audio.volume, app.state.audio.muted);
            app.dirtyBar = true;
            if (app.state.activeDrawer == DrawerId::ControlCenter) app.dirtyDrawer = true;
            break;

        case ActionKind::ToggleMute:
            app.audio.toggleMute();
            app.state.audio = app.audio.getInfo();
            showOsdInternal(app, OsdKind::Volume, app.state.audio.volume, app.state.audio.muted);
            app.dirtyBar = true;
            if (app.state.activeDrawer == DrawerId::ControlCenter) app.dirtyDrawer = true;
            break;

        case ActionKind::SetBrightness:
            if (app.sysinfo.isBrightnessSupported()) {
                app.sysinfo.setBrightness(a.floatVal);
                app.state.sys = app.sysinfo.getMetrics();
                showOsdInternal(app, OsdKind::Brightness, app.state.sys.brightnessPercent / 100.0f, false);
                if (app.state.activeDrawer == DrawerId::ControlCenter) app.dirtyDrawer = true;
            }
            break;

        case ActionKind::AdjustBrightness:
            if (app.sysinfo.isBrightnessSupported()) {
                app.sysinfo.adjustBrightness(a.floatVal);
                app.state.sys = app.sysinfo.getMetrics();
                showOsdInternal(app, OsdKind::Brightness, app.state.sys.brightnessPercent / 100.0f, false);
                if (app.state.activeDrawer == DrawerId::ControlCenter) app.dirtyDrawer = true;
            }
            break;

        case ActionKind::MediaPrev:
            app.media.prev();
            app.state.media = app.media.getInfo();
            if (app.dashboard.isVisibleOrAnimating()) app.dirtyDash = true;
            break;

        case ActionKind::MediaPlayPause:
            app.media.playPause();
            app.state.media = app.media.getInfo();
            if (app.dashboard.isVisibleOrAnimating()) app.dirtyDash = true;
            break;

        case ActionKind::MediaNext:
            app.media.next();
            app.state.media = app.media.getInfo();
            if (app.dashboard.isVisibleOrAnimating()) app.dirtyDash = true;
            break;

        case ActionKind::MediaSeek:
            app.media.seek(static_cast<double>(a.floatVal));
            app.state.media = app.media.getInfo();
            if (app.dashboard.isVisibleOrAnimating()) app.dirtyDash = true;
            break;

        case ActionKind::LaunchApp:
            if (!a.strVal.empty()) {
                app.apps.recordLaunch(a.strVal);
                AppIndexService::launch(a.strVal, a.strVal2);
            }
            break;

        case ActionKind::LaunchAppElevated:
            if (!a.strVal.empty()) {
                app.apps.recordLaunch(a.strVal);
                AppIndexService::launchElevated(a.strVal, a.strVal2);
            }
            break;

        case ActionKind::OpenFileLocation:
            if (!a.strVal.empty()) {
                AppIndexService::openFileLocation(a.strVal);
            }
            break;

        case ActionKind::OpenUrl:
            if (!a.strVal.empty()) {
                PowerService::openWindowsSettings(a.strVal);
            }
            break;

        case ActionKind::CopyToClipboard:
            copyTextToClipboard(app.msgHwnd, a.strVal);
            break;

        case ActionKind::RunCommand: {
            std::wstring cmd = lowerCopy(trimCopy(a.strVal));
            if (!cmd.empty() && cmd[0] == L'>') cmd = trimCopy(cmd.substr(1));

            if (cmd == L"dark") {
                dispatchAction(app, Action{ ActionKind::SetDarkMode, DrawerId::None, 0, 0.0f, true });
            } else if (cmd == L"light") {
                dispatchAction(app, Action{ ActionKind::SetDarkMode, DrawerId::None, 0, 0.0f, false });
            } else if (cmd == L"wall" || cmd == L"wallpaper" || cmd == L"theme") {
                dispatchAction(app, Action::simple(ActionKind::ReloadWallpaper));
            } else if (cmd == L"lock") {
                PowerService::lock();
            } else if (cmd == L"sleep") {
                PowerService::sleep();
            } else if (cmd == L"signout" || cmd == L"logout") {
                app.power.restoreTaskbar();
                PowerService::signOut();
            } else if (cmd == L"restart" || cmd == L"reboot") {
                app.power.restoreTaskbar();
                PowerService::restart();
            } else if (cmd == L"shutdown" || cmd == L"poweroff") {
                app.power.restoreTaskbar();
                PowerService::shutdown();
            } else if (cmd == L"taskbar") {
                dispatchAction(app, Action::simple(ActionKind::ToggleTaskbar));
            } else if (cmd == L"border") {
                dispatchAction(app, Action::simple(ActionKind::ToggleBorder));
            } else if (cmd == L"tile") {
                dispatchAction(app, Action{ ActionKind::SetTiling, DrawerId::None, 0, 0.0f, true });
            } else if (cmd == L"float") {
                dispatchAction(app, Action{ ActionKind::SetTiling, DrawerId::None, 0, 0.0f, false });
            } else if (cmd == L"retile") {
                dispatchAction(app, Action::simple(ActionKind::RetileNow));
            } else if (cmd == L"move1") {
                dispatchAction(app, Action{ ActionKind::MoveActiveWindowToDesktop, DrawerId::None, 0 });
            } else if (cmd == L"move2") {
                dispatchAction(app, Action{ ActionKind::MoveActiveWindowToDesktop, DrawerId::None, 1 });
            } else if (cmd == L"move3") {
                dispatchAction(app, Action{ ActionKind::MoveActiveWindowToDesktop, DrawerId::None, 2 });
            } else if (cmd == L"elevate" || cmd == L"admin") {
                dispatchAction(app, Action::simple(ActionKind::RestartElevated));
            } else if (cmd == L"startup") {
                dispatchAction(app, Action::simple(ActionKind::ToggleAutoStart));
            } else if (cmd == L"settings" || cmd == L"config") {
                dispatchAction(app, Action::simple(ActionKind::OpenSettings));
            } else if (cmd == L"weather") {
                dispatchAction(app, Action::simple(ActionKind::RefreshWeather));
            } else if (cmd == L"exit" || cmd == L"quit") {
                dispatchAction(app, Action::simple(ActionKind::ExitShell));
            }
            break;
        }

        case ActionKind::ToggleDarkMode:
            app.state.config.darkMode = !app.state.config.darkMode;
            app.state.isDark = app.state.config.darkMode;
            saveConfig(app.state.config);
            if (app.state.config.dynamicWallpaper) {
                triggerAsyncWallpaperExtract(app, false);
            } else {
                refreshTheme(app.state, false, false);
                app.paletteAnim.start(app.state.palette, app.state.targetPalette, app.state.config.animScale);
                app.animating = true;
                markAllDirty(app);
            }
            break;

        case ActionKind::SetDarkMode:
            if (app.state.config.darkMode != a.boolVal) {
                app.state.config.darkMode = a.boolVal;
                app.state.isDark = a.boolVal;
                saveConfig(app.state.config);
                if (app.state.config.dynamicWallpaper) {
                    triggerAsyncWallpaperExtract(app, false);
                } else {
                    refreshTheme(app.state, false, false);
                    app.paletteAnim.start(app.state.palette, app.state.targetPalette, app.state.config.animScale);
                    app.animating = true;
                    markAllDirty(app);
                }
            }
            break;

        case ActionKind::ReloadWallpaper:
            app.state.config.dynamicWallpaper = true;
            saveConfig(app.state.config);
            triggerAsyncWallpaperExtract(app, true);
            pushToastInternal(app, L"Wallpaper Theme", L"Refreshing accent colors from wallpaper...", ToastKind::Info, 2600);
            break;

        case ActionKind::ToggleTaskbar: {
            bool hide = !app.state.taskbarHidden;
            app.power.setTaskbarHidden(hide);
            app.state.taskbarHidden = app.power.isTaskbarHidden();
            app.state.config.hideTaskbar = app.state.taskbarHidden;
            syncHookFlags(app);
            saveConfig(app.state.config);
            if (app.state.config.reserveWorkArea && app.state.shellVisible && !app.state.fullscreenHidden) {
                updateAppBarPos(app, true);
                nudgeZoomedWindowsOutFromBar(app);
            }
            pushToastInternal(app, L"Windows Taskbar",
                              app.state.taskbarHidden ? L"Taskbar hidden (Win key opens Launcher; auto-restores on exit)" : L"Taskbar visible",
                              ToastKind::Info, 3000);
            if (app.state.activeDrawer == DrawerId::ControlCenter) app.dirtyDrawer = true;
            break;
        }

        case ActionKind::ToggleBorder:
            app.state.config.borderEnabled = !app.state.config.borderEnabled;
            saveConfig(app.state.config);
            resizeStaticSurfaces(app);
            updateAppBarPos(app);
            app.wm.onWorkAreaChanged();
            updateWindowVisibility(app);
            markAllDirty(app);
            break;

        case ActionKind::ToggleDnd:
            app.state.dnd = !app.state.dnd;
            app.dirtyBar = true;
            if (app.state.activeDrawer == DrawerId::ControlCenter) app.dirtyDrawer = true;
            break;

        case ActionKind::ToggleKeepAwake:
            app.state.keepAwake = !app.state.keepAwake;
            SetThreadExecutionState(app.state.keepAwake
                ? (ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED)
                : ES_CONTINUOUS);
            pushToastInternal(app, L"Keep Awake",
                              app.state.keepAwake ? L"Sleep prevention enabled" : L"Normal power settings restored",
                              ToastKind::Info, 2400);
            if (app.state.activeDrawer == DrawerId::ControlCenter) app.dirtyDrawer = true;
            break;

        case ActionKind::ToggleWifi:
            app.controlCenter.openNetworkMenu(true);
            dispatchAction(app, Action::simple(ActionKind::RefreshNetworks));
            if (app.state.activeDrawer == DrawerId::ControlCenter) app.dirtyDrawer = true;
            break;

        case ActionKind::ToggleBluetooth:
            PowerService::openWindowsSettings(L"ms-settings:bluetooth");
            closeActiveDrawer(app);
            break;

        case ActionKind::ToggleNightLight: {
            bool target = !app.state.sys.nightLightEnabled;
            if (SysInfoService::isNightLightSupported() && SysInfoService::setNightLightEnabled(target)) {
                app.state.sys.nightLightEnabled = target;
                app.sysinfo.refresh();
                app.state.sys = app.sysinfo.getMetrics();
                if (app.state.activeDrawer == DrawerId::ControlCenter) app.dirtyDrawer = true;
                pushToastInternal(app, L"Night Light",
                                  target ? L"Warm display filter enabled" : L"Night Light turned off",
                                  ToastKind::Info, 2200);
            } else {
                PowerService::openWindowsSettings(L"ms-settings:nightlight");
                closeActiveDrawer(app);
            }
            break;
        }

        case ActionKind::RefreshNetworks: {
            if (!app.netTaskRunning.exchange(true)) {
                HWND targetHwnd = app.msgHwnd;
                std::thread([targetHwnd]() {
                    auto list = SysInfoService::listNetworkConnections();
                    if (g_app) {
                        {
                            std::lock_guard<std::mutex> lk(g_app->netMutex);
                            g_app->pendingNetworks = std::move(list);
                            g_app->pendingNetworksValid = true;
                        }
                        g_app->netTaskRunning.store(false);
                        if (targetHwnd) PostMessageW(targetHwnd, WM_APP_NETWORKS_READY, 0, 0);
                    }
                }).detach();
            }
            break;
        }

        case ActionKind::SetWifiEnabled:
            if (!SysInfoService::setWifiEnabled(a.boolVal)) {
                PowerService::openWindowsSettings(L"ms-settings:network-wifi");
            } else {
                app.state.sys.wifiEnabled = a.boolVal;
                dispatchAction(app, Action::simple(ActionKind::RefreshNetworks));
                if (app.state.activeDrawer == DrawerId::ControlCenter) app.dirtyDrawer = true;
            }
            break;

        case ActionKind::ConnectNetwork:
            if (!a.strVal.empty()) {
                if (SysInfoService::connectWifi(a.strVal)) {
                    pushToastInternal(app, L"Connecting Wi-Fi", a.strVal, ToastKind::Info, 2600);
                    dispatchAction(app, Action::simple(ActionKind::RefreshNetworks));
                } else {
                    PowerService::openWindowsSettings(L"ms-settings:network-wifi");
                    closeActiveDrawer(app);
                }
            }
            break;

        case ActionKind::RefreshWeather:
            if (!app.state.config.showWeather) {
                pushToastInternal(app, L"Weather Disabled",
                                  L"Enable \"showWeather\": true in shell.json to fetch weather.",
                                  ToastKind::Info, 2800);
                break;
            }
            app.weather.refreshNow();
            app.state.weather = app.weather.getInfo();
            if (app.dashboard.isVisibleOrAnimating()) app.dirtyDash = true;
            break;

        case ActionKind::PowerLock:
            closeActiveDrawer(app);
            PowerService::lock();
            break;

        case ActionKind::PowerSleep:
            closeActiveDrawer(app);
            PowerService::sleep();
            break;

        case ActionKind::PowerSignOut:
            closeActiveDrawer(app);
            app.power.restoreTaskbar();
            PowerService::signOut();
            break;

        case ActionKind::PowerRestart:
            closeActiveDrawer(app);
            app.power.restoreTaskbar();
            PowerService::restart();
            break;

        case ActionKind::PowerShutdown:
            closeActiveDrawer(app);
            app.power.restoreTaskbar();
            PowerService::shutdown();
            break;

        case ActionKind::RestartElevated: {
            closeActiveDrawer(app);
            app.power.restoreTaskbar();
            if (PowerService::restartElevated()) {
                app.quitting = true;
                PostQuitMessage(0);
            } else {
                pushToastInternal(app, L"Elevation Cancelled", L"Could not relaunch as administrator.", ToastKind::Warning);
            }
            break;
        }

        case ActionKind::ToggleAutoStart: {
            const bool wantEnabled = !app.state.autoStart;
            std::wstring err;
            const bool ok = PowerService::setAutoStartEnabled(wantEnabled, &err);
            app.state.autoStart = PowerService::isAutoStartEnabled();
            if (app.state.activeDrawer == DrawerId::ControlCenter) {
                app.dirtyDrawer = true;
                app.animating = true;
            }
            if (ok) {
                pushToastInternal(app, L"Autostart",
                                  app.state.autoStart ? L"Enabled (starts on sign-in)" : L"Disabled",
                                  ToastKind::Success, 2600);
            } else {
                pushToastInternal(app, L"Autostart",
                                  err.empty() ? L"Could not update startup setting." : err,
                                  ToastKind::Error, 4200);
            }
            break;
        }

        case ActionKind::InstallStartup: {
            std::wstring err;
            if (PowerService::installStartupTask(&err)) {
                app.state.autoStart = PowerService::isAutoStartEnabled();
                if (app.state.activeDrawer == DrawerId::ControlCenter) app.dirtyDrawer = true;
                pushToastInternal(app, L"Instant Startup Installed",
                                  L"Task Scheduler registered (RunLevel: Highest, 0s delay).",
                                  ToastKind::Success, 4200);
            } else {
                pushToastInternal(app, L"Startup Install Failed",
                                  err.empty() ? L"Run as administrator or use the Autostart toggle." : err,
                                  ToastKind::Error, 5000);
            }
            break;
        }

        case ActionKind::ShowOsd:
            showOsdInternal(app, static_cast<OsdKind>(a.intVal), a.floatVal, a.boolVal);
            break;

        case ActionKind::PushToast:
            pushToastInternal(app, a.strVal, a.strVal2, static_cast<ToastKind>(a.intVal));
            break;

        case ActionKind::DismissToast: {
            auto& tv = app.state.toasts;
            tv.erase(std::remove_if(tv.begin(), tv.end(), [&](const ToastItem& item) {
                return item.id == a.intVal;
            }), tv.end());
            app.dirtyPassive = true;
            app.animating = true;
            break;
        }

        case ActionKind::DismissNotification: {
            auto& nv = app.state.notifications;
            nv.erase(std::remove_if(nv.begin(), nv.end(), [&](const NotificationItem& item) {
                return item.id == a.intVal;
            }), nv.end());
            int unread = 0;
            for (const auto& item : nv) if (!item.read) ++unread;
            app.state.unreadNotifications = unread;
            app.dirtyBar = true;
            if (app.state.activeDrawer == DrawerId::Notifications) app.dirtyDrawer = true;
            break;
        }

        case ActionKind::ClearAllNotifications:
            app.state.notifications.clear();
            app.state.unreadNotifications = 0;
            app.dirtyBar = true;
            if (app.state.activeDrawer == DrawerId::Notifications) app.dirtyDrawer = true;
            break;

        case ActionKind::MarkNotificationsRead:
            for (auto& item : app.state.notifications) item.read = true;
            app.state.unreadNotifications = 0;
            app.dirtyBar = true;
            if (app.state.activeDrawer == DrawerId::Notifications) app.dirtyDrawer = true;
            break;

        case ActionKind::LaunchOrFocusDock: {
            if (a.intVal >= 0 && a.intVal < static_cast<int>(app.state.dockItems.size())) {
                const auto item = app.state.dockItems[a.intVal];
                if (!app.workspaces.focusOrCycleAppByPath(item.path)) {
                    AppIndexService::launch(item.path, item.args);
                }
                if (app.state.config.dockAutoHide && !app.state.isOnDesktop && !app.dockForceReveal) {
                    setDockReveal(app, false);
                }
            }
            break;
        }

        case ActionKind::PinToDock: {
            if (a.strVal.empty()) break;
            std::wstring key = lowerCopy(a.strVal);
            bool exists = false;
            for (const auto& d : app.state.dockItems) {
                if (lowerCopy(d.path) == key) { exists = true; break; }
            }
            if (exists) {
                pushToastInternal(app, L"Dock", L"Already pinned to Dock", ToastKind::Info, 2000);
                break;
            }
            const size_t maxPinned = static_cast<size_t>(std::clamp(app.state.config.dockMaxPinned, 1, 15));
            if (app.state.dockItems.size() >= maxPinned) {
                pushToastInternal(app, L"Dock Full",
                                  L"Unpin an app first (max " + std::to_wstring(maxPinned) + L" slots).",
                                  ToastKind::Warning, 2600);
                break;
            }
            DockItem item;
            item.path = a.strVal;
            item.name = a.strVal2.empty() ? a.strVal : a.strVal2;
            app.state.dockItems.push_back(std::move(item));
            app.state.windows = app.workspaces.enumerateWindows();
            AppIndexService::refreshDockItemIconsAndStatus(app.state.dockItems, app.state.windows);
            AppIndexService::saveDockItems(app.state.dockItems);
            app.dock.layout(app.state);
            app.dirtyDock = true;
            break;
        }

        case ActionKind::UnpinFromDock: {
            if (a.intVal >= 0 && a.intVal < static_cast<int>(app.state.dockItems.size())) {
                app.state.dockItems.erase(app.state.dockItems.begin() + a.intVal);
                AppIndexService::saveDockItems(app.state.dockItems);
                app.dock.layout(app.state);
                app.dirtyDock = true;
                app.animating = true;
            }
            break;
        }

        case ActionKind::PinActiveWindowToDock: {
            HWND fg = app.state.ws.activeHwnd;
            if (!fg) break;
            std::wstring exe = app.workspaces.getExecutablePath(fg);
            if (exe.empty()) {
                pushToastInternal(app, L"Dock", L"Could not resolve active app path.", ToastKind::Warning, 2400);
                break;
            }
            std::wstring name = app.state.ws.activeExe;
            if (name.empty()) {
                size_t slash = exe.find_last_of(L"\\/");
                name = (slash != std::wstring::npos) ? exe.substr(slash + 1) : exe;
            }
            if (name.size() > 4 && lowerCopy(name.substr(name.size() - 4)) == L".exe") {
                name.resize(name.size() - 4);
            }
            dispatchAction(app, Action{ ActionKind::PinToDock, DrawerId::None, 0, 0.0f, false, nullptr, exe, name });
            pushToastInternal(app, L"Pinned to Dock", name, ToastKind::Success, 2200);
            break;
        }

        case ActionKind::RefreshTray:
            app.state.trayIcons = app.tray.enumerate();
            if (app.state.activeDrawer == DrawerId::Tray) {
                app.dirtyDrawer = true;
                app.animating = true;
            }
            break;

        case ActionKind::TrayIconClick: {
            POINT pt{};
            GetCursorPos(&pt);
            UINT cbMsg = static_cast<UINT>(wcstoul(a.strVal.c_str(), nullptr, 10));
            UINT uid = static_cast<UINT>(a.intVal);
            int btn = static_cast<int>(std::round(a.floatVal));
            HWND targetHwnd = a.hwndVal;
            closeActiveDrawer(app);
            if (targetHwnd && cbMsg != 0) {
                TrayService::sendClick(targetHwnd, uid, cbMsg, btn, pt);
            }
            break;
        }

        case ActionKind::OpenBarContextMenu: {
            POINT pt{};
            GetCursorPos(&pt);
            HMENU menu = CreatePopupMenu();
            if (!menu) break;

            enum MenuId : UINT {
                M_OPEN_LAUNCHER = 1, M_OPEN_SETTINGS, M_RELOAD_WALL, M_TOGGLE_TASKBAR, M_TOGGLE_BORDER, M_EXIT,
                M_OPEN_DASHBOARD, M_TIME_SETTINGS,
                M_OPEN_NOTIFS, M_TOGGLE_DND, M_CLEAR_NOTIFS,
                M_OPEN_CC, M_NET_SETTINGS, M_SOUND_SETTINGS, M_TOGGLE_NIGHTLIGHT,
                M_OPEN_SESSION, M_LOCK, M_SLEEP, M_RESTART, M_SHUTDOWN,
                M_OPEN_TRAY,
            };

            switch (a.intVal) {
                case 0: // Brand
                    AppendMenuW(menu, MF_STRING, M_OPEN_LAUNCHER, L"Open Launcher");
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING, M_OPEN_SETTINGS, L"Open shell.json");
                    AppendMenuW(menu, MF_STRING, M_RELOAD_WALL, L"Refresh Wallpaper Theme");
                    AppendMenuW(menu, MF_STRING | (app.state.taskbarHidden ? MF_CHECKED : 0), M_TOGGLE_TASKBAR, L"Hide Windows Taskbar");
                    AppendMenuW(menu, MF_STRING | (app.state.config.borderEnabled ? MF_CHECKED : 0), M_TOGGLE_BORDER, L"Show Frame Border");
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING, M_EXIT, L"Exit Shell");
                    break;
                case 2: // Clock
                    AppendMenuW(menu, MF_STRING, M_OPEN_DASHBOARD, L"Open Dashboard");
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING, M_TIME_SETTINGS, L"Date & Time Settings");
                    break;
                case 3: // Bell / Notifications
                    AppendMenuW(menu, MF_STRING, M_OPEN_NOTIFS, L"Open Notifications");
                    AppendMenuW(menu, MF_STRING | (app.state.dnd ? MF_CHECKED : 0), M_TOGGLE_DND, L"Do Not Disturb");
                    AppendMenuW(menu, MF_STRING | (app.state.notifications.empty() ? MF_GRAYED : 0), M_CLEAR_NOTIFS, L"Clear All Notifications");
                    break;
                case 4: // Status / Control Center
                    AppendMenuW(menu, MF_STRING, M_OPEN_CC, L"Open Control Center");
                    AppendMenuW(menu, MF_STRING, M_OPEN_TRAY, L"Open System Tray");
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING | (app.state.sys.nightLightEnabled ? MF_CHECKED : 0), M_TOGGLE_NIGHTLIGHT, L"Night Light");
                    AppendMenuW(menu, MF_STRING, M_NET_SETTINGS, L"Network Settings");
                    AppendMenuW(menu, MF_STRING, M_SOUND_SETTINGS, L"Sound Settings");
                    break;
                case 5: // Power
                default:
                    AppendMenuW(menu, MF_STRING, M_OPEN_SESSION, L"Open Session Menu");
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING, M_LOCK, L"Lock");
                    AppendMenuW(menu, MF_STRING, M_SLEEP, L"Sleep");
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING, M_RESTART, L"Restart");
                    AppendMenuW(menu, MF_STRING, M_SHUTDOWN, L"Shut Down");
                    break;
            }

            SetForegroundWindow(app.msgHwnd);
            UINT chosen = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                           pt.x, pt.y, app.msgHwnd, nullptr);
            PostMessageW(app.msgHwnd, WM_NULL, 0, 0);
            DestroyMenu(menu);

            switch (chosen) {
                case M_OPEN_LAUNCHER:    openDrawer(app, DrawerId::Launcher); break;
                case M_OPEN_SETTINGS:    dispatchAction(app, Action::simple(ActionKind::OpenSettings)); break;
                case M_RELOAD_WALL:      dispatchAction(app, Action::simple(ActionKind::ReloadWallpaper)); break;
                case M_TOGGLE_TASKBAR:   dispatchAction(app, Action::simple(ActionKind::ToggleTaskbar)); break;
                case M_TOGGLE_BORDER:    dispatchAction(app, Action::simple(ActionKind::ToggleBorder)); break;
                case M_EXIT:             dispatchAction(app, Action::simple(ActionKind::ExitShell)); break;
                case M_OPEN_DASHBOARD:   openDrawer(app, DrawerId::Dashboard); break;
                case M_TIME_SETTINGS:    PowerService::openWindowsSettings(L"ms-settings:dateandtime"); break;
                case M_OPEN_NOTIFS:      openDrawer(app, DrawerId::Notifications); break;
                case M_TOGGLE_DND:       dispatchAction(app, Action::simple(ActionKind::ToggleDnd)); break;
                case M_CLEAR_NOTIFS:     dispatchAction(app, Action::simple(ActionKind::ClearAllNotifications)); break;
                case M_OPEN_CC:          openDrawer(app, DrawerId::ControlCenter); break;
                case M_OPEN_TRAY:        openDrawer(app, DrawerId::Tray); break;
                case M_TOGGLE_NIGHTLIGHT:dispatchAction(app, Action::simple(ActionKind::ToggleNightLight)); break;
                case M_NET_SETTINGS:     PowerService::openWindowsSettings(L"ms-settings:network-status"); break;
                case M_SOUND_SETTINGS:   PowerService::openWindowsSettings(L"ms-settings:sound"); break;
                case M_OPEN_SESSION:     openDrawer(app, DrawerId::Session); break;
                case M_LOCK:             PowerService::lock(); break;
                case M_SLEEP:            PowerService::sleep(); break;
                case M_RESTART:          app.power.restoreTaskbar(); PowerService::restart(); break;
                case M_SHUTDOWN:         app.power.restoreTaskbar(); PowerService::shutdown(); break;
                default: break;
            }
            break;
        }
    }
}

// ============================================================================
// CLI Command Handler (also receives IPC WM_COPYDATA)
// ============================================================================

void applyCliArgs(ShellApp& app, const std::vector<std::wstring>& args) {
    for (size_t i = 0; i < args.size(); ++i) {
        std::wstring flag = lowerCopy(args[i]);
        if (flag == L"--open" && i + 1 < args.size()) {
            std::wstring target = lowerCopy(args[++i]);
            if (target == L"dashboard")          openDrawer(app, DrawerId::Dashboard);
            else if (target == L"launcher")      openDrawer(app, DrawerId::Launcher);
            else if (target == L"controlcenter") openDrawer(app, DrawerId::ControlCenter);
            else if (target == L"controlcenter-net") {
                openDrawer(app, DrawerId::ControlCenter);
                app.controlCenter.openNetworkMenu(true);
                dispatchAction(app, Action::simple(ActionKind::RefreshNetworks));
                app.dirtyDrawer = true;
            }
            else if (target == L"session")       openDrawer(app, DrawerId::Session);
            else if (target == L"alttab")        openDrawer(app, DrawerId::AltTab);
            else if (target == L"notifications") openDrawer(app, DrawerId::Notifications);
            else if (target == L"tray")          openDrawer(app, DrawerId::Tray);
            else if (target == L"none") {
                closeActiveDrawer(app);
                if (app.state.dashboardVisible) {
                    app.dashForceReveal = false;
                    if (app.state.isOnDesktop) app.dashForceHideOnDesktop = true;
                    setDashReveal(app, false);
                }
            }
        } else if (flag == L"--dock" && i + 1 < args.size()) {
            std::wstring mode = lowerCopy(args[++i]);
            if (mode == L"show") {
                app.dockForceReveal = true;
                setDockReveal(app, true);
            } else if (mode == L"hide") {
                app.dockForceReveal = false;
                setDockReveal(app, false);
            }
        } else if (flag == L"--theme" && i + 1 < args.size()) {
            std::wstring t = lowerCopy(args[++i]);
            dispatchAction(app, Action{ ActionKind::SetDarkMode, DrawerId::None, 0, 0.0f, t != L"light" });
        } else if (flag == L"--osd") {
            app.state.audio = app.audio.getInfo();
            showOsdInternal(app, OsdKind::Volume, app.state.audio.volume, app.state.audio.muted);
        } else if (flag == L"--toast" && i + 1 < args.size()) {
            pushToastInternal(app, L"System", args[++i], ToastKind::Info);
        } else if (flag == L"--shell-boot") {
            // Boot-only flag; ignored when forwarded to an already-running instance.
        } else if (flag == L"--exit") {
            dispatchAction(app, Action::simple(ActionKind::ExitShell));
        }
    }
}

// ============================================================================
// Periodic Tick & Animation Step
// ============================================================================

void onMetricsTimer(ShellApp& app) {
    app.state.nowMs = nowMs();
    app.state.nowSec = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - app.startTime).count();

    app.sysinfo.refresh();
    app.state.sys = app.sysinfo.getMetrics();

    // Detect external Win+Tab / Win+Ctrl+Arrow desktop switches cleanly
    if (app.workspaces.checkDesktopChangedAndNotify()) {
        const GUID curId = app.workspaces.getCurrentDesktopId();
        if (!IsEqualGUID(curId, app.lastDesktopId)) {
            app.wm.onDesktopWillSwitch(app.lastDesktopId);
            app.lastDesktopId = curId;
            app.wm.onDesktopChanged(curId, app.workspaces.getCurrent());
        }
        app.state.ws = app.workspaces.getInfo();
        syncDesktopNames(app);
        pinShellWindowsToAllDesktops(app);
        enforceTaskbarIfActive(app);
        updateFullscreenState(app);
        raiseTopmost(app);
        app.dirtyBar = true;
        app.animating = true;
    } else {
        app.state.ws = app.workspaces.getInfo();
    }

    if (app.state.taskbarHidden || app.pendingTaskbarHide) {
        enforceTaskbarIfActive(app);
    }

    if (app.state.config.showWeather && app.lastWeatherRefreshMs != 0) {
        const int mins = std::clamp(app.state.config.weatherRefreshMinutes, 5, 240);
        if (mins < 30 && (app.state.nowMs - app.lastWeatherRefreshMs) >= static_cast<uint64_t>(mins) * 60000ULL) {
            app.lastWeatherRefreshMs = app.state.nowMs;
            app.weather.refreshNow();
        }
    }

    app.state.audio = app.audio.getInfo();

    // Fullscreen auto-hide (also politely suspends AppBar work area reservation)
    updateFullscreenState(app);

    // Track whether user is on empty desktop -> auto-reveal Dock & top Dashboard with identical rules
    const bool onDesk = app.workspaces.isDesktopFocused();
    const bool deskChanged = (onDesk != app.state.isOnDesktop);
    if (deskChanged) {
        app.state.isOnDesktop = onDesk;
        if (!onDesk) {
            app.dashForceHideOnDesktop = false;
        }
    }
    if (app.state.config.dockEnabled) {
        if (deskChanged) {
            if (onDesk || !app.state.config.dockAutoHide) {
                setDockReveal(app, true);
            } else if (!app.dockForceReveal && !app.dock.isHoveringPanel()) {
                setDockReveal(app, false);
            }
        } else if (!app.state.config.dockAutoHide && app.state.activeDrawer == DrawerId::None &&
                   !app.state.fullscreenHidden && app.state.shellVisible &&
                   !app.dock.isVisibleOrAnimating()) {
            setDockReveal(app, true);
        }
    }
    if (deskChanged) {
        if ((onDesk && !app.dashForceHideOnDesktop) || !app.state.config.dockAutoHide) {
            setDashReveal(app, true);
        } else if (!app.dashForceReveal && !app.dashboard.isHoveringPanel()) {
            setDashReveal(app, false);
        }
    } else if (!app.state.config.dockAutoHide && app.state.activeDrawer == DrawerId::None &&
               !app.state.fullscreenHidden && app.state.shellVisible &&
               !app.dashboard.isVisibleOrAnimating()) {
        setDashReveal(app, true);
    }

    // Expire OSD
    if (app.state.osd.active && app.state.nowMs >= app.state.osd.hideAtMs) {
        app.state.osd.active = false;
        app.dirtyPassive = true;
        app.animating = true;
    }

    // Skip redundant GPU repaints of Bar at idle
    static int lastClockMin = -1;
    static int lastClockSec = -1;
    static bool lastNetConn = false;
    static bool lastNetWifi = false;
    static float lastBatPct = -1.0f;
    static bool lastBatChg = false;
    static float lastVol = -1.0f;
    static bool lastMuted = false;
    static int lastWsCur = -1;
    static int lastWsCount = -1;
    static HICON lastIcon = nullptr;
    static std::wstring lastTitle;

    SYSTEMTIME st{};
    GetLocalTime(&st);
    bool barChanged = (st.wMinute != lastClockMin) ||
                      (app.state.config.showClockSeconds && st.wSecond != lastClockSec) ||
                      (app.state.sys.netConnected != lastNetConn) ||
                      (app.state.sys.netIsWifi != lastNetWifi) ||
                      (app.state.sys.hasBattery && (std::fabs(app.state.sys.batteryPercent - lastBatPct) > 0.5f || app.state.sys.batteryCharging != lastBatChg)) ||
                      (std::fabs(app.state.audio.volume - lastVol) > 0.005f) ||
                      (app.state.audio.muted != lastMuted) ||
                      (app.state.ws.current != lastWsCur) ||
                      (app.state.ws.count != lastWsCount) ||
                      (app.state.ws.activeIconHandle != lastIcon) ||
                      (app.state.ws.activeTitle != lastTitle);

    if (barChanged) {
        lastClockMin = st.wMinute;
        lastClockSec = st.wSecond;
        lastNetConn = app.state.sys.netConnected;
        lastNetWifi = app.state.sys.netIsWifi;
        lastBatPct = app.state.sys.batteryPercent;
        lastBatChg = app.state.sys.batteryCharging;
        lastVol = app.state.audio.volume;
        lastMuted = app.state.audio.muted;
        lastWsCur = app.state.ws.current;
        lastWsCount = app.state.ws.count;
        lastIcon = app.state.ws.activeIconHandle;
        lastTitle = app.state.ws.activeTitle;
        app.dirtyBar = true;
    }

    if (app.dashboard.isVisibleOrAnimating()) {
        app.dirtyDash = true;
        app.animating = true;
    }
    if (app.state.activeDrawer == DrawerId::ControlCenter) {
        app.dirtyDrawer = true;
        app.animating = true;
    }
    if (app.state.activeDrawer == DrawerId::Tray) {
        auto nextTray = app.tray.enumerate();
        if (app.tray.lastEnumerateChanged()) {
            app.state.trayIcons = std::move(nextTray);
            app.dirtyDrawer = true;
            app.animating = true;
        }
    }
}

template <typename SetRevealFn>
void stepEdgeReveal(bool autoHide, bool onDesktop,
                    bool forceReveal, bool forceHideOnDesktop,
                    bool isHovering, bool atEdge,
                    bool isVisibleOrAnimating, bool revealTarget,
                    uint64_t revealDelay, uint64_t hideDelay,
                    uint64_t& revealHoverMs, uint64_t& leaveMs,
                    uint64_t tNow, SetRevealFn&& setReveal) {
    const bool keepAlways = !autoHide;
    const bool deskWant = onDesktop && !forceHideOnDesktop;
    const bool immediateWant = keepAlways || deskWant || forceReveal || isHovering;
    if (immediateWant) {
        leaveMs = 0;
        revealHoverMs = 0;
        if (!revealTarget) {
            setReveal(true);
        }
    } else if (atEdge) {
        leaveMs = 0;
        if (!revealTarget) {
            if (revealDelay == 0) {
                setReveal(true);
            } else if (revealHoverMs == 0) {
                revealHoverMs = tNow;
            } else if (tNow - revealHoverMs >= revealDelay) {
                revealHoverMs = 0;
                setReveal(true);
            }
        }
    } else if (isVisibleOrAnimating) {
        revealHoverMs = 0;
        if (leaveMs == 0) {
            leaveMs = tNow;
        } else if (tNow - leaveMs >= hideDelay) {
            leaveMs = 0;
            setReveal(false);
        }
    } else {
        revealHoverMs = 0;
    }
}

void onEdgeTimer(ShellApp& app) {
    if (!app.state.shellVisible || app.state.fullscreenHidden) {
        app.edgeHoverTarget = DrawerId::None;
        return;
    }

    POINT pt{};
    if (!GetCursorPos(&pt)) return;
    float px = static_cast<float>(pt.x);
    float py = static_cast<float>(pt.y);
    uint64_t tNow = nowMs();

    const uint64_t hideDelay = static_cast<uint64_t>(std::clamp(app.state.config.dockHideDelayMs, 0, 3000));

    // Bottom-edge opened Start menu / Launcher auto-hide when cursor leaves
    if (app.state.activeDrawer == DrawerId::Launcher && (app.launcherEdgeOpened || app.launcherClosing)) {
        const Rect botTrig = geom::bottomEdgeTriggerRect(app.state.monitorW, app.state.monitorH, app.state.config);
        const bool inLauncherOrTrig = app.activeDrawerRect.contains(px, py) || botTrig.contains(px, py);

        // Promote to explicit open if user starts typing or opens a context menu
        if (app.launcherEdgeOpened &&
            (!app.launcher.query().empty() || app.launcher.hasContextMenuOpen())) {
            app.launcherEdgeOpened = false;
            app.launcherClosing = false;
            app.launcherLeaveMs = 0;
            return;
        }

        if (inLauncherOrTrig) {
            app.launcherLeaveMs = 0;
            if (app.launcherClosing) {
                // Smoothly reverse slide-down if cursor returns mid-hide
                app.launcherClosing = false;
                app.launcherEdgeOpened = true;
                app.launcher.reopenFromClose(app.state);
                app.dirtyDrawer = true;
                app.dirtyFrame = true;
                app.animating = true;
            }
        } else if (app.launcherEdgeOpened && !app.launcherClosing) {
            if (app.launcherLeaveMs == 0) {
                app.launcherLeaveMs = tNow;
            } else if (tNow - app.launcherLeaveMs >= hideDelay) {
                app.launcherEdgeOpened = false;
                app.launcherLeaveMs = 0;
                app.launcherClosing = true;
                app.launcher.onClose();
                app.dirtyDrawer = true;
                app.dirtyFrame = true;
                app.animating = true;
            }
        }
        app.edgeHoverTarget = DrawerId::None;
        return;
    }

    if (app.state.activeDrawer != DrawerId::None) {
        app.edgeHoverTarget = DrawerId::None;
        return;
    }

    const float trigW = std::clamp(app.state.config.dockEdgeTriggerWidth, 1.0f, 16.0f);
    const uint64_t revealDelay = static_cast<uint64_t>(std::clamp(app.state.config.dockRevealDelayMs, 0, 1000));

    // Right-edge auto-hide Dock trigger (independent of edgeTriggers!)
    if (app.state.config.dockEnabled) {
        const bool atRightEdge = (px >= app.state.monitorW - trigW) &&
                                 (py >= app.state.monitorH * 0.14f && py <= app.state.monitorH * 0.86f);
        stepEdgeReveal(app.state.config.dockAutoHide, app.state.isOnDesktop,
                       app.dockForceReveal, false,
                       app.dock.isHoveringPanel(), atRightEdge,
                       app.dock.isVisibleOrAnimating(), app.dock.isRevealing(),
                       revealDelay, hideDelay,
                       app.dockRevealHoverMs, app.dockLeaveMs, tNow,
                       [&app](bool show) { setDockReveal(app, show); });
    }

    // Top-edge auto-hide Dashboard (Calendar + Specs) — exact same hide/reveal rules as the right Dock
    {
        const Rect dashNom = DashboardModule::getNominalBounds(app.state);
        const float topTrigH = std::clamp(std::max(trigW, app.state.config.edgeTriggerHeight), 2.0f, 16.0f);
        const bool atTopEdge = (py <= topTrigH) && (px >= dashNom.left() && px <= dashNom.right());
        const bool cursorInDash = app.dashboard.isVisibleOrAnimating() &&
                                  app.dashboard.getPanelRect(app.state).contains(px, py);
        stepEdgeReveal(app.state.config.dockAutoHide, app.state.isOnDesktop,
                       app.dashForceReveal, app.dashForceHideOnDesktop,
                       app.dashboard.isHoveringPanel() || cursorInDash, atTopEdge,
                       app.dashboard.isVisibleOrAnimating(), app.dashboard.isRevealing(),
                       revealDelay, hideDelay,
                       app.dashRevealHoverMs, app.dashLeaveMs, tNow,
                       [&app](bool show) { setDashReveal(app, show); });
    }

    if (!app.state.config.edgeTriggers) {
        app.edgeHoverTarget = DrawerId::None;
        return;
    }

    DrawerId hit = DrawerId::None;
    if (geom::bottomEdgeTriggerRect(app.state.monitorW, app.state.monitorH, app.state.config).contains(px, py)) {
        hit = DrawerId::Launcher;
    }

    const uint64_t edgeDelay = static_cast<uint64_t>(std::clamp(app.state.config.edgeTriggerDelayMs, 0, 1000));
    if (hit != DrawerId::None) {
        if (hit != app.edgeHoverTarget) {
            app.edgeHoverTarget = hit;
            app.edgeHoverStartMs = tNow;
            if (edgeDelay == 0) {
                app.edgeHoverTarget = DrawerId::None;
                openDrawer(app, hit);
                if (hit == DrawerId::Launcher && app.state.activeDrawer == DrawerId::Launcher) {
                    app.launcherEdgeOpened = true;
                    app.launcherClosing = false;
                    app.launcherLeaveMs = 0;
                }
            }
        } else if (tNow - app.edgeHoverStartMs >= edgeDelay) {
            app.edgeHoverTarget = DrawerId::None;
            openDrawer(app, hit);
            if (hit == DrawerId::Launcher && app.state.activeDrawer == DrawerId::Launcher) {
                app.launcherEdgeOpened = true;
                app.launcherClosing = false;
                app.launcherLeaveMs = 0;
            }
        }
    } else {
        app.edgeHoverTarget = DrawerId::None;
    }
}

void stepAnimations(ShellApp& app, float dt) {
    app.state.nowMs = nowMs();
    app.state.nowSec = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - app.startTime).count();

    bool any = false;

    if (app.paletteAnim.update(dt, app.state.palette)) {
        any = true;
        markAllDirty(app);
    }

    if (app.filletAnim.update(dt)) {
        any = true;
        app.dirtyFrame = true;
    }

    if (app.bar.update(dt, app.state)) {
        any = true;
        app.dirtyBar = true;
    }

    if (app.state.activeDrawer != DrawerId::None) {
        if (auto* mod = getDrawerModule(app, app.state.activeDrawer)) {
            const float prevLauncherProg = (app.state.activeDrawer == DrawerId::Launcher)
                ? app.launcher.revealProgress() : 0.0f;
            if (mod->update(dt, app.state)) {
                any = true;
                app.dirtyDrawer = true;
                if (app.state.activeDrawer == DrawerId::Launcher &&
                    std::fabs(app.launcher.revealProgress() - prevLauncherProg) > 0.0005f) {
                    app.dirtyFrame = true;
                }
            } else if (app.state.activeDrawer == DrawerId::Launcher && app.launcherClosing &&
                       !app.launcher.isVisibleOrAnimating()) {
                app.launcherClosing = false;
                closeActiveDrawer(app);
                any = true;
            }
        }
    }

    if (app.state.osd.active && app.state.nowMs >= app.state.osd.hideAtMs) {
        app.state.osd.active = false;
        app.dirtyPassive = true;
        any = true;
    }

    bool osdActive = app.osd.update(dt, app.state);
    bool toastActive = app.toasts.update(dt, app.state);
    if (osdActive || toastActive) {
        any = true;
        app.dirtyPassive = true;
    }

    if (app.dock.isVisibleOrAnimating()) {
        if (app.dock.update(dt, app.state)) {
            any = true;
            app.dirtyDock = true;
        } else if (!app.dock.isVisibleOrAnimating()) {
            app.dirtyDock = true; // hide DockWindow cleanly
        }
    }

    if (app.dashboard.isVisibleOrAnimating()) {
        const float prevProg = app.dashboard.revealProgress();
        if (app.dashboard.update(dt, app.state)) {
            any = true;
            app.dirtyDash = true;
            if (std::fabs(app.dashboard.revealProgress() - prevProg) > 0.0005f) {
                app.dirtyFrame = true;
            }
        } else if (!app.dashboard.isVisibleOrAnimating()) {
            app.dirtyDash = true; // hide DashWindow cleanly
            app.dirtyFrame = true;
            if (app.state.dashboardVisible) {
                app.state.dashboardVisible = false;
                app.dirtyBar = true;
            }
        }
    }

    app.animating = any;
}

// ============================================================================
// Window Procedures
// ============================================================================

LRESULT CALLBACK FrameWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCHITTEST:      return HTTRANSPARENT;
        case WM_MOUSEACTIVATE:  return MA_NOACTIVATE;
        case WM_ERASEBKGND:     return 1;
        case WM_PAINT:          ValidateRect(hwnd, nullptr); return 0;
        default:                return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

LRESULT CALLBACK PassiveWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCHITTEST:      return HTTRANSPARENT;
        case WM_MOUSEACTIVATE:  return MA_NOACTIVATE;
        case WM_ERASEBKGND:     return 1;
        case WM_PAINT:          ValidateRect(hwnd, nullptr); return 0;
        default:                return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

LRESULT CALLBACK DockWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (!g_app) return DefWindowProcW(hwnd, msg, wp, lp);
    auto& app = *g_app;

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            ValidateRect(hwnd, nullptr);
            return 0;

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_MOUSEMOVE: {
            if (!app.dockMouseTracked) {
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
                app.dockMouseTracked = true;
            }
            float x = static_cast<float>(GET_X_LPARAM(lp));
            float y = static_cast<float>(GET_Y_LPARAM(lp));
            if (app.dock.onMouseMove(x, y, app.state)) {
                app.dirtyDock = true;
                app.animating = true;
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            app.dockMouseTracked = false;
            app.dock.onMouseLeave();
            app.dirtyDock = true;
            app.animating = true;
            return 0;

        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN: {
            float x = static_cast<float>(GET_X_LPARAM(lp));
            float y = static_cast<float>(GET_Y_LPARAM(lp));
            int btn = (msg == WM_LBUTTONDOWN) ? 0 : 1;
            if (app.dock.onMouseDown(x, y, btn, app.state)) {
                app.dirtyDock = true;
                app.animating = true;
            }
            return 0;
        }

        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

LRESULT CALLBACK DashWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (!g_app) return DefWindowProcW(hwnd, msg, wp, lp);
    auto& app = *g_app;

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            ValidateRect(hwnd, nullptr);
            return 0;

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_MOUSEMOVE: {
            if (!app.dashMouseTracked) {
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
                app.dashMouseTracked = true;
            }
            float x = static_cast<float>(GET_X_LPARAM(lp));
            float y = static_cast<float>(GET_Y_LPARAM(lp));
            if (app.dashboard.onMouseMove(x, y, app.state)) {
                app.dirtyDash = true;
                app.animating = true;
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            app.dashMouseTracked = false;
            app.dashboard.onMouseLeave();
            app.dirtyDash = true;
            app.animating = true;
            return 0;

        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN: {
            float x = static_cast<float>(GET_X_LPARAM(lp));
            float y = static_cast<float>(GET_Y_LPARAM(lp));
            int btn = (msg == WM_LBUTTONDOWN) ? 0 : 1;
            if (app.dashboard.onMouseDown(x, y, btn, app.state)) {
                app.dirtyDash = true;
                app.animating = true;
            }
            return 0;
        }

        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

LRESULT CALLBACK BarWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (!g_app) return DefWindowProcW(hwnd, msg, wp, lp);
    auto& app = *g_app;

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            ValidateRect(hwnd, nullptr);
            return 0;

        case WM_MOUSEACTIVATE:
            return app.barKbFocusActive ? MA_ACTIVATE : MA_NOACTIVATE;

        case WM_KILLFOCUS:
            releaseBarKeyboardFocus(app);
            return 0;

        case WM_KEYDOWN:
            if (app.barKbFocusActive) {
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
                if (app.bar.onKeyDown(static_cast<UINT>(wp), ctrl, shift, alt, app.state)) {
                    if (!app.bar.isKeyboardFocused()) {
                        releaseBarKeyboardFocus(app);
                    }
                    app.dirtyBar = true;
                    app.animating = true;
                    return 0;
                }
                if (wp == VK_ESCAPE) {
                    releaseBarKeyboardFocus(app);
                    return 0;
                }
            }
            return 0;

        case WM_MOUSEMOVE: {
            if (!app.barMouseTracked) {
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
                app.barMouseTracked = true;
            }
            float x = static_cast<float>(GET_X_LPARAM(lp));
            float y = static_cast<float>(GET_Y_LPARAM(lp));
            if (app.bar.onMouseMove(x, y, app.state)) {
                app.dirtyBar = true;
                app.animating = true;
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            app.barMouseTracked = false;
            app.bar.onMouseLeave();
            app.dirtyBar = true;
            app.animating = true;
            return 0;

        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN: {
            float x = static_cast<float>(GET_X_LPARAM(lp));
            float y = static_cast<float>(GET_Y_LPARAM(lp));
            int btn = (msg == WM_LBUTTONDOWN) ? 0 : ((msg == WM_RBUTTONDOWN) ? 1 : 2);
            if (app.bar.onMouseDown(x, y, btn, app.state)) {
                app.dirtyBar = true;
                app.animating = true;
            }
            if (app.barKbFocusActive && !app.bar.isKeyboardFocused()) {
                releaseBarKeyboardFocus(app);
            }
            return 0;
        }

        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP: {
            float x = static_cast<float>(GET_X_LPARAM(lp));
            float y = static_cast<float>(GET_Y_LPARAM(lp));
            int btn = (msg == WM_LBUTTONUP) ? 0 : ((msg == WM_RBUTTONUP) ? 1 : 2);
            if (app.bar.onMouseUp(x, y, btn, app.state)) {
                app.dirtyBar = true;
                app.animating = true;
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(hwnd, &pt);
            float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / static_cast<float>(WHEEL_DELTA);
            if (app.bar.onMouseWheel(static_cast<float>(pt.x), static_cast<float>(pt.y), delta, app.state)) {
                app.dirtyBar = true;
                app.animating = true;
            }
            return 0;
        }

        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

LRESULT CALLBACK DrawerWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (!g_app) return DefWindowProcW(hwnd, msg, wp, lp);
    auto& app = *g_app;
    IUiModule* mod = getDrawerModule(app, app.state.activeDrawer);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            ValidateRect(hwnd, nullptr);
            return 0;

        case WM_CAPTURECHANGED:
            return 0;

        case WM_SHOWWINDOW:
            if (app.state.config.diagnosticsLog) {
                wchar_t dbg[128]{};
                swprintf_s(dbg, L"[WinLite++ AltTab] DrawerWndProc WM_SHOWWINDOW show=%d status=%lld activeDrawer=%d\r\n",
                           wp ? 1 : 0, static_cast<long long>(lp), static_cast<int>(app.state.activeDrawer));
                logAltTabDiag(app, dbg);
            }
            return DefWindowProcW(hwnd, msg, wp, lp);

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && app.state.activeDrawer != DrawerId::None) {
                const HWND newFg = reinterpret_cast<HWND>(lp);
                const HWND curFg = GetForegroundWindow();
                const uint64_t ageMs = nowMs() - app.lastDrawerOpenMs;
                const bool spurious = app.openingDrawer ||
                                      (newFg == hwnd) ||
                                      (curFg == hwnd && (newFg == nullptr || ageMs < 150));
                if (spurious) {
                    if (app.state.config.diagnosticsLog && app.state.activeDrawer == DrawerId::AltTab) {
                        wchar_t dbg[192]{};
                        swprintf_s(dbg, L"[WinLite++ AltTab] Ignored spurious WA_INACTIVE opening=%d newFg=0x%p curFg=0x%p age=%llums\r\n",
                                   app.openingDrawer ? 1 : 0, newFg, curFg,
                                   static_cast<unsigned long long>(ageMs));
                        logAltTabDiag(app, dbg);
                    }
                    return 0;
                }
                if (app.state.config.diagnosticsLog && app.state.activeDrawer == DrawerId::AltTab) {
                    wchar_t dbg[128]{};
                    swprintf_s(dbg, L"[WinLite++ AltTab] DrawerWndProc WM_ACTIVATE(WA_INACTIVE) newFg=0x%p\r\n",
                               newFg);
                    logAltTabDiag(app, dbg);
                }
                app.lastDeactivateMs = nowMs();
                app.lastDeactivateDrawer = app.state.activeDrawer;
                closeActiveDrawer(app);
            }
            return 0;

        case WM_MOUSEMOVE: {
            if (!app.drawerMouseTracked) {
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
                app.drawerMouseTracked = true;
            }
            if (mod) {
                float x = static_cast<float>(GET_X_LPARAM(lp));
                float y = static_cast<float>(GET_Y_LPARAM(lp));
                if (mod->onMouseMove(x, y, app.state)) {
                    app.dirtyDrawer = true;
                    app.animating = true;
                }
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            app.drawerMouseTracked = false;
            if (mod) {
                mod->onMouseLeave();
                app.dirtyDrawer = true;
                app.animating = true;
            }
            return 0;

        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN: {
            if (mod) {
                float x = static_cast<float>(GET_X_LPARAM(lp));
                float y = static_cast<float>(GET_Y_LPARAM(lp));
                int btn = (msg == WM_LBUTTONDOWN) ? 0 : ((msg == WM_RBUTTONDOWN) ? 1 : 2);
                if (mod->onMouseDown(x, y, btn, app.state)) {
                    app.dirtyDrawer = true;
                    app.animating = true;
                }
                // Only capture while drawer remains open (prevents dangling capture if click closed it!)
                if (app.state.activeDrawer != DrawerId::None && app.drawerHwnd == hwnd && msg == WM_LBUTTONDOWN) {
                    SetCapture(hwnd);
                }
            }
            return 0;
        }

        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP:
            if (GetCapture() == hwnd) ReleaseCapture();
            if (mod) {
                float x = static_cast<float>(GET_X_LPARAM(lp));
                float y = static_cast<float>(GET_Y_LPARAM(lp));
                int btn = (msg == WM_LBUTTONUP) ? 0 : ((msg == WM_RBUTTONUP) ? 1 : 2);
                if (mod->onMouseUp(x, y, btn, app.state)) {
                    app.dirtyDrawer = true;
                    app.animating = true;
                }
            }
            return 0;

        case WM_MOUSEWHEEL:
            if (mod) {
                POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
                ScreenToClient(hwnd, &pt);
                float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / static_cast<float>(WHEEL_DELTA);
                if (mod->onMouseWheel(static_cast<float>(pt.x), static_cast<float>(pt.y), delta, app.state)) {
                    app.dirtyDrawer = true;
                    app.animating = true;
                }
            }
            return 0;

        case WM_KEYDOWN:
            if (app.state.activeDrawer == DrawerId::Launcher && app.launcherEdgeOpened && wp != VK_ESCAPE) {
                // Promote edge-opened Launcher to explicit once the user interacts via keyboard
                app.launcherEdgeOpened = false;
                app.launcherLeaveMs = 0;
            }
            if (mod) {
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
                if (mod->onKeyDown(static_cast<UINT>(wp), ctrl, shift, alt, app.state)) {
                    app.dirtyDrawer = true;
                    app.animating = true;
                    return 0;
                }
            }
            if (wp == VK_ESCAPE) {
                closeActiveDrawer(app);
                return 0;
            }
            return 0;

        case WM_SYSKEYDOWN:
            // Fallback when Alt is held while AltTab drawer has focus (e.g. after remote
            // handoff from an elevated window or if WH_KEYBOARD_LL skipped an event).
            if (app.state.activeDrawer == DrawerId::AltTab) {
                if (wp == VK_MENU || wp == VK_LMENU || wp == VK_RMENU) {
                    g_hookAltDown.store(true, std::memory_order_relaxed);
                    return 0;
                }
                if (wp == VK_ESCAPE) {
                    closeActiveDrawer(app);
                    return 0;
                }
                if (mod) {
                    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                    if (mod->onKeyDown(static_cast<UINT>(wp), ctrl, shift, true, app.state)) {
                        app.dirtyDrawer = true;
                        app.animating = true;
                        return 0;
                    }
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);

        case WM_KEYUP:
        case WM_SYSKEYUP:
            if (app.state.activeDrawer == DrawerId::AltTab &&
                (wp == VK_MENU || wp == VK_LMENU || wp == VK_RMENU)) {
                g_hookAltDown.store(false, std::memory_order_relaxed);
                if (!g_hookAltTabSticky.load(std::memory_order_relaxed)) {
                    app.altTab.commitSelection(app.state);
                }
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);

        case WM_CHAR:
            if (app.state.activeDrawer == DrawerId::Launcher && app.launcherEdgeOpened) {
                app.launcherEdgeOpened = false;
                app.launcherLeaveMs = 0;
            }
            if (mod && mod->onChar(static_cast<wchar_t>(wp), app.state)) {
                app.dirtyDrawer = true;
                app.animating = true;
                return 0;
            }
            return 0;

        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void unregisterAppNotifications(ShellApp& app) {
    for (ULONG id : app.appNotifyIds) {
        if (id != 0) SHChangeNotifyDeregister(id);
    }
    app.appNotifyIds.clear();
}

void registerAppNotifications(ShellApp& app) {
    unregisterAppNotifications(app);
    if (!app.msgHwnd) return;

    struct WatchSpec {
        const KNOWNFOLDERID* folderId;
        int sources;
    };
    const WatchSpec specs[] = {
        { &FOLDERID_Programs,       SHCNRF_InterruptLevel | SHCNRF_ShellLevel | SHCNRF_NewDelivery },
        { &FOLDERID_CommonPrograms, SHCNRF_InterruptLevel | SHCNRF_ShellLevel | SHCNRF_NewDelivery },
        { &FOLDERID_AppsFolder,     SHCNRF_ShellLevel | SHCNRF_NewDelivery },
    };
    constexpr LONG kEvents = SHCNE_CREATE | SHCNE_DELETE | SHCNE_RENAMEITEM |
                             SHCNE_MKDIR | SHCNE_RMDIR | SHCNE_RENAMEFOLDER |
                             SHCNE_UPDATEITEM | SHCNE_UPDATEDIR;

    for (const auto& spec : specs) {
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (FAILED(SHGetKnownFolderIDList(*spec.folderId, 0, nullptr, &pidl)) || !pidl) {
            continue;
        }
        SHChangeNotifyEntry entry{};
        entry.pidl = pidl;
        entry.fRecursive = TRUE;
        ULONG id = SHChangeNotifyRegister(app.msgHwnd, spec.sources, kEvents,
                                          WM_APP_APPS_CHANGED, 1, &entry);
        CoTaskMemFree(pidl);
        if (id != 0) {
            app.appNotifyIds.push_back(id);
        }
    }
}

LRESULT CALLBACK MsgWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (!g_app) return DefWindowProcW(hwnd, msg, wp, lp);
    auto& app = *g_app;

    if (app.taskbarCreatedMsg != 0 && msg == app.taskbarCreatedMsg) {
        app.workspaces.onExplorerRestarted();
        app.wm.onExplorerRestarted();
        pinShellWindowsToAllDesktops(app);
        app.appBarRegistered = false;
        app.lastAppBarRc = {};
        app.dockAppBarRegistered = false;
        app.lastDockAppBarRc = {};
        if (app.state.config.reserveWorkArea && app.state.shellVisible && !app.state.fullscreenHidden) {
            registerAppBar(app);
        }
        if (app.state.taskbarHidden || app.pendingTaskbarHide) {
            enforceTaskbarIfActive(app);
            app.power.reinstallTaskbarHook();
        }
        registerAppNotifications(app);
        app.apps.rescanAsync();
        raiseTopmost(app);
        markAllDirty(app);
        return 0;
    }

    if (app.remoteAltTabMsg != 0 && msg == app.remoteAltTabMsg) {
        const int delta = static_cast<int>(wp);
        const bool sticky = (LOWORD(lp) != 0);
        const UINT source = HIWORD(lp);
        if (app.state.config.diagnosticsLog) {
            wchar_t dbg[160]{};
            swprintf_s(dbg, L"[WinLite++ AltTab] WinLitePP_RemoteAltTab received (delta=%d, sticky=%d, source=%u, fsHidden=%d)\r\n",
                       delta, sticky ? 1 : 0, source, app.state.fullscreenHidden ? 1 : 0);
            logAltTabDiag(app, dbg);
        }
        if (app.state.config.customAltTab) {
            handleAltTabStep(app, delta, sticky, true);
        }
        return 0;
    }

    if (app.remoteWinTapMsg != 0 && msg == app.remoteWinTapMsg) {
        if (app.state.config.diagnosticsLog) {
            wchar_t dbg[128]{};
            swprintf_s(dbg, L"[WinLite++] WinLitePP_RemoteWinTap received (source=%llu, taskbarHidden=%d, fsHidden=%d)\r\n",
                       static_cast<unsigned long long>(wp),
                       app.state.taskbarHidden ? 1 : 0,
                       app.state.fullscreenHidden ? 1 : 0);
            OutputDebugStringW(dbg);
        }
        if (app.state.taskbarHidden || app.state.config.suppressWinShellKeys) {
            const uint64_t now = nowMs();
            if (app.lastWinTapMs != 0 && (now - app.lastWinTapMs) < 100) {
                return 0;
            }
            app.lastWinTapMs = now;
            enforceTaskbarIfActive(app);
            if (!app.state.fullscreenHidden) {
                toggleDrawer(app, DrawerId::Launcher);
            }
        }
        return 0;
    }

    switch (msg) {
        case WM_HOTKEY: {
            int id = static_cast<int>(wp);
            if (id >= kHotkeyDesktopBase && id < kHotkeyDesktopBase + 9) {
                int idx = id - kHotkeyDesktopBase;
                if (idx < app.state.ws.count) {
                    dispatchAction(app, Action::switchWorkspace(idx));
                }
                return 0;
            }
            switch (id) {
                case kHotkeyLauncher:
                case kHotkeyLauncherS:      toggleDrawer(app, DrawerId::Launcher); break;
                case kHotkeyDashboard:      toggleDrawer(app, DrawerId::Dashboard); break;
                case kHotkeyControlCenter:
                case kHotkeyControlCenterA: toggleDrawer(app, DrawerId::ControlCenter); break;
                case kHotkeySession:        toggleDrawer(app, DrawerId::Session); break;
                case kHotkeyFocusBar:       focusBarZone(app, 0); break;
                case kHotkeyFocusTray:      focusBarZone(app, 4); break; // 3 = Notifications, 4 = Tray/Status
                case kHotkeyAltTabSticky:
                    PostMessageW(hwnd, WM_APP_ALTTAB_STEP, 1, 1);
                    break;
                case kHotkeyToggleTiling:
                    dispatchAction(app, Action::simple(ActionKind::ToggleTiling));
                    break;
                case kHotkeyToggleShell:
                    dispatchAction(app, Action{ ActionKind::SetVisible, DrawerId::None, 0, 0.0f, !app.state.shellVisible });
                    break;
                case kHotkeyExitShell:
                    dispatchAction(app, Action::simple(ActionKind::ExitShell));
                    break;
            }
            return 0;
        }

        case WM_TIMER:
            g_hookUiHeartbeatMs.store(nowMs(), std::memory_order_relaxed);
            if (wp == kTimerMetrics) {
                onMetricsTimer(app);
            } else if (wp == kTimerEdge) {
                onEdgeTimer(app);
            } else if (wp == kTimerShellBootBurst) {
                enforceTaskbarIfActive(app);
                if (nowMs() >= app.shellBootDeadlineMs) {
                    stopShellBootBurst(app);
                }
            } else if (wp == kTimerWmSettle) {
                app.wm.onTimerTick(wp);
            } else if (wp == kTimerAppsRescan) {
                KillTimer(hwnd, kTimerAppsRescan);
                app.appsDirty = false;
                app.lastAppsScanMs = nowMs();
                app.apps.rescanAsync();
            } else if (wp == kTimerRefreshWins) {
                KillTimer(hwnd, kTimerRefreshWins);
                if (app.state.activeDrawer == DrawerId::AltTab) {
                    app.state.windows = app.workspaces.enumerateWindows();
                    syncDesktopNames(app);
                    app.dirtyDrawer = true;
                    app.animating = true;
                }
            }
            return 0;

        case WM_APP_AUDIO: {
            bool showOsd = app.pendingAudioOsd.exchange(false);
            app.state.audio = app.audio.getInfo();
            app.dirtyBar = true;
            if (app.state.activeDrawer == DrawerId::ControlCenter) app.dirtyDrawer = true;
            if (showOsd && app.state.config.suppressNativeVolumeOsd) {
                AudioService::hideNativeVolumeFlyout();
            }
            if (showOsd && app.state.shellVisible && !app.state.fullscreenHidden) {
                showOsdInternal(app, OsdKind::Volume, app.state.audio.volume, app.state.audio.muted);
            }
            return 0;
        }

        case WM_APP_APPBAR:
            if (wp == ABN_POSCHANGED) {
                updateAppBarPos(app);
            }
            return 0;

        case WM_APP_VOLUME_KEY: {
            UINT vk = static_cast<UINT>(wp);
            if (vk == VK_VOLUME_UP) {
                dispatchAction(app, Action{ ActionKind::AdjustVolume, DrawerId::None, 0, 0.02f });
            } else if (vk == VK_VOLUME_DOWN) {
                dispatchAction(app, Action{ ActionKind::AdjustVolume, DrawerId::None, 0, -0.02f });
            } else if (vk == VK_VOLUME_MUTE) {
                dispatchAction(app, Action::toggleMute());
            }
            return 0;
        }

        case WM_APP_WIN_COMBO: {
            UINT vk = static_cast<UINT>(wp);
            if (vk == 'A') {
                toggleDrawer(app, DrawerId::ControlCenter);
            } else if (vk == 'N') {
                toggleDrawer(app, DrawerId::Notifications);
            } else if (vk == 'S') {
                toggleDrawer(app, DrawerId::Launcher);
            } else if (vk == 'X') {
                toggleDrawer(app, DrawerId::Session);
            } else if (vk == ('D' | 0x100)) {
                toggleDrawer(app, DrawerId::Dashboard);
            } else if (vk >= '1' && vk <= '9') {
                dispatchAction(app, Action{ ActionKind::LaunchOrFocusDock, DrawerId::None, static_cast<int>(vk - '1') });
            }
            return 0;
        }

        case WM_APP_WM_STATE:
            syncWmStatus(app);
            updateFullscreenState(app);
            return 0;

        case WM_APP_TILING_TOGGLE:
            dispatchAction(app, Action::simple(ActionKind::ToggleTiling));
            return 0;

        case WM_APP_DESKTOP_SWITCH:
            switchDesktopSafe(app, static_cast<int>(wp));
            return 0;

        case WM_APP_WORKSPACES: {
            int oldCur = app.state.ws.current;
            int oldCnt = app.state.ws.count;
            auto oldOcc = app.state.ws.occupied;
            app.state.ws = app.workspaces.getInfo();
            syncDesktopNames(app);
            app.dirtyBar = true;
            if (app.state.ws.current != oldCur || app.state.ws.count != oldCnt || app.state.ws.occupied != oldOcc) {
                if (app.state.ws.current != oldCur || app.state.ws.count != oldCnt) {
                    const GUID curId = app.workspaces.getCurrentDesktopId();
                    if (!IsEqualGUID(curId, app.lastDesktopId)) {
                        app.wm.onDesktopWillSwitch(app.lastDesktopId);
                        app.lastDesktopId = curId;
                        app.wm.onDesktopChanged(curId, app.workspaces.getCurrent());
                        updateFullscreenState(app);
                    }
                    pinShellWindowsToAllDesktops(app);
                    if (app.state.taskbarHidden) app.power.enforceTaskbarHidden();
                }
                app.animating = true;
            }
            return 0;
        }

        case WM_APP_APPS_CHANGED: {
            PIDLIST_ABSOLUTE* pidls = nullptr;
            LONG event = 0;
            HANDLE hLock = SHChangeNotification_Lock(reinterpret_cast<HANDLE>(wp),
                                                     static_cast<DWORD>(lp), &pidls, &event);
            if (hLock) {
                SHChangeNotification_Unlock(hLock);
            }
            if (event != 0) {
                app.appsDirty = true;
                SetTimer(hwnd, kTimerAppsRescan, 750, nullptr);
            }
            return 0;
        }

        case WM_APP_APPS_READY:
            if (app.apps.applyPendingScan()) {
                app.lastAppsScanMs = nowMs();
                app.gfx.clearIconCache();
                app.state.apps = app.apps.getAllApps();
                app.launcher.refreshIfOpen(app.state);
                if (app.state.activeDrawer == DrawerId::Launcher) {
                    app.dirtyDrawer = true;
                    app.animating = true;
                }
            }
            return 0;

        case WM_APP_MEDIA:
            app.state.media = app.media.getInfo();
            if (app.dashboard.isVisibleOrAnimating()) {
                app.dirtyDash = true;
                app.animating = true;
            }
            return 0;

        case WM_APP_WEATHER:
            if (!app.state.config.showWeather) return 0;
            app.state.weather = app.weather.getInfo();
            if (app.dashboard.isVisibleOrAnimating()) {
                app.dirtyDash = true;
            }
            return 0;

        case WM_APP_FULLSCREEN_CHECK:
            g_fsCheckPending.store(false, std::memory_order_release);
            updateFullscreenState(app);
            enforceTaskbarIfActive(app);
            return 0;

        case WM_APP_SHELL_BOOT_HIDE:
            enforceTaskbarIfActive(app);
            return 0;

        case WM_ACTIVATEAPP:
            enforceTaskbarIfActive(app);
            return 0;

        case WM_APP_THEME_READY:
            applyPendingTheme(app);
            return 0;

        case WM_APP_NETWORKS_READY: {
            bool valid = false;
            std::vector<NetworkConnection> list;
            {
                std::lock_guard<std::mutex> lk(app.netMutex);
                if (app.pendingNetworksValid) {
                    valid = true;
                    list = std::move(app.pendingNetworks);
                    app.pendingNetworksValid = false;
                }
            }
            if (valid) {
                app.state.networks = std::move(list);
                if (app.state.activeDrawer == DrawerId::ControlCenter) {
                    app.dirtyDrawer = true;
                    app.animating = true;
                }
            }
            return 0;
        }

        case WM_APP_WINDOWS_NOTIF: {
            auto incoming = app.winNotifs.drainPending();
            bool anyAdded = false;
            for (auto& wn : incoming) {
                if (wn.isInitialBacklog) {
                    NotificationItem ni;
                    ni.id = app.nextNotifId++;
                    ni.app = std::move(wn.appName);
                    ni.title = std::move(wn.title);
                    ni.body = std::move(wn.body);
                    ni.kind = ToastKind::Info;
                    ni.timestampMs = wn.timestampMs;
                    ni.read = true;
                    app.state.notifications.insert(app.state.notifications.begin(), std::move(ni));
                    if (app.state.notifications.size() > 40) {
                        app.state.notifications.pop_back();
                    }
                    anyAdded = true;
                } else {
                    pushToastInternal(app, wn.title, wn.body, ToastKind::Info, 0, wn.appName);
                }
            }
            if (anyAdded) {
                app.dirtyBar = true;
                if (app.state.activeDrawer == DrawerId::Notifications) {
                    app.dirtyDrawer = true;
                    app.animating = true;
                }
            }
            return 0;
        }

        case WM_APP_ALTTAB_STEP: {
            int delta = static_cast<int>(wp);
            bool sticky = (lp != 0);
            handleAltTabStep(app, delta, sticky, false);
            return 0;
        }

        case WM_APP_ALTTAB_COMMIT:
            if (app.state.config.diagnosticsLog) {
                wchar_t dbg[128]{};
                swprintf_s(dbg, L"[WinLite++ AltTab] WM_APP_ALTTAB_COMMIT activeDrawer=%d vis=%d altAsync=%d\r\n",
                           static_cast<int>(app.state.activeDrawer),
                           (app.drawerHwnd && IsWindowVisible(app.drawerHwnd)) ? 1 : 0,
                           ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0) ? 1 : 0);
                logAltTabDiag(app, dbg);
            }
            if (app.state.activeDrawer == DrawerId::AltTab) {
                app.altTab.commitSelection(app.state);
            }
            return 0;

        case WM_APP_ALTTAB_CANCEL:
            if (app.state.config.diagnosticsLog) {
                wchar_t dbg[96]{};
                swprintf_s(dbg, L"[WinLite++ AltTab] WM_APP_ALTTAB_CANCEL activeDrawer=%d\r\n",
                           static_cast<int>(app.state.activeDrawer));
                logAltTabDiag(app, dbg);
            }
            if (app.state.activeDrawer == DrawerId::AltTab) {
                closeActiveDrawer(app);
            }
            return 0;

        case WM_APP_WIN_TAP:
            if (app.state.taskbarHidden || app.state.config.suppressWinShellKeys) {
                const uint64_t now = nowMs();
                if (app.lastWinTapMs != 0 && (now - app.lastWinTapMs) < 100) {
                    return 0;
                }
                app.lastWinTapMs = now;
                enforceTaskbarIfActive(app);
                toggleDrawer(app, DrawerId::Launcher);
            }
            return 0;

        case WM_DISPLAYCHANGE:
            resizeStaticSurfaces(app);
            app.wm.onWorkAreaChanged();
            enforceTaskbarIfActive(app);
            return 0;

        case WM_SETTINGCHANGE:
            if (wp == SPI_SETDESKWALLPAPER) {
                triggerAsyncWallpaperExtract(app, true);
            } else if (lp) {
                std::wstring area(reinterpret_cast<const wchar_t*>(lp));
                if (area == L"ImmersiveColorSet" || area == L"WindowsThemeElement") {
                    triggerAsyncWallpaperExtract(app, true);
                }
            }
            return 0;

        case WM_COPYDATA: {
            auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lp);
            if (cds && cds->dwData == kCopyDataCmdId && cds->lpData && cds->cbData > 0) {
                std::string utf8(reinterpret_cast<const char*>(cds->lpData), cds->cbData);
                while (!utf8.empty() && utf8.back() == '\0') utf8.pop_back();
                std::wstring cmdLine = utf8ToWide(utf8);
                int argc = 0;
                LPWSTR* argv = CommandLineToArgvW(cmdLine.c_str(), &argc);
                if (argv) {
                    std::vector<std::wstring> args;
                    for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);
                    LocalFree(argv);
                    applyCliArgs(app, args);
                }
            }
            return TRUE;
        }

        case WM_QUERYENDSESSION:
            unregisterAppBar(app);
            app.power.restoreTaskbar();
            return TRUE;

        case WM_ENDSESSION:
            unregisterAppBar(app);
            app.power.restoreTaskbar();
            return 0;

        case WM_DESTROY:
            unregisterAppBar(app);
            app.power.restoreTaskbar();
            PostQuitMessage(0);
            return 0;

        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace

} // namespace winlite

// ============================================================================
// Entry Point
// ============================================================================

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int) {
    using namespace winlite;

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args;
    if (argv) {
        for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
        LocalFree(argv);
    }

    bool shellBoot = false;
    for (const auto& a : args) {
        std::wstring lf = lowerCopy(a);
        if (lf == L"--shell-boot") {
            shellBoot = true;
            continue;
        }
        if (lf == L"--install-startup") {
            std::wstring err;
            bool ok = PowerService::installStartupTask(&err);
            MessageBoxW(nullptr,
                        ok ? L"WinLite++ scheduled task installed (RunLevel: Highest, 0s logon delay)."
                           : (L"Failed to install startup task:\n" + err).c_str(),
                        L"WinLite++",
                        ok ? MB_ICONINFORMATION : MB_ICONERROR);
            return ok ? 0 : 1;
        }
        if (lf == L"--uninstall-startup") {
            std::wstring err;
            bool ok = PowerService::uninstallStartupTask(&err);
            MessageBoxW(nullptr,
                        ok ? L"WinLite++ scheduled task removed."
                           : (L"Failed to remove startup task:\n" + err).c_str(),
                        L"WinLite++",
                        ok ? MB_ICONINFORMATION : MB_ICONERROR);
            return ok ? 0 : 1;
        }
    }

    HANDLE mutex = CreateMutexW(nullptr, FALSE, kMutexName);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!args.empty()) {
            HWND existing = FindWindowW(kMsgClass, nullptr);
            if (existing) {
                std::wstring joined;
                for (size_t i = 0; i < args.size(); ++i) {
                    if (i > 0) joined += L' ';
                    bool needQuote = args[i].find(L' ') != std::wstring::npos;
                    if (needQuote) joined += L'"';
                    joined += args[i];
                    if (needQuote) joined += L'"';
                }
                std::string utf8 = wideToUtf8(joined);
                COPYDATASTRUCT cds{};
                cds.dwData = kCopyDataCmdId;
                cds.cbData = static_cast<DWORD>(utf8.size() + 1);
                cds.lpData = utf8.data();
                SendMessageTimeoutW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                                    SMTO_ABORTIFHUNG, 1500, nullptr);
            }
        }
        CloseHandle(mutex);
        return 0;
    }

    HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    (void)coHr;

    ShellApp app;
    g_app = &app;
    app.hInstance = hInstance;
    app.mutex = mutex;
    app.startTime = std::chrono::steady_clock::now();
    app.lastFrameTime = app.startTime;
    app.taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    std::atexit(emergencyRestoreTaskbar);
    SetConsoleCtrlHandler(consoleCtrlHandler, TRUE);
    SetUnhandledExceptionFilter(unhandledExceptionFilter);

    // Earliest possible config load & taskbar hide (before gfx.init / fonts / dock / apps)
    loadConfig(app.state.config);
    app.power.setHookDllEnabled(app.state.config.enableTaskbarHookDll);
    app.power.setDiagnosticsLog(app.state.config.diagnosticsLog);
    app.tray.setHookIconReader([&app](HWND tb, int32_t iBitmap) -> HICON {
        return app.power.readTrayIconBitmap(tb, iBitmap);
    });
    if (app.state.config.hideTaskbar) {
        app.power.setTaskbarHidden(true);
        app.state.taskbarHidden = app.power.isTaskbarHidden();
        app.pendingTaskbarHide = !app.state.taskbarHidden;
        syncHookFlags(app);
    }

    // Zero-size tool window so FindWindowW(kMsgClass, ...) locates it for IPC WM_COPYDATA
    // Created early so --shell-boot WinEvent hooks and timers can arm before Explorer boots.
    WNDCLASSEXW msgWc{};
    msgWc.cbSize = sizeof(msgWc);
    msgWc.lpfnWndProc = MsgWndProc;
    msgWc.hInstance = hInstance;
    msgWc.lpszClassName = kMsgClass;
    RegisterClassExW(&msgWc);
    app.msgHwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kMsgClass, L"WinLitePPMsg",
                                  WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, hInstance, nullptr);
    app.remoteWinTapMsg = RegisterWindowMessageW(hook_ipc::kWinTapMsgName);
    if (app.msgHwnd && app.remoteWinTapMsg != 0) {
        ChangeWindowMessageFilterEx(app.msgHwnd, app.remoteWinTapMsg, MSGFLT_ALLOW, nullptr);
    }
    app.remoteAltTabMsg = RegisterWindowMessageW(hook_ipc::kAltTabMsgName);
    if (app.msgHwnd && app.remoteAltTabMsg != 0) {
        ChangeWindowMessageFilterEx(app.msgHwnd, app.remoteAltTabMsg, MSGFLT_ALLOW, nullptr);
    }
    g_fsEventMsgHwnd.store(app.msgHwnd, std::memory_order_relaxed);

    if (shellBoot) {
        if (app.state.config.hideTaskbar) {
            g_shellBootHideActive.store(true, std::memory_order_relaxed);
            app.shellBootHook = SetWinEventHook(
                EVENT_OBJECT_CREATE, EVENT_OBJECT_SHOW,
                nullptr, ShellBootWinEventProc, 0, 0,
                WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
            app.shellBootDeadlineMs = nowMs() + 8000;
            if (app.msgHwnd) {
                SetTimer(app.msgHwnd, kTimerShellBootBurst, 15, nullptr);
            }
        }
        // Always ensure explorer.exe starts when invoked as Winlogon\Shell.
        launchExplorerIfNeeded();
    }

    ensureConfigExists(app.state.config);

    app.state.isDark = app.state.config.darkMode;
    app.state.isElevated = SysInfoService::isProcessElevated();
    app.state.autoStart = PowerService::isAutoStartEnabled();
    app.state.palette = app.state.config.darkMode
        ? defaultDarkPalette(app.state.config.surfaceAlpha)
        : defaultLightPalette(app.state.config.surfaceAlpha);
    app.state.targetPalette = app.state.palette;
    app.state.nowMs = nowMs();
    app.state.nowSec = 0.0;

    app.state.dispatch = [&app](const Action& a) { dispatchAction(app, a); };
    app.state.requestRedraw = [&app]() { markAllDirty(app); };
    app.state.requestAnimTick = [&app]() { app.animating = true; };

    app.launcher.setSearchFilter([&app](const std::wstring& q) {
        size_t s = 0;
        while (s < q.size() && iswspace(q[s])) ++s;
        std::wstring t = q.substr(s);
        const bool isBrowsingAll = t.empty() || t == L">";
        const size_t cap = isBrowsingAll
            ? 0
            : static_cast<size_t>(std::clamp(app.state.config.launcherMaxResults, 4, 32));
        return app.apps.search(q, cap);
    });
    app.controlCenter.setElevated(app.state.isElevated);

    updateMonitorMetrics(app);
    if (!app.gfx.init(app.state.config)) {
        stopShellBootBurst(app);
        MessageBoxW(nullptr, L"Failed to initialize Direct2D / DirectComposition graphics device.",
                    L"WinLite++", MB_ICONERROR);
        CloseHandle(mutex);
        return 1;
    }

    int mw = static_cast<int>(std::round(app.state.monitorW));
    int mh = static_cast<int>(std::round(app.state.monitorH));
    Rect br = barWindowRect(app);

    app.frameHwnd = createOverlayWindow(hInstance, kFrameClass, L"WinLite++ Frame",
                                        0, 0, mw, mh, true, true, FrameWndProc);
    app.barHwnd = createOverlayWindow(hInstance, kBarClass, L"WinLite++ Bar",
                                      static_cast<int>(std::round(br.x)),
                                      static_cast<int>(std::round(br.y)),
                                      static_cast<int>(std::round(br.w)),
                                      static_cast<int>(std::round(br.h)),
                                      false, true, BarWndProc);
    app.drawerHwnd = createOverlayWindow(hInstance, kDrawerClass, L"WinLite++ Drawer",
                                         0, 0, 560, 430, false, false, DrawerWndProc);
    app.passiveHwnd = createOverlayWindow(hInstance, kPassiveClass, L"WinLite++ Overlay",
                                          0, 0, mw, mh, true, true, PassiveWndProc);
    app.dockHwnd = createOverlayWindow(hInstance, kDockClass, L"WinLite++ Dock",
                                       mw - 280, mh / 2 - 180, 280, 360, false, true, DockWndProc);
    Rect dashNom = DashboardModule::getNominalBounds(app.state);
    app.dashHwnd = createOverlayWindow(hInstance, kDashClass, L"WinLite++ Dashboard",
                                       static_cast<int>(std::round(dashNom.x)),
                                       static_cast<int>(std::round(dashNom.y)),
                                       std::max(1, static_cast<int>(std::round(dashNom.w))),
                                       292, false, true, DashWndProc);

    // Apply bulletproof hollow HRGNs BEFORE showing windows (zero click-blocking ever!)
    updateFrameRegion(app, true);
    applyRectsRegion(app.passiveHwnd, {});
    applyRectsRegion(app.dockHwnd, {});
    applyRectsRegion(app.dashHwnd, {});

    app.frameSurface.init(app.gfx, app.frameHwnd, mw, mh, app.state.dpiScale);
    app.barSurface.init(app.gfx, app.barHwnd,
                        static_cast<int>(std::round(br.w)),
                        static_cast<int>(std::round(br.h)),
                        app.state.dpiScale);
    app.drawerSurface.init(app.gfx, app.drawerHwnd, 560, 430, app.state.dpiScale);
    app.passiveSurface.init(app.gfx, app.passiveHwnd, mw, mh, app.state.dpiScale);
    app.dockSurface.init(app.gfx, app.dockHwnd, 280, 360, app.state.dpiScale);
    app.dashSurface.init(app.gfx, app.dashHwnd,
                         std::max(1, static_cast<int>(std::round(dashNom.w))),
                         292, app.state.dpiScale);

    app.bar.layout(app.state);
    app.dashboard.layout(app.state);
    app.launcher.layout(app.state);
    app.controlCenter.layout(app.state);
    app.session.layout(app.state);
    app.osd.layout(app.state);
    app.toasts.layout(app.state);
    app.altTab.layout(app.state);
    app.notifications.layout(app.state);
    app.trayPopup.layout(app.state);
    app.dock.layout(app.state);
    updateAppBarPos(app);

    // Ensure shell hides immediately if launched over an already-fullscreen app,
    // and ensure BarWindow sits above FrameWindow in topmost Z-order otherwise.
    updateFullscreenState(app);
    raiseTopmost(app);
    updateWindowVisibility(app);
    renderDirty(app);

    // Register AppBar work area so maximized apps respect the WinLite++ Bar & Frame!
    if (app.state.config.reserveWorkArea && !app.state.fullscreenHidden) {
        registerAppBar(app);
    }

    // Load pinned Dock items off critical frame-1 paint path
    app.state.dockItems = AppIndexService::loadDockItems();
    app.dock.layout(app.state);

    // Register kernel-dispatched hotkeys & install lightweight non-blocking keyboard hook
    registerAllHotkeys(app);
    g_hookMsgHwnd.store(app.msgHwnd, std::memory_order_relaxed);
    g_fsEventMsgHwnd.store(app.msgHwnd, std::memory_order_relaxed);
    g_hookUiHeartbeatMs.store(nowMs(), std::memory_order_relaxed);
    syncHookFlags(app);
    app.kbdHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, hInstance, 0);

    // Event-driven fullscreen detection (instant hide/restore on focus/F11/minimize changes)
    app.fsEventHookFg = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        nullptr, FullscreenWinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    app.fsEventHookLoc = SetWinEventHook(
        EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE,
        nullptr, FullscreenWinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    app.fsEventHookMin = SetWinEventHook(
        EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND,
        nullptr, FullscreenWinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    enforceTaskbarIfActive(app);

    app.sysinfo.init();
    app.sysinfo.refresh();
    app.state.sys = app.sysinfo.getMetrics();

    app.workspaces.setIgnoredProcessId(GetCurrentProcessId());
    app.workspaces.setMinDisplayedCount(app.state.config.maxWorkspaces);
    app.workspaces.init([&app](const WorkspaceInfo&) {
        if (app.msgHwnd) PostMessageW(app.msgHwnd, WM_APP_WORKSPACES, 0, 0);
    });
    app.state.ws = app.workspaces.getInfo();
    app.lastDesktopId = app.workspaces.getCurrentDesktopId();
    syncDesktopNames(app);
    // Pin ALL shell windows to ALL Windows Virtual Desktops so Win+Tab never breaks clicks!
    pinShellWindowsToAllDesktops(app);

    WmCallbacks wmCbs;
    wmCbs.getCurrentDesktopId = [&app]() {
        return app.workspaces.getCurrentDesktopId();
    };
    wmCbs.getWindowDesktopId = [&app](HWND hwnd, GUID& outId) {
        return app.workspaces.getWindowDesktopId(hwnd, outId);
    };
    wmCbs.getDesktopIds = [&app]() {
        return app.workspaces.getDesktopIds();
    };
    wmCbs.getWorkArea = [&app](HMONITOR hMon) -> RECT {
        if (!hMon) {
            hMon = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
        }
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        RECT rc{};
        if (GetMonitorInfoW(hMon, &mi)) {
            rc = mi.rcWork;
            if (mi.dwFlags & MONITORINFOF_PRIMARY) {
                const int t = static_cast<int>(std::round(geom::effectiveBorderThickness(app.state.config, false)));
                const int bw = static_cast<int>(std::round(std::max(36.0f, app.state.config.barWidth)));
                const int dockRight = expectedPrimaryDockRight(app);
                const int minLeft = mi.rcMonitor.left + t + bw;
                const int minTop = mi.rcMonitor.top + t;
                const int maxRight = mi.rcMonitor.right - std::max(t, dockRight);
                const int maxBottom = mi.rcMonitor.bottom - t;
                if (rc.left < minLeft) rc.left = minLeft;
                if (rc.top < minTop) rc.top = minTop;
                if (rc.right > maxRight) rc.right = maxRight;
                if (rc.bottom > maxBottom) rc.bottom = maxBottom;
            }
        }
        return rc;
    };
    wmCbs.onStatusChanged = [&app](const WmStatus&) {
        if (app.msgHwnd) PostMessageW(app.msgHwnd, WM_APP_WM_STATE, 0, 0);
    };
    app.wm.init(app.msgHwnd, static_cast<UINT>(kTimerWmSettle), buildWmConfig(app.state.config), std::move(wmCbs));
    syncWmStatus(app);

    app.audio.init([&app](const AudioInfo&, bool showOsd) {
        if (showOsd) app.pendingAudioOsd.store(true);
        if (app.msgHwnd) PostMessageW(app.msgHwnd, WM_APP_AUDIO, 0, 0);
    });
    app.state.audio = app.audio.getInfo();

    app.dirtyBar = true;
    renderBar(app);

    if (app.state.config.dynamicWallpaper) {
        triggerAsyncWallpaperExtract(app, false);
    }

    app.apps.start([&app](size_t) {
        if (app.msgHwnd) PostMessageW(app.msgHwnd, WM_APP_APPS_READY, 0, 0);
    });
    app.lastAppsScanMs = nowMs();
    registerAppNotifications(app);

    if (app.state.config.showMedia) {
        app.media.setChangeCallback([&app](const MediaInfo&) {
            if (app.msgHwnd) PostMessageW(app.msgHwnd, WM_APP_MEDIA, 0, 0);
        });
        app.media.init();
        app.state.media = app.media.getInfo();
    }

    if (app.state.config.showWeather) {
        app.weather.start(app.state.config.weatherCity, [&app](const WeatherInfo&) {
            if (app.msgHwnd) PostMessageW(app.msgHwnd, WM_APP_WEATHER, 0, 0);
        });
        app.lastWeatherRefreshMs = nowMs();
        app.state.weather = app.weather.getInfo();
    }

    app.winNotifs.start(app.msgHwnd, WM_APP_WINDOWS_NOTIF,
                        app.state.config.captureWindowsNotifications,
                        app.state.config.suppressNativeNotifications);

    if (!args.empty()) {
        applyCliArgs(app, args);
    }

    SetTimer(app.msgHwnd, kTimerMetrics, 1000, nullptr);
    SetTimer(app.msgHwnd, kTimerEdge, 200, nullptr);

    // Event-driven 0%-idle-CPU / display-refresh-paced active message loop
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
    constexpr DWORD kCreateWaitableTimerHighRes = 0x00000002;
#else
    constexpr DWORD kCreateWaitableTimerHighRes = CREATE_WAITABLE_TIMER_HIGH_RESOLUTION;
#endif
    auto paceNextFrame = [&app]() {
        auto t0 = std::chrono::steady_clock::now();
        HRESULT flushHr = DwmFlush();
        float flushMs = std::chrono::duration<float, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
        if (FAILED(flushHr) || flushMs < 1.5f) {
            if (++app.fastFlushStreak >= 2) {
                if (!app.paceTimer) {
                    app.paceTimer = CreateWaitableTimerExW(
                        nullptr, nullptr, kCreateWaitableTimerHighRes, TIMER_ALL_ACCESS);
                    if (!app.paceTimer) {
                        app.paceTimer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
                    }
                }
                if (app.paceTimer) {
                    const float periodMs = std::clamp(1000.0f / app.monitorRefreshHz, 2.7f, 33.3f);
                    LARGE_INTEGER due{};
                    due.QuadPart = -static_cast<LONGLONG>(periodMs * 10000.0f);
                    if (SetWaitableTimer(app.paceTimer, &due, 0, nullptr, nullptr, FALSE)) {
                        WaitForSingleObject(app.paceTimer, static_cast<DWORD>(periodMs + 4.0f));
                    }
                }
            }
        } else {
            app.fastFlushStreak = 0;
        }
    };

    bool justWokeFromIdle = false;
    MSG msg{};
    while (!app.quitting) {
        g_hookUiHeartbeatMs.store(nowMs(), std::memory_order_relaxed);
        if (app.animating) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    app.quitting = true;
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (app.quitting) break;

            auto now = std::chrono::steady_clock::now();
            float dt = std::chrono::duration<float>(now - app.lastFrameTime).count();
            const bool anyDirty = app.dirtyFrame || app.dirtyBar || app.dirtyDrawer ||
                                  app.dirtyPassive || app.dirtyDock || app.dirtyDash;
            if (justWokeFromIdle) {
                justWokeFromIdle = false;
                dt = std::clamp(1.0f / app.monitorRefreshHz, 0.004f, 0.025f);
                app.lastFrameTime = now;
            } else if (!anyDirty && dt < 0.001f) {
                paceNextFrame();
                continue;
            } else {
                app.lastFrameTime = now;
                dt = std::clamp(dt, 0.001f, 0.05f);
            }

            stepAnimations(app, dt);
            renderDirty(app);

            if (app.animating) {
                paceNextFrame();
            }
        } else {
            renderDirty(app);
            if (!GetMessageW(&msg, nullptr, 0, 0)) {
                app.quitting = true;
                break;
            }
            if (msg.message == WM_QUIT) {
                app.quitting = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            app.lastFrameTime = std::chrono::steady_clock::now();
            justWokeFromIdle = true;
        }
    }

    // Clean shutdown
    stopShellBootBurst(app);
    KillTimer(app.msgHwnd, kTimerMetrics);
    KillTimer(app.msgHwnd, kTimerEdge);
    KillTimer(app.msgHwnd, kTimerRefreshWins);
    KillTimer(app.msgHwnd, kTimerWmSettle);
    KillTimer(app.msgHwnd, kTimerAppsRescan);
    unregisterAppNotifications(app);

    if (app.fsEventHookMin) {
        UnhookWinEvent(app.fsEventHookMin);
        app.fsEventHookMin = nullptr;
    }
    if (app.fsEventHookLoc) {
        UnhookWinEvent(app.fsEventHookLoc);
        app.fsEventHookLoc = nullptr;
    }
    if (app.fsEventHookFg) {
        UnhookWinEvent(app.fsEventHookFg);
        app.fsEventHookFg = nullptr;
    }
    g_fsEventMsgHwnd.store(nullptr, std::memory_order_relaxed);

    if (app.kbdHook) {
        UnhookWindowsHookEx(app.kbdHook);
        app.kbdHook = nullptr;
    }
    g_hookMsgHwnd.store(nullptr, std::memory_order_relaxed);

    unregisterAppBar(app);
    app.power.restoreTaskbar();
    if (app.state.keepAwake) {
        SetThreadExecutionState(ES_CONTINUOUS);
    }

    app.winNotifs.stop();
    app.weather.stop();
    app.media.shutdown();
    app.tray.shutdown();
    app.apps.stop();
    app.audio.shutdown();
    app.wm.shutdown();
    app.workspaces.shutdown();
    app.sysinfo.shutdown();

    app.dashSurface.shutdown();
    app.dockSurface.shutdown();
    app.passiveSurface.shutdown();
    app.drawerSurface.shutdown();
    app.barSurface.shutdown();
    app.frameSurface.shutdown();
    app.gfx.shutdown();

    if (app.dashHwnd)    DestroyWindow(app.dashHwnd);
    if (app.dockHwnd)    DestroyWindow(app.dockHwnd);
    if (app.passiveHwnd) DestroyWindow(app.passiveHwnd);
    if (app.drawerHwnd)  DestroyWindow(app.drawerHwnd);
    if (app.barHwnd)     DestroyWindow(app.barHwnd);
    if (app.frameHwnd)   DestroyWindow(app.frameHwnd);
    if (app.dockAppBarHwnd) DestroyWindow(app.dockAppBarHwnd);
    if (app.msgHwnd)     DestroyWindow(app.msgHwnd);

    if (app.paceTimer) {
        CloseHandle(app.paceTimer);
        app.paceTimer = nullptr;
    }

    g_app = nullptr;
    if (mutex) CloseHandle(mutex);
    if (SUCCEEDED(coHr)) CoUninitialize();
    return 0;
}

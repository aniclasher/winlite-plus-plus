#pragma once

#include "common.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace winlite {

// System power actions, safe idempotent Explorer taskbar hide/restore,
// elevated relaunch, Task Scheduler instant-logon installer, and Settings URI launcher.
class PowerService {
public:
    PowerService() = default;
    ~PowerService();

    PowerService(const PowerService&) = delete;
    PowerService& operator=(const PowerService&) = delete;

    static bool lock();
    static bool sleep();
    static bool signOut();
    static bool restart();
    static bool shutdown();

    // Saves original taskbar visibility and ABM_GETSTATE on first hide, toggles
    // Shell_TrayWnd + Shell_SecondaryTrayWnd, and restores idempotently (safe to call
    // multiple times / on exit). Uses an Open-Shell / ExplorerPatcher-style thread-targeted
    // WH_CALLWNDPROC + WH_GETMESSAGE hook DLL (winlite-pp-hook.dll) inside explorer.exe
    // covering Shell_TrayWnd, Shell_SecondaryTrayWnd, Progman, and
    // ApplicationManager_DesktopShellWindow, with empty window region clipping and
    // Windows 10 IImmersiveLauncher10RS::ShowStartView interception so neither the native
    // taskbar nor the native Start menu pops up even when elevated apps like Task Manager
    // have focus. Falls back gracefully to EVENT_OBJECT_SHOW + EVENT_OBJECT_LOCATIONCHANGE
    // WinEventHooks and ABS_AUTOHIDE if the DLL is unavailable or disabled.
    bool setTaskbarHidden(bool hidden);
    void enforceTaskbarHidden();
    void reinstallTaskbarHook();
    void restoreTaskbar();
    bool isTaskbarHidden() const noexcept { return taskbarHidden_; }
    bool isTaskbarHookActive() const noexcept { return !trayHooks_.empty() || !getMsgHooks_.empty(); }

    // Optional runtime controls (safe to call before or after setTaskbarHidden).
    void setHookDllEnabled(bool enabled);
    bool isHookDllEnabled() const noexcept { return hookDllEnabled_; }
    void setAltTabHookEnabled(bool enabled);
    bool isAltTabHookEnabled() const noexcept { return altTabHookEnabled_; }
    void setDiagnosticsLog(bool enabled);
    bool isDiagnosticsLogEnabled() const noexcept { return diagnosticsLog_; }

    // Extracts a single tray icon bitmap from Explorer's ToolbarWindow32 HIMAGELIST
    // via winlite-pp-hook.dll (used when TRAYDATA::hIcon has already been destroyed).
    // Returns an owned HICON (caller must DestroyIcon) on success, or nullptr if unavailable.
    HICON readTrayIconBitmap(HWND toolbarHwnd, int32_t iBitmap);

    // Relaunches current executable with UAC "runas" verb (admin-window parity).
    static bool restartElevated();

    // Pure-C++ autostart management (Run key, StartupDelayInMSec, Task Scheduler, Winlogon\Shell).
    static bool isAutoStartEnabled();
    static bool setAutoStartEnabled(bool enabled, std::wstring* outError = nullptr);

    // Registers / removes Task Scheduler task "WinLite++" with RunLevel=HighestAvailable
    // and PT0S zero-delay logon trigger (no UAC prompt at startup).
    static bool installStartupTask(std::wstring* outError = nullptr);
    static bool uninstallStartupTask(std::wstring* outError = nullptr);
    static bool isStartupTaskInstalled();

    // Opens a Windows ms-settings: URI or URL.
    static bool openWindowsSettings(const std::wstring& uri = L"ms-settings:");

private:
    bool installExplorerHook();
    void updateExplorerHookState(bool suppress);
    void removeExplorerHook(bool restoreVisible);
    void installWinEventHooks();
    void removeWinEventHooks();
    void saveAndEnableAutoHide();
    void restoreAutoHideState();
    void diagLog(const std::wstring& msg) const;

    bool savedState_          = false;
    bool origPrimaryVis_      = true;
    bool taskbarHidden_       = false;
    bool hookDllEnabled_      = true;
    bool altTabHookEnabled_   = true;
    bool diagnosticsLog_      = false;
    bool savedAppBarState_    = false;
    bool modifiedAppBarState_ = false;
    uintptr_t origAppBarState_ = 0;

    HWINEVENTHOOK showHook_ = nullptr;
    HWINEVENTHOOK locHook_  = nullptr;

    HMODULE hookDll_ = nullptr;
    HANDLE hookShm_ = nullptr;
    void* hookShmPtr_ = nullptr;
    HANDLE hookTrayIconShm_ = nullptr;
    void* hookTrayIconShmPtr_ = nullptr;
    LONG trayIconSeq_ = 0;
    HANDLE hookAliveEvent_ = nullptr;
    UINT hookCmdMsg_ = 0;
    std::vector<HHOOK> trayHooks_;
    std::vector<HHOOK> getMsgHooks_;
    std::vector<DWORD> hookedTids_;
    std::vector<DWORD> hookedGetMsgTids_;
    DWORD hookedExplorerPid_ = 0;
    DWORD failedExplorerPid_ = 0;
    ULONGLONG hookRetryAfterTick_ = 0;
};

} // namespace winlite

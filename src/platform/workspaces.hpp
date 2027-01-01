#pragma once

#include "common.hpp"

#include <functional>
#include <guiddef.h>
#include <memory>
#include <vector>

namespace winlite {

// Virtual desktop switcher, all-desktop window pinning, MRU Alt+Tab window enumeration,
// and active window tracker.
// Uses direct Win10 19044 COM (IVirtualDesktopManagerInternal, IApplicationViewCollection,
// IVirtualDesktopPinnedApps via ImmersiveShell) so switching and pinning work reliably
// even when an elevated/admin window has focus, with graceful SendInput fallback.
// Uses rate-limited SetWinEventHook(EVENT_SYSTEM_FOREGROUND | EVENT_OBJECT_NAMECHANGE)
// and PROCESS_QUERY_LIMITED_INFORMATION + SHGetFileInfoW icon fallback for admin windows.
class WorkspaceService {
public:
    using ChangeCallback = std::function<void(const WorkspaceInfo&)>;

    WorkspaceService();
    ~WorkspaceService();

    WorkspaceService(const WorkspaceService&) = delete;
    WorkspaceService& operator=(const WorkspaceService&) = delete;

    // Call on the UI thread (needs a message loop for SetWinEventHook).
    bool init(ChangeCallback onChange = {});
    void shutdown();

    // Re-query virtual desktops, occupied flags, and active window.
    void refresh();

    // Reconnect COM pointers after Explorer restarts (TaskbarCreated).
    void onExplorerRestarted();

    // Thread-safe snapshot. Note: activeIconHandle is owned/cached by WorkspaceService.
    WorkspaceInfo getInfo() const;

    int getCount() const;
    int getCurrent() const;
    // Actual Windows virtual desktop count (not padded by minDisplayedCount).
    int getRealCount() const;

    GUID getCurrentDesktopId() const;
    std::vector<GUID> getDesktopIds() const;

    bool getWindowDesktopId(HWND hwnd, GUID& outId) const;
    // Returns 0-based desktop index for hwnd, or -1 if unknown.
    int getWindowDesktopIndex(HWND hwnd) const;

    // Move a window (or the currently active non-shell window) to a 0-based desktop index.
    bool moveWindowToDesktop(HWND hwnd, int index);
    bool moveActiveWindowToDesktop(int index);

    // True iff DWMWA_CLOAKED has DWM_CLOAKED_SHELL set (cloaked by shell for another desktop).
    bool isWindowCloakedForDesktop(HWND hwnd) const;

    // Switch to 0-based virtual desktop index.
    bool switchTo(int index);
    // Cycle relative to current desktop (+1 right, -1 left, wrapped).
    bool cycle(int delta);
    // Create a new Windows Virtual Desktop (returns true on success).
    bool createDesktop();

    // Pin/unpin shell overlay windows across ALL Windows Virtual Desktops (Win+Tab safe).
    bool pinWindowToAllDesktops(HWND hwnd);
    bool unpinWindow(HWND hwnd);
    bool isWindowPinned(HWND hwnd);

    // Cheap check for external desktop switches (e.g., Win+Tab / Win+Ctrl+Arrows).
    // Returns true and fires onChange if desktop index or count changed.
    bool checkDesktopChangedAndNotify();

    // Real MRU Alt+Tab window list across ALL Windows Virtual Desktops.
    // Includes DWM_CLOAKED_SHELL windows that reside on other real desktops.
    std::vector<WindowItem> enumerateWindows();

    // Switches to the window's virtual desktop if needed, restores if minimized, and activates.
    bool activateWindow(HWND hwnd);

    // Gracefully requests window close (WM_CLOSE).
    bool closeWindow(HWND hwnd);

    // True when foreground window is the desktop (Progman / WorkerW / SHELLDLL_DefView).
    bool isDesktopFocused() const;

    // UIPI-safe full executable path lookup (PROCESS_QUERY_LIMITED_INFORMATION).
    std::wstring getExecutablePath(HWND hwnd) const;

    // Finds running window(s) matching exe name/path (or .lnk target) across ALL
    // Virtual Desktops, cycles if multiple are running, switches desktop & activates.
    // Returns false if no running window matches (caller can launch it).
    bool focusOrCycleAppByPath(const std::wstring& exeOrPath);

    // Optionally cap or match real desktop count (default: real Windows count).
    void setMinDisplayedCount(int minCount);

    // Optional: ignore our own shell HWND(s) so active window stays meaningful.
    void setIgnoredProcessId(DWORD pid);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace winlite

#pragma once

#include "common.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace winlite {

// Read-only (zero DLL injection!) Windows 10 64-bit System Tray enumerator.
// Reads User Promoted Notification Area (Shell_TrayWnd -> TrayNotifyWnd ->
// SysPager -> ToolbarWindow32) and Overflow Notification Area
// (NotifyIconOverflowWindow -> ToolbarWindow32) via VirtualAllocEx/ReadProcessMemory.
class TrayService {
public:
    TrayService();
    ~TrayService();

    TrayService(const TrayService&) = delete;
    TrayService& operator=(const TrayService&) = delete;

    // Enumerates visible tray icons from both main notification area and overflow popup.
    // Returned HICON handles are owned/cached by TrayService until replaced or shutdown().
    std::vector<TrayIconItem> enumerate();

    // True if the most recent enumerate() observed a changed icon bitmap, tooltip,
    // callback message, overflow state, or icon set.
    bool lastEnumerateChanged() const noexcept;

    // Dispatches left (0), right (1), or double (2) click to a tray icon owner window
    // so apps display their REAL native popup/context menus at screenPt.
    static bool sendClick(HWND hwnd, UINT uid, UINT callbackMsg, int button, POINT screenPt);

    // Optional callback used when TRAYDATA::hIcon has already been destroyed by the
    // owning app (e.g. Explorer HIMAGELIST extraction via winlite-pp-hook.dll).
    // Callback must return an owned HICON (TrayService will DestroyIcon it) or nullptr.
    using HookIconReader = std::function<HICON(HWND toolbarHwnd, int32_t iBitmap)>;
    void setHookIconReader(HookIconReader reader);

    // Frees all cached HICON handles.
    void shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace winlite

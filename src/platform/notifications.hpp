#pragma once

#include <windows.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace winlite {

struct WindowsNotification {
    int64_t id = 0;
    int64_t order = 0;
    std::wstring appId;
    std::wstring appName;
    std::wstring title;
    std::wstring body;
    uint64_t timestampMs = 0;
    bool isInitialBacklog = false;
};

// Watches Windows Push Notification database (wpndatabase.db + WAL) via built-in
// winsqlite3.dll (no MSIX identity or extra dependencies required) and optionally
// suppresses native ShellExperienceHost toast/Action Center CoreWindows so all
// app & system notifications appear cleanly inside WinLite++.
class WindowsNotificationService {
public:
    WindowsNotificationService();
    ~WindowsNotificationService();

    WindowsNotificationService(const WindowsNotificationService&) = delete;
    WindowsNotificationService& operator=(const WindowsNotificationService&) = delete;

    // Starts the background DB watcher thread and native banner suppression hook.
    // Posts `notifyMsg` to `notifyHwnd` whenever new notifications are queued.
    bool start(HWND notifyHwnd, UINT notifyMsg, bool captureEnabled, bool suppressNativeEnabled);
    void stop();

    void setCaptureEnabled(bool enabled);
    void setSuppressNativeEnabled(bool enabled);

    // Drains newly discovered notifications on the UI thread.
    std::vector<WindowsNotification> drainPending();

    // Clears WinLite++'s cached suppression helper if needed on display/shell changes.
    void hideNativeNotificationWindowsNow();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace winlite

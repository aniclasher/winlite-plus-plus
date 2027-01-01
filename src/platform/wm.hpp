#pragma once

#include <windows.h>
#include <guiddef.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace winlite {

enum class WmLayout { MasterStack, Dwindle };

enum class WmWindowState { Ignored, Managed, Maximized, Fullscreen, Floating, Minimized };

struct WmConfig {
    bool enabled = false;           // default false -> safe opt-in/toggle
    int innerGapPx = 4;
    int outerGapPx = 4;
    float masterRatio = 0.56f;      // 0.25..0.80
    WmLayout layout = WmLayout::MasterStack;
    bool respectMaximized = true;
    bool restoreOnDisable = true;
    int fullscreenTolPx = 2;
    std::vector<std::wstring> excludeClasses;
    std::vector<std::wstring> excludeExes;
};

struct WmStatus {
    bool enabled = false;
    WmLayout layout = WmLayout::MasterStack;
    int managedCount = 0;
    bool activeDesktopHasFullscreen = false;
};

struct WmCallbacks {
    std::function<GUID()> getCurrentDesktopId;
    std::function<bool(HWND, GUID&)> getWindowDesktopId;
    std::function<std::vector<GUID>()> getDesktopIds;
    std::function<RECT(HMONITOR)> getWorkArea; // optional override; defaults to MONITORINFO.rcWork
    std::function<void(const WmStatus&)> onStatusChanged; // may be called on UI thread
    std::function<bool(HWND)> isFullscreenOverride;       // optional
};

class WmService {
public:
    WmService();
    ~WmService();
    WmService(const WmService&) = delete;
    WmService& operator=(const WmService&) = delete;

    // UI thread (message loop required for SetWinEventHook + timer).
    bool init(HWND msgHwnd, UINT timerId, const WmConfig& cfg, WmCallbacks cbs);
    void shutdown();

    void updateConfig(const WmConfig& cfg);
    void setEnabled(bool enabled);
    bool toggleEnabled();
    bool isEnabled() const;

    void setLayout(WmLayout layout);
    WmLayout cycleLayout();
    void retileNow();

    // Lifecycle hooks called by main.cpp
    void onDesktopWillSwitch(const GUID& fromDesktopId);
    void onDesktopChanged(const GUID& toDesktopId, int desktopIndex);
    void onWorkAreaChanged();
    void onTimerTick(UINT_PTR timerId); // processes settle/debounce timer
    void onExplorerRestarted();

    // Queries
    WmStatus getStatus() const;
    bool doesDesktopHaveFullscreen(const GUID& desktopId) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace winlite

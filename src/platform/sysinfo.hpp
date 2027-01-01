#pragma once

#include "common.hpp"

#include <memory>

namespace winlite {

// Lightweight system metrics service:
// CPU% (GetSystemTimes delta), RAM (GlobalMemoryStatusEx), Disk C: (GetDiskFreeSpaceExW),
// Battery (GetSystemPowerStatus — accurately false on desktop), Network (GetAdaptersAddresses
// + WlanQueryInterface SSID/enabled), Bluetooth radio check, DDC/CI Brightness (dxva2, non-blocking),
// Uptime, User/Computer name, elevation & fullscreen detection.
class SysInfoService {
public:
    SysInfoService();
    ~SysInfoService();

    SysInfoService(const SysInfoService&) = delete;
    SysInfoService& operator=(const SysInfoService&) = delete;

    bool init();
    void shutdown();

    // Sample fast metrics immediately (CPU, RAM, disk, battery, uptime, network).
    void refresh();

    // Thread-safe snapshot.
    SysMetrics getMetrics() const;

    // DDC/CI monitor brightness (0.0f .. 1.0f). Safe no-op if unsupported.
    bool isBrightnessSupported() const;
    bool setBrightness(float level01);
    bool adjustBrightness(float delta);

    // Static platform probes usable anywhere (including startup).
    static bool isProcessElevated();
    static bool isForegroundFullscreen(HWND ownBarHwnd = nullptr, int tolerancePx = 4);

    // Windows 10 Night Light (HKCU CloudStore bluelightreductionstate).
    static bool isNightLightSupported();
    static bool getNightLightEnabled();
    static bool setNightLightEnabled(bool enabled);

    // Network menu backend (active LAN/Ethernet adapters + scanned Wi-Fi networks).
    static std::vector<NetworkConnection> listNetworkConnections();
    static bool setWifiEnabled(bool enabled);
    static bool connectWifi(const std::wstring& ssid);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace winlite

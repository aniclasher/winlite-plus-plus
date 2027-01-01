#include "platform/sysinfo.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <dwmapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>
#include <shellapi.h>
#include <wlanapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cwchar>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace winlite {

namespace {

uint64_t fileTimeToU64(const FILETIME& ft) {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | static_cast<uint64_t>(ft.dwLowDateTime);
}

// Runtime probe for Bluetooth radios without requiring bthprops.lib linkage.
void probeBluetooth(bool& available, bool& enabled) {
    available = false;
    enabled = false;

    HMODULE mod = LoadLibraryW(L"bthprops.cpl");
    if (!mod) return;

    struct BLUETOOTH_FIND_RADIO_PARAMS {
        DWORD dwSize;
    };
    using FindFirstFn = HANDLE(WINAPI*)(const BLUETOOTH_FIND_RADIO_PARAMS*, HANDLE*);
    using FindCloseFn = BOOL(WINAPI*)(HANDLE);
    using IsConnectableFn = BOOL(WINAPI*)(HANDLE);

    auto findFirst = reinterpret_cast<FindFirstFn>(reinterpret_cast<void*>(GetProcAddress(mod, "BluetoothFindFirstRadio")));
    auto findClose = reinterpret_cast<FindCloseFn>(reinterpret_cast<void*>(GetProcAddress(mod, "BluetoothFindRadioClose")));
    auto isConnectable = reinterpret_cast<IsConnectableFn>(reinterpret_cast<void*>(GetProcAddress(mod, "BluetoothIsConnectable")));

    if (findFirst && findClose) {
        BLUETOOTH_FIND_RADIO_PARAMS params{ sizeof(BLUETOOTH_FIND_RADIO_PARAMS) };
        HANDLE hRadio = nullptr;
        HANDLE hFind = findFirst(&params, &hRadio);
        if (hFind) {
            available = true;
            enabled = isConnectable ? (isConnectable(hRadio) != FALSE) : true;
            // Even when not discoverable, a present radio handle indicates BT hardware is active;
            // query radio state simply: if hRadio opened, check connectable or treat radio as on.
            if (!enabled) enabled = true;
            if (hRadio) CloseHandle(hRadio);
            findClose(hFind);
        }
    }

    FreeLibrary(mod);
}

void probeNetwork(SysMetrics& out) {
    out.netConnected = false;
    out.netIsWifi = false;
    out.netName.clear();
    out.wifiAvailable = false;
    out.wifiEnabled = false;

    // 1. Check Wi-Fi hardware / radio state / SSID via wlanapi
    DWORD negotiated = 0;
    HANDLE hClient = nullptr;
    if (WlanOpenHandle(2, nullptr, &negotiated, &hClient) == ERROR_SUCCESS && hClient) {
        PWLAN_INTERFACE_INFO_LIST list = nullptr;
        if (WlanEnumInterfaces(hClient, nullptr, &list) == ERROR_SUCCESS && list) {
            if (list->dwNumberOfItems > 0) {
                out.wifiAvailable = true;
                for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
                    const WLAN_INTERFACE_INFO& iface = list->InterfaceInfo[i];

                    DWORD dataSize = 0;
                    PWLAN_RADIO_STATE radioState = nullptr;
                    if (WlanQueryInterface(hClient, &iface.InterfaceGuid, wlan_intf_opcode_radio_state,
                                           nullptr, &dataSize, reinterpret_cast<PVOID*>(&radioState), nullptr) == ERROR_SUCCESS &&
                        radioState) {
                        for (DWORD r = 0; r < radioState->dwNumberOfPhys; ++r) {
                            if (radioState->PhyRadioState[r].dot11SoftwareRadioState == dot11_radio_state_on &&
                                radioState->PhyRadioState[r].dot11HardwareRadioState == dot11_radio_state_on) {
                                out.wifiEnabled = true;
                            }
                        }
                        WlanFreeMemory(radioState);
                    }

                    if (iface.isState == wlan_interface_state_connected) {
                        out.netConnected = true;
                        out.netIsWifi = true;
                        out.wifiEnabled = true;
                        PWLAN_CONNECTION_ATTRIBUTES conn = nullptr;
                        if (WlanQueryInterface(hClient, &iface.InterfaceGuid, wlan_intf_opcode_current_connection,
                                               nullptr, &dataSize, reinterpret_cast<PVOID*>(&conn), nullptr) == ERROR_SUCCESS &&
                            conn) {
                            const DOT11_SSID& ssid = conn->wlanAssociationAttributes.dot11Ssid;
                            if (ssid.uSSIDLength > 0) {
                                int wlen = MultiByteToWideChar(CP_UTF8, 0,
                                                               reinterpret_cast<const char*>(ssid.ucSSID),
                                                               static_cast<int>(ssid.uSSIDLength),
                                                               nullptr, 0);
                                if (wlen > 0) {
                                    std::wstring wssid(wlen, L'\0');
                                    MultiByteToWideChar(CP_UTF8, 0,
                                                        reinterpret_cast<const char*>(ssid.ucSSID),
                                                        static_cast<int>(ssid.uSSIDLength),
                                                        wssid.data(), wlen);
                                    out.netName = std::move(wssid);
                                }
                            }
                            WlanFreeMemory(conn);
                        }
                        if (out.netName.empty()) out.netName = L"Wi-Fi";
                    }
                }
            }
            WlanFreeMemory(list);
        }
        WlanCloseHandle(hClient, nullptr);
    }

    // 2. Fallback / Ethernet check via GetAdaptersAddresses
    if (!out.netConnected) {
        ULONG bufLen = 15000;
        std::vector<uint8_t> buf(bufLen);
        auto* addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
        ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
        DWORD rc = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, addrs, &bufLen);
        if (rc == ERROR_BUFFER_OVERFLOW) {
            buf.resize(bufLen);
            addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
            rc = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, addrs, &bufLen);
        }
        if (rc == NO_ERROR) {
            for (auto* a = addrs; a != nullptr; a = a->Next) {
                if (a->OperStatus != IfOperStatusUp) continue;
                if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_TUNNEL) continue;
                if (!a->FirstUnicastAddress) continue;

                // Ignore virtual/VMware/Hyper-V style adapters unless nothing else matches
                std::wstring desc = a->Description ? a->Description : L"";
                std::wstring lower = desc;
                std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
                bool looksVirtual = lower.find(L"virtual") != std::wstring::npos ||
                                    lower.find(L"loopback") != std::wstring::npos ||
                                    lower.find(L"tap-") != std::wstring::npos ||
                                    lower.find(L"wsl") != std::wstring::npos;
                if (looksVirtual) continue;

                out.netConnected = true;
                if (a->IfType == IF_TYPE_IEEE80211) {
                    out.netIsWifi = true;
                    out.netName = L"Wi-Fi";
                } else {
                    out.netIsWifi = false;
                    out.netName = L"Ethernet";
                    break; // prefer wired label if active
                }
            }
        }
    }
}

const wchar_t* kNightLightRegPath =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\DefaultAccount\\Current\\"
    L"default$windows.data.bluelightreduction.bluelightreductionstate\\"
    L"windows.data.bluelightreduction.bluelightreductionstate";

bool readNightLightData(std::vector<BYTE>& outData) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kNightLightRegPath, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    LONG rc = RegQueryValueExW(hKey, L"Data", nullptr, &type, nullptr, &size);
    if (rc != ERROR_SUCCESS || type != REG_BINARY || size < 25) {
        RegCloseKey(hKey);
        return false;
    }
    outData.resize(size);
    rc = RegQueryValueExW(hKey, L"Data", nullptr, &type, outData.data(), &size);
    RegCloseKey(hKey);
    return rc == ERROR_SUCCESS;
}

bool isNightLightBytesEnabled(const std::vector<BYTE>& data) {
    return data.size() >= 25 && data[23] == 0x10 && data[24] == 0x00;
}

std::wstring formatLinkSpeed(ULONG64 bps) {
    if (bps == 0) return L"";
    if (bps >= 1000000000ULL) {
        double gbps = static_cast<double>(bps) / 1000000000.0;
        wchar_t buf[32] = {};
        if (std::abs(gbps - std::round(gbps)) < 0.05) {
            std::swprintf(buf, 32, L"%.0f Gbps", gbps);
        } else {
            std::swprintf(buf, 32, L"%.1f Gbps", gbps);
        }
        return buf;
    }
    if (bps >= 1000000ULL) {
        return std::to_wstring(bps / 1000000ULL) + L" Mbps";
    }
    return std::to_wstring(bps / 1000ULL) + L" Kbps";
}

std::wstring getProcessBasenameLower(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) return {};

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};

    wchar_t path[MAX_PATH * 2] = {};
    DWORD size = static_cast<DWORD>(sizeof(path) / sizeof(path[0]));
    std::wstring base;
    if (QueryFullProcessImageNameW(proc, 0, path, &size) && size > 0) {
        std::wstring full(path, size);
        size_t slash = full.find_last_of(L"\\/");
        base = (slash != std::wstring::npos) ? full.substr(slash + 1) : full;
        std::transform(base.begin(), base.end(), base.begin(), ::towlower);
    }
    CloseHandle(proc);
    return base;
}

bool isIgnoredFullscreenWindow(HWND hwnd) {
    wchar_t cls[128] = {};
    int len = GetClassNameW(hwnd, cls, 127);
    if (len <= 0) return true;
    std::wstring s(cls, len);
    if (s == L"Progman" ||
        s == L"WorkerW" ||
        s == L"Shell_TrayWnd" ||
        s == L"Shell_SecondaryTrayWnd" ||
        s == L"MultitaskingViewFrame" ||
        s == L"ForegroundStaging" ||
        s == L"XamlExplorerHostIslandWindow" ||
        s == L"DV2ControlHost" ||
        s == L"TaskListThumbnailWnd" ||
        s == L"IME" ||
        s == L"MSCTFIME UI") {
        return true;
    }

    // Do not blindly ignore Windows.UI.Core.CoreWindow — UWP fullscreen apps/video players use it.
    // Only ignore CoreWindows owned by Windows shell hosts.
    if (s == L"Windows.UI.Core.CoreWindow") {
        std::wstring exe = getProcessBasenameLower(hwnd);
        if (exe == L"explorer.exe" ||
            exe == L"startmenuexperiencehost.exe" ||
            exe == L"searchhost.exe" ||
            exe == L"searchapp.exe" ||
            exe == L"shellexperiencehost.exe" ||
            exe == L"textinputhost.exe" ||
            exe == L"lockapp.exe") {
            return true;
        }
    }
    return false;
}

bool getWindowVisibleBounds(HWND hwnd, RECT& outExt, RECT& outWr) {
    if (!GetWindowRect(hwnd, &outWr)) return false;
    HRESULT hr = DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &outExt, sizeof(outExt));
    if (FAILED(hr)) {
        outExt = outWr;
    }
    return true;
}

bool getClientScreenRect(HWND hwnd, RECT& outClient) {
    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) return false;
    POINT tl{ rc.left, rc.top };
    POINT br{ rc.right, rc.bottom };
    if (!ClientToScreen(hwnd, &tl) || !ClientToScreen(hwnd, &br)) return false;
    outClient = { tl.x, tl.y, br.x, br.y };
    return true;
}

bool rectCovers(const RECT& r, const RECT& target, int tolPx = 4) {
    return r.left   <= target.left   + tolPx &&
           r.top    <= target.top    + tolPx &&
           r.right  >= target.right  - tolPx &&
           r.bottom >= target.bottom - tolPx;
}

bool isCandidateWindowFullscreen(HWND hwnd,
                                 HWND ownBarHwnd,
                                 DWORD ownPid,
                                 HMONITOR shellMon,
                                 const MONITORINFO& shellMi,
                                 int tolPx) {
    if (!hwnd) return false;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ownPid) return false;
    if (ownBarHwnd && hwnd == ownBarHwnd) return false;

    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }

    if (isIgnoredFullscreenWindow(hwnd)) return false;

    HMONITOR fgMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);

    // 1. OS notification state check (exclusive D3D fullscreen / presentation mode)
    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&quns))) {
        if ((quns == QUNS_RUNNING_D3D_FULL_SCREEN || quns == QUNS_PRESENTATION_MODE) &&
            fgMon == shellMon) {
            return true;
        }
    }

    // 2. Window bounds vs shell monitor bounds (handles borderless games/visual novels,
    //    Ren'Py/Kirikiri/Unity/SDL2/Electron/DX9-11, F11 browsers, video players, UWP fullscreen).
    RECT ext{}, wr{};
    if (!getWindowVisibleBounds(hwnd, ext, wr)) return false;

    const RECT& mr = shellMi.rcMonitor;
    const RECT& work = shellMi.rcWork;

    RECT client{};
    bool hasClient = getClientScreenRect(hwnd, client);

    const bool extCovers = rectCovers(ext, mr, tolPx);
    const bool wrCovers = rectCovers(wr, mr, tolPx);
    const bool clientCovers = hasClient && rectCovers(client, mr, tolPx);

    if (!extCovers && !(wrCovers && clientCovers)) {
        return false;
    }

    // Distinguish ordinary maximized windows from true fullscreen when rcWork == rcMonitor
    // (e.g., when taskbar is hidden and reserveWorkArea is disabled).
    // If rcWork differs from rcMonitor (AppBar or taskbar visible), covering rcMonitor
    // proves the window intentionally entered fullscreen past the work area.
    const bool workDiffers = work.left   > mr.left   + 1 ||
                             work.top    > mr.top    + 1 ||
                             work.right  < mr.right  - 1 ||
                             work.bottom < mr.bottom - 1;

    if (!workDiffers && IsZoomed(hwnd)) {
        const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        // Check WS_CAPTION strictly (WS_CAPTION == WS_BORDER | WS_DLGFRAME) so bare WS_BORDER
        // borderless/popup visual novels are never misclassified as titled desktop windows.
        const bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
        const bool isOverlappedFramed =
            hasCaption &&
            ((style & WS_THICKFRAME) != 0) &&
            ((style & WS_POPUP) == 0);
        const bool hasMaximizeOverhang =
            wr.left   <= mr.left   - 4 &&
            wr.top    <= mr.top    - 4 &&
            wr.right  >= mr.right  + 4 &&
            wr.bottom >= mr.bottom + 4;

        // Standard maximized overlapped window with 4-sided invisible resize border overhang
        if (isOverlappedFramed && hasMaximizeOverhang) {
            return false;
        }
        // Standard maximized window with a visible non-client title bar
        if (hasCaption && !clientCovers) {
            return false;
        }
    }

    return true;
}

} // namespace

struct SysInfoService::Impl {
    mutable std::mutex mutex;
    SysMetrics metrics;

    bool hasCpuBaseline = false;
    uint64_t prevIdle = 0;
    uint64_t prevKernel = 0;
    uint64_t prevUser = 0;

    // Cached slow probes updated on worker thread
    std::atomic<bool> running{ false };
    std::thread probeThread;
    std::mutex cvMutex;
    std::condition_variable cv;

    // DDC/CI monitor brightness state (accessed under brightMutex)
    std::mutex brightMutex;
    bool brightSupported = false;
    DWORD minBright = 0;
    DWORD maxBright = 100;
    DWORD curBright = 100;
    std::vector<PHYSICAL_MONITOR> physMonitors;

    void releaseMonitorsLocked() {
        if (!physMonitors.empty()) {
            DestroyPhysicalMonitors(static_cast<DWORD>(physMonitors.size()), physMonitors.data());
            physMonitors.clear();
        }
        brightSupported = false;
    }

    void probeBrightness() {
        POINT pt{ 0, 0 };
        HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
        if (!hMon) return;

        DWORD count = 0;
        if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &count) || count == 0) {
            std::lock_guard<std::mutex> lock(brightMutex);
            releaseMonitorsLocked();
            return;
        }

        std::vector<PHYSICAL_MONITOR> mons(count);
        if (!GetPhysicalMonitorsFromHMONITOR(hMon, count, mons.data())) {
            std::lock_guard<std::mutex> lock(brightMutex);
            releaseMonitorsLocked();
            return;
        }

        DWORD minV = 0, curV = 0, maxV = 0;
        bool ok = false;
        for (DWORD i = 0; i < count; ++i) {
            if (GetMonitorBrightness(mons[i].hPhysicalMonitor, &minV, &curV, &maxV) && maxV > minV) {
                ok = true;
                break;
            }
        }

        std::lock_guard<std::mutex> lock(brightMutex);
        releaseMonitorsLocked();
        if (ok) {
            physMonitors = std::move(mons);
            brightSupported = true;
            minBright = minV;
            maxBright = maxV;
            curBright = curV;

            float pct = static_cast<float>(curV - minV) * 100.0f / static_cast<float>(maxV - minV);
            std::lock_guard<std::mutex> mlock(mutex);
            metrics.brightnessSupported = true;
            metrics.brightnessPercent = std::clamp(pct, 0.0f, 100.0f);
        } else {
            DestroyPhysicalMonitors(count, mons.data());
            std::lock_guard<std::mutex> mlock(mutex);
            metrics.brightnessSupported = false;
        }
    }

    void refreshFast() {
        // CPU%
        FILETIME ftIdle{}, ftKernel{}, ftUser{};
        float cpuPct = 0.0f;
        bool gotCpu = false;
        if (GetSystemTimes(&ftIdle, &ftKernel, &ftUser)) {
            uint64_t idle = fileTimeToU64(ftIdle);
            uint64_t kernel = fileTimeToU64(ftKernel);
            uint64_t user = fileTimeToU64(ftUser);
            if (hasCpuBaseline) {
                uint64_t dIdle = idle - prevIdle;
                uint64_t dTotal = (kernel - prevKernel) + (user - prevUser);
                if (dTotal > 0) {
                    double busy = static_cast<double>(dTotal - std::min(dIdle, dTotal));
                    cpuPct = static_cast<float>(std::clamp(busy * 100.0 / static_cast<double>(dTotal), 0.0, 100.0));
                    gotCpu = true;
                }
            }
            prevIdle = idle;
            prevKernel = kernel;
            prevUser = user;
            hasCpuBaseline = true;
        }

        // RAM
        MEMORYSTATUSEX mem{};
        mem.dwLength = sizeof(mem);
        float ramPct = 0.0f, ramUsed = 0.0f, ramTotal = 0.0f;
        bool gotMem = false;
        if (GlobalMemoryStatusEx(&mem)) {
            constexpr double kGB = 1024.0 * 1024.0 * 1024.0;
            ramTotal = static_cast<float>(static_cast<double>(mem.ullTotalPhys) / kGB);
            ramUsed = static_cast<float>(static_cast<double>(mem.ullTotalPhys - mem.ullAvailPhys) / kGB);
            ramPct = static_cast<float>(mem.dwMemoryLoad);
            gotMem = true;
        }

        // Disk C:
        ULARGE_INTEGER freeAvail{}, totalBytes{}, totalFree{};
        float diskPct = 0.0f, diskUsed = 0.0f, diskTotal = 0.0f;
        bool gotDisk = false;
        if (GetDiskFreeSpaceExW(L"C:\\", &freeAvail, &totalBytes, &totalFree) && totalBytes.QuadPart > 0) {
            constexpr double kGB = 1024.0 * 1024.0 * 1024.0;
            uint64_t used = totalBytes.QuadPart - totalFree.QuadPart;
            diskTotal = static_cast<float>(static_cast<double>(totalBytes.QuadPart) / kGB);
            diskUsed = static_cast<float>(static_cast<double>(used) / kGB);
            diskPct = static_cast<float>(static_cast<double>(used) * 100.0 / static_cast<double>(totalBytes.QuadPart));
            gotDisk = true;
        }

        // Battery (accurately false on desktop PCs)
        SYSTEM_POWER_STATUS sps{};
        bool hasBat = false, batCharging = false;
        float batPct = 0.0f;
        if (GetSystemPowerStatus(&sps)) {
            bool noSysBat = (sps.BatteryFlag == 128) || ((sps.BatteryFlag & 128) != 0);
            bool unknown = (sps.BatteryFlag == 255) || (sps.BatteryLifePercent == 255);
            if (!noSysBat && !unknown) {
                hasBat = true;
                batPct = std::clamp(static_cast<float>(sps.BatteryLifePercent), 0.0f, 100.0f);
                batCharging = (sps.ACLineStatus == 1) || ((sps.BatteryFlag & 8) != 0);
            }
        }

        uint64_t uptime = GetTickCount64() / 1000ULL;

        std::lock_guard<std::mutex> lock(mutex);
        if (gotCpu) metrics.cpuPercent = cpuPct;
        if (gotMem) {
            metrics.ramPercent = ramPct;
            metrics.ramUsedGB = ramUsed;
            metrics.ramTotalGB = ramTotal;
        }
        if (gotDisk) {
            metrics.diskPercent = diskPct;
            metrics.diskUsedGB = diskUsed;
            metrics.diskTotalGB = diskTotal;
        }
        metrics.hasBattery = hasBat;
        metrics.batteryPercent = batPct;
        metrics.batteryCharging = batCharging;
        metrics.uptimeSeconds = uptime;
    }

    void refreshSlowNetBt() {
        SysMetrics netBt{};
        probeNetwork(netBt);
        probeBluetooth(netBt.btAvailable, netBt.btEnabled);
        std::vector<BYTE> nlData;
        bool nlSupported = readNightLightData(nlData);
        bool nlEnabled = nlSupported ? isNightLightBytesEnabled(nlData) : false;

        std::lock_guard<std::mutex> lock(mutex);
        metrics.netConnected = netBt.netConnected;
        metrics.netIsWifi = netBt.netIsWifi;
        metrics.netName = std::move(netBt.netName);
        metrics.wifiAvailable = netBt.wifiAvailable;
        metrics.wifiEnabled = netBt.wifiEnabled;
        metrics.btAvailable = netBt.btAvailable;
        metrics.btEnabled = netBt.btEnabled;
        metrics.nightLightSupported = nlSupported;
        metrics.nightLightEnabled = nlEnabled;
    }

    void workerLoop() {
        // Run DDC/CI probe asynchronously off the UI thread so startup is instant!
        probeBrightness();
        refreshSlowNetBt();

        int tick = 0;
        while (running.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> lock(cvMutex);
            cv.wait_for(lock, std::chrono::seconds(5), [this] {
                return !running.load(std::memory_order_acquire);
            });
            if (!running.load(std::memory_order_acquire)) break;
            refreshSlowNetBt();
            if (++tick % 12 == 0) {
                // Periodically re-check monitor brightness availability (e.g., monitor wake)
                if (!brightSupported) probeBrightness();
            }
        }
    }
};

SysInfoService::SysInfoService() : impl_(std::make_unique<Impl>()) {}

SysInfoService::~SysInfoService() {
    shutdown();
}

bool SysInfoService::init() {
    shutdown();

    wchar_t userBuf[256] = {};
    DWORD userLen = 256;
    GetUserNameW(userBuf, &userLen);

    wchar_t compBuf[256] = {};
    DWORD compLen = 256;
    GetComputerNameW(compBuf, &compLen);

    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->metrics.userName = userBuf;
        impl_->metrics.computerName = compBuf;
    }

    impl_->refreshFast();
    impl_->running.store(true, std::memory_order_release);
    impl_->probeThread = std::thread([this] { impl_->workerLoop(); });
    return true;
}

void SysInfoService::shutdown() {
    if (!impl_) return;
    if (impl_->running.exchange(false, std::memory_order_acq_rel)) {
        impl_->cv.notify_all();
        if (impl_->probeThread.joinable()) {
            impl_->probeThread.join();
        }
    }
    std::lock_guard<std::mutex> lock(impl_->brightMutex);
    impl_->releaseMonitorsLocked();
}

void SysInfoService::refresh() {
    impl_->refreshFast();
}

SysMetrics SysInfoService::getMetrics() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->metrics;
}

bool SysInfoService::isBrightnessSupported() const {
    std::lock_guard<std::mutex> lock(impl_->brightMutex);
    return impl_->brightSupported;
}

bool SysInfoService::setBrightness(float level01) {
    float clamped = std::clamp(level01, 0.0f, 1.0f);

    std::lock_guard<std::mutex> lock(impl_->brightMutex);
    if (!impl_->brightSupported || impl_->physMonitors.empty()) return false;

    DWORD target = impl_->minBright +
                   static_cast<DWORD>(clamped * static_cast<float>(impl_->maxBright - impl_->minBright) + 0.5f);
    target = std::clamp(target, impl_->minBright, impl_->maxBright);

    bool anyOk = false;
    for (auto& mon : impl_->physMonitors) {
        if (SetMonitorBrightness(mon.hPhysicalMonitor, target)) {
            anyOk = true;
        }
    }
    if (anyOk) {
        impl_->curBright = target;
        std::lock_guard<std::mutex> mlock(impl_->mutex);
        impl_->metrics.brightnessPercent = clamped * 100.0f;
    }
    return anyOk;
}

bool SysInfoService::adjustBrightness(float delta) {
    float cur = getMetrics().brightnessPercent / 100.0f;
    return setBrightness(cur + delta);
}

bool SysInfoService::isProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;

    TOKEN_ELEVATION elev{};
    DWORD retLen = 0;
    BOOL ok = GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &retLen);
    CloseHandle(token);
    return ok && elev.TokenIsElevated != 0;
}

bool SysInfoService::isForegroundFullscreen(HWND ownBarHwnd, int tolerancePx) {
    HWND origFg = GetForegroundWindow();
    if (!origFg) return false;

    const DWORD ownPid = GetCurrentProcessId();
    const int tolPx = std::clamp(tolerancePx, 0, 16);

    // Check against the monitor hosting our shell so fullscreen apps on a secondary monitor
    // do not falsely hide the shell on this monitor.
    HMONITOR shellMon = ownBarHwnd
        ? MonitorFromWindow(ownBarHwnd, MONITOR_DEFAULTTOPRIMARY)
        : MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO shellMi{};
    shellMi.cbSize = sizeof(shellMi);
    if (!GetMonitorInfoW(shellMon, &shellMi)) return false;

    // Check the foreground window itself first (fixes non-admin visual novels / engines
    // whose fullscreen WS_POPUP window is owned by a tiny or hidden launcher/root window),
    // then fall back to GA_ROOT (child render canvas) and GA_ROOTOWNER (owned IME/dialog popup).
    if (isCandidateWindowFullscreen(origFg, ownBarHwnd, ownPid, shellMon, shellMi, tolPx)) {
        return true;
    }

    HWND root = GetAncestor(origFg, GA_ROOT);
    if (root && root != origFg &&
        isCandidateWindowFullscreen(root, ownBarHwnd, ownPid, shellMon, shellMi, tolPx)) {
        return true;
    }

    HWND rootOwner = GetAncestor(origFg, GA_ROOTOWNER);
    if (rootOwner && rootOwner != origFg && rootOwner != root &&
        isCandidateWindowFullscreen(rootOwner, ownBarHwnd, ownPid, shellMon, shellMi, tolPx)) {
        return true;
    }

    return false;
}

bool SysInfoService::isNightLightSupported() {
    std::vector<BYTE> data;
    return readNightLightData(data);
}

bool SysInfoService::getNightLightEnabled() {
    std::vector<BYTE> data;
    if (!readNightLightData(data)) return false;
    return isNightLightBytesEnabled(data);
}

bool SysInfoService::setNightLightEnabled(bool enabled) {
    std::vector<BYTE> data;
    if (!readNightLightData(data)) return false;

    bool currentlyOn = isNightLightBytesEnabled(data);
    if (currentlyOn == enabled) return true;

    std::vector<BYTE> out = data;
    if (enabled) {
        if (out.size() < 23) return false;
        out[18] = 0x15;
        out.insert(out.begin() + 23, { 0x10, 0x00 });
    } else {
        if (out.size() < 25) return false;
        out[18] = 0x13;
        out.erase(out.begin() + 23, out.begin() + 25);
    }

    // Bump CloudStore protobuf varint timestamp bytes [10..14] so Windows applies immediately.
    for (size_t i = 10; i < 14 && i < out.size(); ++i) {
        if (out[i] < 0xFF) {
            out[i] = static_cast<BYTE>(out[i] + 1);
            break;
        }
        out[i] = 0x80; // preserve varint continuation bit
    }

    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kNightLightRegPath, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    LONG rc = RegSetValueExW(hKey, L"Data", 0, REG_BINARY, out.data(), static_cast<DWORD>(out.size()));
    RegCloseKey(hKey);
    return rc == ERROR_SUCCESS;
}

std::vector<NetworkConnection> SysInfoService::listNetworkConnections() {
    std::vector<NetworkConnection> list;

    // 1. Active Ethernet / LAN adapters via GetAdaptersAddresses
    {
        ULONG bufLen = 15000;
        std::vector<uint8_t> buf(bufLen);
        auto* addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
        ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
        DWORD rc = GetAdaptersAddresses(AF_INET, flags, nullptr, addrs, &bufLen);
        if (rc == ERROR_BUFFER_OVERFLOW) {
            buf.resize(bufLen);
            addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
            rc = GetAdaptersAddresses(AF_INET, flags, nullptr, addrs, &bufLen);
        }
        if (rc == NO_ERROR) {
            for (auto* a = addrs; a != nullptr; a = a->Next) {
                if (a->OperStatus != IfOperStatusUp) continue;
                if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_TUNNEL ||
                    a->IfType == IF_TYPE_IEEE80211) {
                    continue;
                }
                if (!a->FirstUnicastAddress) continue;

                std::wstring desc = a->Description ? a->Description : L"";
                std::wstring lower = desc;
                std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
                if (lower.find(L"virtual") != std::wstring::npos ||
                    lower.find(L"loopback") != std::wstring::npos ||
                    lower.find(L"tap-") != std::wstring::npos ||
                    lower.find(L"wsl") != std::wstring::npos) {
                    continue;
                }

                std::wstring ipStr;
                if (a->FirstUnicastAddress->Address.lpSockaddr &&
                    a->FirstUnicastAddress->Address.lpSockaddr->sa_family == AF_INET) {
                    wchar_t ipBuf[64] = {};
                    auto* sin = reinterpret_cast<sockaddr_in*>(a->FirstUnicastAddress->Address.lpSockaddr);
                    if (InetNtopW(AF_INET, &sin->sin_addr, ipBuf, 63)) {
                        ipStr = ipBuf;
                    }
                }
                std::wstring spd = formatLinkSpeed(a->TransmitLinkSpeed);

                NetworkConnection nc;
                nc.name = (a->FriendlyName && a->FriendlyName[0]) ? a->FriendlyName : L"Ethernet";
                nc.detail = L"Connected";
                if (!ipStr.empty()) nc.detail += L" · " + ipStr;
                if (!spd.empty())   nc.detail += L" · " + spd;
                nc.isWifi = false;
                nc.connected = true;
                nc.secured = true;
                nc.signalPercent = 100;
                list.push_back(std::move(nc));
            }
        }
    }

    // 2. Live scanned Wi-Fi networks via wlanapi (deduplicated by SSID)
    DWORD negotiated = 0;
    HANDLE hClient = nullptr;
    if (WlanOpenHandle(2, nullptr, &negotiated, &hClient) == ERROR_SUCCESS && hClient) {
        PWLAN_INTERFACE_INFO_LIST ifaces = nullptr;
        if (WlanEnumInterfaces(hClient, nullptr, &ifaces) == ERROR_SUCCESS && ifaces) {
            std::unordered_map<std::wstring, size_t> seenSsid;
            for (DWORD i = 0; i < ifaces->dwNumberOfItems; ++i) {
                PWLAN_AVAILABLE_NETWORK_LIST netList = nullptr;
                if (WlanGetAvailableNetworkList(hClient, &ifaces->InterfaceInfo[i].InterfaceGuid,
                                                0, nullptr, &netList) == ERROR_SUCCESS && netList) {
                    for (DWORD j = 0; j < netList->dwNumberOfItems; ++j) {
                        const WLAN_AVAILABLE_NETWORK& n = netList->Network[j];
                        if (n.dot11Ssid.uSSIDLength == 0) continue;
                        int wlen = MultiByteToWideChar(CP_UTF8, 0,
                                                       reinterpret_cast<const char*>(n.dot11Ssid.ucSSID),
                                                       static_cast<int>(n.dot11Ssid.uSSIDLength),
                                                       nullptr, 0);
                        if (wlen <= 0) continue;
                        std::wstring ssid(wlen, L'\0');
                        MultiByteToWideChar(CP_UTF8, 0,
                                            reinterpret_cast<const char*>(n.dot11Ssid.ucSSID),
                                            static_cast<int>(n.dot11Ssid.uSSIDLength),
                                            ssid.data(), wlen);

                        bool conn = (n.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0;
                        bool sec = (n.bSecurityEnabled != FALSE);
                        int sig = std::clamp(static_cast<int>(n.wlanSignalQuality), 0, 100);

                        std::wstring detail = conn ? L"Connected" : (sec ? L"Secured" : L"Open");
                        detail += L" · " + std::to_wstring(sig) + L"%";

                        auto it = seenSsid.find(ssid);
                        if (it != seenSsid.end()) {
                            auto& existing = list[it->second];
                            if ((conn && !existing.connected) || (!existing.connected && sig > existing.signalPercent)) {
                                existing.connected = conn;
                                existing.secured = sec;
                                existing.signalPercent = sig;
                                existing.detail = detail;
                            }
                        } else {
                            NetworkConnection nc;
                            nc.name = ssid;
                            nc.detail = detail;
                            nc.isWifi = true;
                            nc.connected = conn;
                            nc.secured = sec;
                            nc.signalPercent = sig;
                            seenSsid[ssid] = list.size();
                            list.push_back(std::move(nc));
                        }
                    }
                    WlanFreeMemory(netList);
                }
            }
            WlanFreeMemory(ifaces);
        }
        WlanCloseHandle(hClient, nullptr);
    }

    std::sort(list.begin(), list.end(), [](const NetworkConnection& a, const NetworkConnection& b) {
        if (a.connected != b.connected) return a.connected > b.connected;
        if (a.isWifi != b.isWifi) return !a.isWifi; // Ethernet before Wi-Fi when both connected
        return a.signalPercent > b.signalPercent;
    });
    return list;
}

bool SysInfoService::setWifiEnabled(bool enabled) {
    DWORD negotiated = 0;
    HANDLE hClient = nullptr;
    if (WlanOpenHandle(2, nullptr, &negotiated, &hClient) != ERROR_SUCCESS || !hClient) {
        return false;
    }

    bool anyOk = false;
    PWLAN_INTERFACE_INFO_LIST ifaces = nullptr;
    if (WlanEnumInterfaces(hClient, nullptr, &ifaces) == ERROR_SUCCESS && ifaces) {
        for (DWORD i = 0; i < ifaces->dwNumberOfItems; ++i) {
            const GUID& guid = ifaces->InterfaceInfo[i].InterfaceGuid;
            DWORD dataSize = 0;
            PWLAN_RADIO_STATE rs = nullptr;
            DWORD phyCount = 1;
            if (WlanQueryInterface(hClient, &guid, wlan_intf_opcode_radio_state, nullptr,
                                   &dataSize, reinterpret_cast<PVOID*>(&rs), nullptr) == ERROR_SUCCESS && rs) {
                phyCount = std::max<DWORD>(1, rs->dwNumberOfPhys);
                WlanFreeMemory(rs);
            }
            for (DWORD p = 0; p < phyCount; ++p) {
                WLAN_PHY_RADIO_STATE state{};
                state.dwPhyIndex = p;
                state.dot11SoftwareRadioState = enabled ? dot11_radio_state_on : dot11_radio_state_off;
                if (WlanSetInterface(hClient, &guid, wlan_intf_opcode_radio_state,
                                     sizeof(state), &state, nullptr) == ERROR_SUCCESS) {
                    anyOk = true;
                }
            }
        }
        WlanFreeMemory(ifaces);
    }
    WlanCloseHandle(hClient, nullptr);
    return anyOk;
}

bool SysInfoService::connectWifi(const std::wstring& ssid) {
    if (ssid.empty()) return false;

    DWORD negotiated = 0;
    HANDLE hClient = nullptr;
    if (WlanOpenHandle(2, nullptr, &negotiated, &hClient) != ERROR_SUCCESS || !hClient) {
        return false;
    }

    bool connected = false;
    PWLAN_INTERFACE_INFO_LIST ifaces = nullptr;
    if (WlanEnumInterfaces(hClient, nullptr, &ifaces) == ERROR_SUCCESS && ifaces) {
        for (DWORD i = 0; i < ifaces->dwNumberOfItems && !connected; ++i) {
            const GUID& guid = ifaces->InterfaceInfo[i].InterfaceGuid;
            PWLAN_AVAILABLE_NETWORK_LIST netList = nullptr;
            if (WlanGetAvailableNetworkList(hClient, &guid, 0, nullptr, &netList) == ERROR_SUCCESS && netList) {
                for (DWORD j = 0; j < netList->dwNumberOfItems; ++j) {
                    const WLAN_AVAILABLE_NETWORK& n = netList->Network[j];
                    if (n.dot11Ssid.uSSIDLength == 0 || n.strProfileName[0] == 0) continue;
                    int wlen = MultiByteToWideChar(CP_UTF8, 0,
                                                   reinterpret_cast<const char*>(n.dot11Ssid.ucSSID),
                                                   static_cast<int>(n.dot11Ssid.uSSIDLength),
                                                   nullptr, 0);
                    if (wlen <= 0) continue;
                    std::wstring curSsid(wlen, L'\0');
                    MultiByteToWideChar(CP_UTF8, 0,
                                        reinterpret_cast<const char*>(n.dot11Ssid.ucSSID),
                                        static_cast<int>(n.dot11Ssid.uSSIDLength),
                                        curSsid.data(), wlen);
                    if (curSsid == ssid) {
                        WLAN_CONNECTION_PARAMETERS params{};
                        params.wlanConnectionMode = wlan_connection_mode_profile;
                        params.strProfile = n.strProfileName;
                        params.dot11BssType = n.dot11BssType;
                        if (WlanConnect(hClient, &guid, &params, nullptr) == ERROR_SUCCESS) {
                            connected = true;
                        }
                        break;
                    }
                }
                WlanFreeMemory(netList);
            }
        }
        WlanFreeMemory(ifaces);
    }
    WlanCloseHandle(hClient, nullptr);
    return connected;
}

} // namespace winlite

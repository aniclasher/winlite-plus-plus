#include "platform/power.hpp"
#include "hook/taskbar_hook_ipc.hpp"

#include <powrprof.h>
#include <sddl.h>
#include <shellapi.h>

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

namespace winlite {

namespace {

bool enableShutdownPrivilege() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        return false;
    }

    TOKEN_PRIVILEGES tp = {};
    if (!LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid)) {
        CloseHandle(token);
        return false;
    }

    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    BOOL ok = AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
    DWORD err = GetLastError();
    CloseHandle(token);
    return ok && err == ERROR_SUCCESS;
}

std::wstring getCurrentExePath() {
    std::wstring path(MAX_PATH, L'\0');
    while (true) {
        DWORD len = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (len == 0) return L"";
        if (len < path.size() - 1) {
            path.resize(len);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::wstring xmlEscape(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 16);
    for (wchar_t c : s) {
        switch (c) {
            case L'&':  out += L"&amp;"; break;
            case L'<':  out += L"&lt;"; break;
            case L'>':  out += L"&gt;"; break;
            case L'"':  out += L"&quot;"; break;
            case L'\'': out += L"&apos;"; break;
            default:    out.push_back(c); break;
        }
    }
    return out;
}

bool runHiddenProcess(const std::wstring& cmdLine, DWORD& exitCode) {
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    if (!CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }

    WaitForSingleObject(pi.hProcess, 15000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    exitCode = code;
    return true;
}

bool isProcessElevatedLocal() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elev = {};
    DWORD retLen = 0;
    BOOL ok = GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &retLen);
    CloseHandle(token);
    return ok && elev.TokenIsElevated != 0;
}

void setSecondaryTaskbarsVisible(int showCmd) {
    HWND hSec = nullptr;
    while ((hSec = FindWindowExW(nullptr, hSec, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr) {
        bool vis = IsWindowVisible(hSec) != FALSE;
        if ((showCmd == SW_HIDE && vis) || (showCmd == SW_SHOW && !vis)) {
            ShowWindow(hSec, showCmd);
        }
    }
}

void clearWindowRegionIfSet(HWND hwnd) {
    if (!hwnd) return;
    RECT rc = {};
    if (GetWindowRgnBox(hwnd, &rc) != ERROR) {
        SetWindowRgn(hwnd, nullptr, TRUE);
    }
}

bool isTaskbarClassHwnd(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[64] = {};
    int len = GetClassNameW(hwnd, cls, 63);
    if (len <= 0) return false;
    return wcscmp(cls, L"Shell_TrayWnd") == 0 ||
           wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

uintptr_t queryAppBarState() {
    APPBARDATA abd = {};
    abd.cbSize = sizeof(abd);
    abd.hWnd = FindWindowW(L"Shell_TrayWnd", nullptr);
    return static_cast<uintptr_t>(SHAppBarMessage(ABM_GETSTATE, &abd));
}

void applyAppBarState(uintptr_t state) {
    APPBARDATA abd = {};
    abd.cbSize = sizeof(abd);
    abd.hWnd = FindWindowW(L"Shell_TrayWnd", nullptr);
    abd.lParam = static_cast<LPARAM>(state);
    SHAppBarMessage(ABM_SETSTATE, &abd);
}

PowerService* g_taskbarGuard = nullptr;

void CALLBACK taskbarEventHookProc(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                   LONG idObject, LONG idChild, DWORD, DWORD) {
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) return;
    if (event != EVENT_OBJECT_SHOW && event != EVENT_OBJECT_LOCATIONCHANGE) return;
    if (!g_taskbarGuard || !g_taskbarGuard->isTaskbarHidden()) return;
    if (!isTaskbarClassHwnd(hwnd)) return;

    if (event == EVENT_OBJECT_SHOW || IsWindowVisible(hwnd)) {
        // Re-hide immediately without activating if Explorer forced the native taskbar visible
        // or repositioned it during a fullscreen app transition.
        ShowWindowAsync(hwnd, SW_HIDE);
    }
}

constexpr wchar_t kHookDllName[]        = L"winlite-pp-hook.dll";
constexpr ULONGLONG kHookRetryCooldownMs = 3000;

using hook_ipc::kAliveEventName;
using hook_ipc::kCmdReadTrayIcon;
using hook_ipc::kHookCmdMsgName;
using hook_ipc::kMaxTrayIconDim;
using hook_ipc::kShmName;
using hook_ipc::kTrayIconShmName;
using hook_ipc::kTrayIconShmVersion;
using hook_ipc::kTrayIconStatusOk;
using hook_ipc::kTrayIconStatusPending;
using hook_ipc::TaskbarHookShm;
using hook_ipc::TrayIconShm;

HICON createIconFromBgra(const uint8_t* bgra, int w, int h) {
    if (!bgra || w <= 0 || h <= 0 || w > kMaxTrayIconDim || h > kMaxTrayIconDim) {
        return nullptr;
    }

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hColor = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hColor || !bits) {
        if (hColor) DeleteObject(hColor);
        return nullptr;
    }
    const size_t byteCount = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    std::memcpy(bits, bgra, byteCount);

    // 1bpp AND mask with WORD-aligned rows (bit=1 where alpha==0).
    const int maskRowBytes = ((w + 15) / 16) * 2;
    std::vector<uint8_t> mask(static_cast<size_t>(maskRowBytes) * static_cast<size_t>(h), 0);
    for (int y = 0; y < h; ++y) {
        uint8_t* row = mask.data() + static_cast<size_t>(y) * static_cast<size_t>(maskRowBytes);
        const uint8_t* pxRow = bgra + static_cast<size_t>(y) * static_cast<size_t>(w) * 4u;
        for (int x = 0; x < w; ++x) {
            if (pxRow[x * 4 + 3] == 0) {
                row[x >> 3] |= static_cast<uint8_t>(0x80u >> (x & 7));
            }
        }
    }
    HBITMAP hMask = CreateBitmap(w, h, 1, 1, mask.data());
    if (!hMask) {
        DeleteObject(hColor);
        return nullptr;
    }

    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = hColor;
    ii.hbmMask = hMask;
    HICON hIcon = CreateIconIndirect(&ii);

    DeleteObject(hMask);
    DeleteObject(hColor);
    return hIcon;
}

std::wstring getSiblingPath(const wchar_t* filename) {
    std::wstring exe = getCurrentExePath();
    if (exe.empty()) return {};
    size_t slash = exe.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return filename;
    return exe.substr(0, slash + 1) + filename;
}

std::vector<HWND> collectTrayWindows() {
    std::vector<HWND> out;
    if (HWND hPrimary = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        out.push_back(hPrimary);
    }
    HWND hSec = nullptr;
    while ((hSec = FindWindowExW(nullptr, hSec, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr) {
        out.push_back(hSec);
    }
    return out;
}

void pushHookTargetIfExplorer(std::vector<HWND>& out, HWND hw, DWORD explorerPid) {
    if (!hw || explorerPid == 0) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(hw, &pid);
    if (pid != explorerPid) return;
    if (std::find(out.begin(), out.end(), hw) == out.end()) {
        out.push_back(hw);
    }
}

struct HookTargets {
    std::vector<HWND> trayWindows;     // Shell_TrayWnd / Shell_SecondaryTrayWnd (hide + subclass)
    std::vector<HWND> subclassWindows; // trayWindows + Progman (WH_CALLWNDPROC + subclass)
    std::vector<HWND> allHookWindows;  // subclassWindows + ApplicationManager_DesktopShellWindow (WH_GETMESSAGE)
};

// Collects Explorer UI windows strictly matching explorerPid so we never hook or
// subclass unrelated processes, and never hide/clip Progman or AppManager.
HookTargets collectHookTargets(DWORD explorerPid) {
    HookTargets targets;
    for (HWND hw : collectTrayWindows()) {
        pushHookTargetIfExplorer(targets.trayWindows, hw, explorerPid);
        pushHookTargetIfExplorer(targets.subclassWindows, hw, explorerPid);
        pushHookTargetIfExplorer(targets.allHookWindows, hw, explorerPid);
    }

    HWND hProgman = FindWindowW(L"Progman", nullptr);
    if (!hProgman) {
        hProgman = GetShellWindow();
    }
    pushHookTargetIfExplorer(targets.subclassWindows, hProgman, explorerPid);
    pushHookTargetIfExplorer(targets.allHookWindows, hProgman, explorerPid);

    HWND hAppMgr = FindWindowW(L"ApplicationManager_DesktopShellWindow", nullptr);
    pushHookTargetIfExplorer(targets.allHookWindows, hAppMgr, explorerPid);

    // Include Explorer's multitasking / staging UI threads (WH_GETMESSAGE only)
    // so Alt+Tab WM_HOTKEY is intercepted regardless of which Explorer thread owns it.
    static constexpr const wchar_t* kAltTabHookClasses[] = {
        L"ForegroundStaging",
        L"MultitaskingViewFrame",
        L"TaskSwitcherWnd",
        L"TaskSwitcherOverlayWnd",
    };
    for (const wchar_t* cls : kAltTabHookClasses) {
        HWND hw = nullptr;
        while ((hw = FindWindowExW(nullptr, hw, cls, nullptr)) != nullptr) {
            pushHookTargetIfExplorer(targets.allHookWindows, hw, explorerPid);
        }
    }

    return targets;
}

bool createSecurityDescriptor(const wchar_t* sddl, SECURITY_ATTRIBUTES& sa, PSECURITY_DESCRIPTOR& outSd) {
    outSd = nullptr;
    sa = {};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &outSd, nullptr)) {
        sa.lpSecurityDescriptor = outSd;
        return true;
    }
    return false;
}

HANDLE createSharedEventWithFallback(const wchar_t* name, DWORD* outErr, int* outTier) {
    static constexpr const wchar_t* kSddls[] = {
        L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)(A;;0x00100000;;;IU)(A;;0x00100000;;;AU)S:(ML;;NW;;;LW)",
        L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)(A;;0x00100000;;;IU)(A;;0x00100000;;;AU)",
        nullptr
    };
    DWORD lastErr = 0;
    for (int i = 0; i < 3; ++i) {
        HANDLE h = nullptr;
        if (kSddls[i]) {
            SECURITY_ATTRIBUTES sa{};
            PSECURITY_DESCRIPTOR sd = nullptr;
            if (!createSecurityDescriptor(kSddls[i], sa, sd)) {
                lastErr = GetLastError();
                continue;
            }
            h = CreateEventW(&sa, TRUE, FALSE, name);
            lastErr = h ? 0 : GetLastError();
            LocalFree(sd);
        } else {
            h = CreateEventW(nullptr, TRUE, FALSE, name);
            lastErr = h ? 0 : GetLastError();
        }
        if (h) {
            if (outErr) *outErr = 0;
            if (outTier) *outTier = i;
            return h;
        }
    }
    if (outErr) *outErr = lastErr;
    if (outTier) *outTier = -1;
    return nullptr;
}

HANDLE createSharedMappingWithFallback(const wchar_t* name, DWORD size, bool allowClientWrite, DWORD* outErr, int* outTier) {
    static constexpr const wchar_t* kSddlsRead[] = {
        L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)(A;;GR;;;IU)(A;;GR;;;AU)S:(ML;;NW;;;LW)",
        L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)(A;;GR;;;IU)(A;;GR;;;AU)",
        nullptr
    };
    static constexpr const wchar_t* kSddlsReadWrite[] = {
        L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)(A;;GRGW;;;IU)(A;;GRGW;;;AU)S:(ML;;NW;;;LW)",
        L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)(A;;GRGW;;;IU)(A;;GRGW;;;AU)",
        nullptr
    };
    const auto* sddls = allowClientWrite ? kSddlsReadWrite : kSddlsRead;
    DWORD lastErr = 0;
    for (int i = 0; i < 3; ++i) {
        HANDLE h = nullptr;
        if (sddls[i]) {
            SECURITY_ATTRIBUTES sa{};
            PSECURITY_DESCRIPTOR sd = nullptr;
            if (!createSecurityDescriptor(sddls[i], sa, sd)) {
                lastErr = GetLastError();
                continue;
            }
            h = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, size, name);
            lastErr = h ? 0 : GetLastError();
            LocalFree(sd);
        } else {
            h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, size, name);
            lastErr = h ? 0 : GetLastError();
        }
        if (h) {
            if (outErr) *outErr = 0;
            if (outTier) *outTier = i;
            return h;
        }
    }
    if (outErr) *outErr = lastErr;
    if (outTier) *outTier = -1;
    return nullptr;
}

constexpr wchar_t kRunKeyPath[]       = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[]     = L"WinLitePP";
constexpr wchar_t kSerializeKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Serialize";
constexpr wchar_t kWinlogonKeyPath[]  = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon";

bool containsCaseInsensitive(const std::wstring& haystack, const std::wstring& needle) {
    if (needle.empty()) return true;
    auto toLower = [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); };
    auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
                          [&](wchar_t a, wchar_t b) { return toLower(a) == toLower(b); });
    return it != haystack.end();
}

bool readHkcuString(const wchar_t* subKey, const wchar_t* valueName, std::wstring& out) {
    out.clear();
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD byteSize = 0;
    LONG rc = RegQueryValueExW(hKey, valueName, nullptr, &type, nullptr, &byteSize);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || byteSize == 0) {
        RegCloseKey(hKey);
        return false;
    }
    std::wstring buf(byteSize / sizeof(wchar_t) + 1, L'\0');
    rc = RegQueryValueExW(hKey, valueName, nullptr, &type,
                          reinterpret_cast<LPBYTE>(buf.data()), &byteSize);
    RegCloseKey(hKey);
    if (rc != ERROR_SUCCESS) return false;
    buf.resize(wcsnlen(buf.c_str(), buf.size()));
    out = std::move(buf);
    return true;
}

bool deleteHkcuValue(const wchar_t* subKey, const wchar_t* valueName, LONG* outErr = nullptr) {
    HKEY hKey = nullptr;
    LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_SET_VALUE, &hKey);
    if (rc == ERROR_FILE_NOT_FOUND) {
        if (outErr) *outErr = ERROR_SUCCESS;
        return true;
    }
    if (rc != ERROR_SUCCESS) {
        if (outErr) *outErr = rc;
        return false;
    }
    rc = RegDeleteValueW(hKey, valueName);
    RegCloseKey(hKey);
    if (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND) {
        if (outErr) *outErr = ERROR_SUCCESS;
        return true;
    }
    if (outErr) *outErr = rc;
    return false;
}

bool setStartupDelayZero() {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSerializeKeyPath, 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    DWORD zero = 0;
    LONG rc = RegSetValueExW(hKey, L"StartupDelayInMSec", 0, REG_DWORD,
                             reinterpret_cast<const BYTE*>(&zero), sizeof(zero));
    RegCloseKey(hKey);
    return rc == ERROR_SUCCESS;
}

} // namespace

void PowerService::diagLog(const std::wstring& msg) const {
    if (!diagnosticsLog_) return;

    SYSTEMTIME st = {};
    GetLocalTime(&st);
    wchar_t prefix[64] = {};
    swprintf_s(prefix, L"[%02u:%02u:%02u.%03u] [WinLite++ Power] ",
               st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    std::wstring line = std::wstring(prefix) + msg + L"\r\n";
    OutputDebugStringW(line.c_str());
}

void PowerService::setHookDllEnabled(bool enabled) {
    if (hookDllEnabled_ == enabled) return;
    hookDllEnabled_ = enabled;
    diagLog(std::wstring(L"setHookDllEnabled=") + (enabled ? L"true" : L"false"));
    if (!taskbarHidden_) return;

    if (enabled) {
        failedExplorerPid_ = 0;
        hookRetryAfterTick_ = 0;
        installExplorerHook();
        enforceTaskbarHidden();
    } else {
        removeExplorerHook(false);
        enforceTaskbarHidden();
    }
}

void PowerService::setAltTabHookEnabled(bool enabled) {
    if (altTabHookEnabled_ == enabled) return;
    altTabHookEnabled_ = enabled;
    if (hookShmPtr_) {
        auto* shm = static_cast<TaskbarHookShm*>(hookShmPtr_);
        InterlockedExchange(&shm->customAltTab, enabled ? 1 : 0);
    }
    diagLog(std::wstring(L"setAltTabHookEnabled=") + (enabled ? L"true" : L"false"));
}

void PowerService::setDiagnosticsLog(bool enabled) {
    diagnosticsLog_ = enabled;
    if (hookShmPtr_) {
        auto* shm = static_cast<TaskbarHookShm*>(hookShmPtr_);
        InterlockedExchange(&shm->diagnosticsLog, enabled ? 1 : 0);
    }
    if (enabled) {
        diagLog(L"Diagnostics logging enabled (elevated=" +
                std::wstring(isProcessElevatedLocal() ? L"true" : L"false") +
                L", hookActive=" + std::wstring(isTaskbarHookActive() ? L"true" : L"false") + L")");
    }
}

void PowerService::saveAndEnableAutoHide() {
    if (!savedAppBarState_) {
        origAppBarState_ = queryAppBarState();
        savedAppBarState_ = true;
        if ((origAppBarState_ & ABS_AUTOHIDE) == 0) {
            applyAppBarState(origAppBarState_ | ABS_AUTOHIDE);
            modifiedAppBarState_ = true;
            diagLog(L"ABM_SETSTATE: enabled ABS_AUTOHIDE (orig=" + std::to_wstring(origAppBarState_) + L")");
        } else {
            diagLog(L"ABM_GETSTATE: ABS_AUTOHIDE already enabled (state=" + std::to_wstring(origAppBarState_) + L")");
        }
    }
}

void PowerService::restoreAutoHideState() {
    if (modifiedAppBarState_) {
        applyAppBarState(origAppBarState_);
        diagLog(L"ABM_SETSTATE: restored orig=" + std::to_wstring(origAppBarState_));
        modifiedAppBarState_ = false;
    }
    savedAppBarState_ = false;
}

void PowerService::installWinEventHooks() {
    g_taskbarGuard = this;
    if (!showHook_) {
        showHook_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW,
                                    nullptr, taskbarEventHookProc, 0, 0,
                                    WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
    if (!locHook_) {
        locHook_ = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE,
                                   nullptr, taskbarEventHookProc, 0, 0,
                                   WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
}

void PowerService::removeWinEventHooks() {
    if (showHook_) {
        UnhookWinEvent(showHook_);
        showHook_ = nullptr;
    }
    if (locHook_) {
        UnhookWinEvent(locHook_);
        locHook_ = nullptr;
    }
    if (g_taskbarGuard == this) {
        g_taskbarGuard = nullptr;
    }
}

bool PowerService::installExplorerHook() {
    if (!hookDllEnabled_) return false;

    auto trays = collectTrayWindows();
    if (trays.empty()) {
        diagLog(L"installExplorerHook: no tray windows found");
        return false;
    }

    DWORD explorerPid = 0;
    GetWindowThreadProcessId(trays[0], &explorerPid);
    if (explorerPid == 0) return false;

    HookTargets targets = collectHookTargets(explorerPid);
    if (targets.trayWindows.empty()) {
        diagLog(L"installExplorerHook: no explorer tray windows matched pid");
        return false;
    }

    std::vector<DWORD> callWndTids;
    for (HWND hw : targets.subclassWindows) {
        DWORD tid = GetWindowThreadProcessId(hw, nullptr);
        if (tid != 0 && std::find(callWndTids.begin(), callWndTids.end(), tid) == callWndTids.end()) {
            callWndTids.push_back(tid);
        }
    }

    std::vector<DWORD> getMsgTids;
    for (HWND hw : targets.allHookWindows) {
        DWORD tid = GetWindowThreadProcessId(hw, nullptr);
        if (tid != 0 && std::find(getMsgTids.begin(), getMsgTids.end(), tid) == getMsgTids.end()) {
            getMsgTids.push_back(tid);
        }
    }

    const bool sameExplorer = (isTaskbarHookActive() && hookedExplorerPid_ == explorerPid);
    if (!sameExplorer && isTaskbarHookActive()) {
        removeExplorerHook(false);
    }

    if (hookCmdMsg_ == 0) {
        hookCmdMsg_ = RegisterWindowMessageW(kHookCmdMsgName);
    }

    // Create shared memory & alive event with explicit read/sync access for Medium IL explorer.exe
    // so the hook works seamlessly even when WinLite++ runs elevated (Task Scheduler / Admin).
    if (!hookAliveEvent_) {
        DWORD err = 0;
        int tier = -1;
        hookAliveEvent_ = createSharedEventWithFallback(kAliveEventName, &err, &tier);
        diagLog(hookAliveEvent_
                    ? (L"CreateEventW OK (tier=" + std::to_wstring(tier) + L")")
                    : (L"CreateEventW FAILED err=" + std::to_wstring(err)));
    }

    if (!hookShm_) {
        DWORD err = 0;
        int tier = -1;
        hookShm_ = createSharedMappingWithFallback(kShmName, sizeof(TaskbarHookShm), false, &err, &tier);
        if (hookShm_) {
            hookShmPtr_ = MapViewOfFile(hookShm_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TaskbarHookShm));
            diagLog(hookShmPtr_
                        ? (L"CreateFileMappingW+MapView OK (tier=" + std::to_wstring(tier) + L")")
                        : (L"MapViewOfFile FAILED err=" + std::to_wstring(GetLastError())));
        } else {
            diagLog(L"CreateFileMappingW FAILED err=" + std::to_wstring(err));
        }
    }

    if (!hookAliveEvent_ || !hookShmPtr_) {
        failedExplorerPid_ = explorerPid;
        hookRetryAfterTick_ = GetTickCount64() + kHookRetryCooldownMs;
        return false;
    }

    auto* shm = static_cast<TaskbarHookShm*>(hookShmPtr_);
    shm->hostPid = GetCurrentProcessId();
    InterlockedExchange(&shm->unloadFlag, 0);
    InterlockedExchange(&shm->suppressTaskbar, 1);
    InterlockedExchange(&shm->diagnosticsLog, diagnosticsLog_ ? 1 : 0);
    InterlockedExchange(&shm->customAltTab, altTabHookEnabled_ ? 1 : 0);

    if (!hookDll_) {
        std::wstring dllPath = getSiblingPath(kHookDllName);
        if (dllPath.empty() || GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
            diagLog(L"Hook DLL missing: " + dllPath);
            failedExplorerPid_ = explorerPid;
            hookRetryAfterTick_ = GetTickCount64() + kHookRetryCooldownMs;
            return false;
        }
        hookDll_ = LoadLibraryW(dllPath.c_str());
        if (!hookDll_) {
            diagLog(L"LoadLibraryW failed err=" + std::to_wstring(GetLastError()));
            failedExplorerPid_ = explorerPid;
            hookRetryAfterTick_ = GetTickCount64() + kHookRetryCooldownMs;
            return false;
        }
    }

    FARPROC rawCallWnd = GetProcAddress(hookDll_, "WinLiteTaskbarCallWndProc");
    HOOKPROC callWndProc = nullptr;
    std::memcpy(&callWndProc, &rawCallWnd, sizeof(callWndProc));
    if (!callWndProc) {
        diagLog(L"GetProcAddress(WinLiteTaskbarCallWndProc) failed err=" + std::to_wstring(GetLastError()));
        failedExplorerPid_ = explorerPid;
        hookRetryAfterTick_ = GetTickCount64() + kHookRetryCooldownMs;
        return false;
    }

    FARPROC rawGetMsg = GetProcAddress(hookDll_, "WinLiteTaskbarGetMsgProc");
    HOOKPROC getMsgProc = nullptr;
    std::memcpy(&getMsgProc, &rawGetMsg, sizeof(getMsgProc));
    if (!getMsgProc) {
        diagLog(L"GetProcAddress(WinLiteTaskbarGetMsgProc) failed err=" + std::to_wstring(GetLastError()));
    }

    for (DWORD tid : callWndTids) {
        if (std::find(hookedTids_.begin(), hookedTids_.end(), tid) != hookedTids_.end()) {
            continue;
        }
        HHOOK hk = SetWindowsHookExW(WH_CALLWNDPROC, callWndProc, hookDll_, tid);
        if (hk) {
            trayHooks_.push_back(hk);
            hookedTids_.push_back(tid);
        } else {
            diagLog(L"SetWindowsHookExW(WH_CALLWNDPROC) failed tid=" + std::to_wstring(tid) +
                    L" err=" + std::to_wstring(GetLastError()));
        }
    }

    if (getMsgProc) {
        for (DWORD tid : getMsgTids) {
            if (std::find(hookedGetMsgTids_.begin(), hookedGetMsgTids_.end(), tid) != hookedGetMsgTids_.end()) {
                continue;
            }
            HHOOK hk = SetWindowsHookExW(WH_GETMESSAGE, getMsgProc, hookDll_, tid);
            if (hk) {
                getMsgHooks_.push_back(hk);
                hookedGetMsgTids_.push_back(tid);
            } else {
                diagLog(L"SetWindowsHookExW(WH_GETMESSAGE) failed tid=" + std::to_wstring(tid) +
                        L" err=" + std::to_wstring(GetLastError()));
            }
        }
    }

    if (!isTaskbarHookActive()) {
        failedExplorerPid_ = explorerPid;
        hookRetryAfterTick_ = GetTickCount64() + kHookRetryCooldownMs;
        return false;
    }

    hookedExplorerPid_ = explorerPid;
    failedExplorerPid_ = 0;
    hookRetryAfterTick_ = 0;

    // Trigger synchronous subclass installation on Explorer's UI threads for every
    // tray window (hide + SC_TASKLIST + Win10 IImmersiveLauncher10RS) and Progman (sent SC_TASKLIST only).
    for (HWND hw : targets.subclassWindows) {
        DWORD_PTR res = 0;
        LRESULT sent = SendMessageTimeoutW(hw, hookCmdMsg_, 1, 0,
                                           SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &res);
        if (!sent) {
            diagLog(L"SendMessageTimeoutW(install) failed err=" + std::to_wstring(GetLastError()));
        }
    }
    diagLog(L"Explorer hook active pid=" + std::to_wstring(explorerPid) +
            L" trays=" + std::to_wstring(targets.trayWindows.size()) +
            L" callWndTids=" + std::to_wstring(hookedTids_.size()) +
            L" getMsgTids=" + std::to_wstring(hookedGetMsgTids_.size()));
    return true;
}

void PowerService::updateExplorerHookState(bool suppress) {
    if (!hookShmPtr_) return;
    auto* shm = static_cast<TaskbarHookShm*>(hookShmPtr_);
    InterlockedExchange(&shm->unloadFlag, 0);
    InterlockedExchange(&shm->suppressTaskbar, suppress ? 1 : 0);
    InterlockedExchange(&shm->diagnosticsLog, diagnosticsLog_ ? 1 : 0);
    InterlockedExchange(&shm->customAltTab, altTabHookEnabled_ ? 1 : 0);

    if (hookCmdMsg_ != 0 && !trayHooks_.empty()) {
        for (HWND hw : collectTrayWindows()) {
            DWORD_PTR res = 0;
            SendMessageTimeoutW(hw, hookCmdMsg_, suppress ? 1 : 0, 0,
                                SMTO_ABORTIFHUNG | SMTO_BLOCK, 500, &res);
        }
    }
}

void PowerService::removeExplorerHook(bool restoreVisible) {
    if (hookShmPtr_) {
        auto* shm = static_cast<TaskbarHookShm*>(hookShmPtr_);
        InterlockedExchange(&shm->suppressTaskbar, 0);
        InterlockedExchange(&shm->customAltTab, 0);
        InterlockedExchange(&shm->unloadFlag, 1);
    }

    if (hookCmdMsg_ != 0 && !trayHooks_.empty()) {
        DWORD pid = hookedExplorerPid_;
        if (pid == 0) {
            auto trays = collectTrayWindows();
            if (!trays.empty()) {
                GetWindowThreadProcessId(trays[0], &pid);
            }
        }
        if (pid != 0) {
            HookTargets targets = collectHookTargets(pid);
            // Tear down subclasses AND restore ShowStartView vtable slot synchronously
            // before unhooking so Explorer never jumps into unmapped code.
            for (HWND hw : targets.subclassWindows) {
                const bool isTray = isTaskbarClassHwnd(hw);
                DWORD_PTR res = 0;
                SendMessageTimeoutW(hw, hookCmdMsg_, 2, (isTray && restoreVisible) ? 1 : 0,
                                    SMTO_ABORTIFHUNG | SMTO_BLOCK, 500, &res);
            }
        }
    }

    for (HHOOK hk : getMsgHooks_) {
        if (hk) UnhookWindowsHookEx(hk);
    }
    getMsgHooks_.clear();
    hookedGetMsgTids_.clear();

    for (HHOOK hk : trayHooks_) {
        if (hk) UnhookWindowsHookEx(hk);
    }
    trayHooks_.clear();
    hookedTids_.clear();
    hookedExplorerPid_ = 0;

    if (hookTrayIconShmPtr_) {
        UnmapViewOfFile(hookTrayIconShmPtr_);
        hookTrayIconShmPtr_ = nullptr;
    }
    if (hookTrayIconShm_) {
        CloseHandle(hookTrayIconShm_);
        hookTrayIconShm_ = nullptr;
    }
    if (hookShmPtr_) {
        UnmapViewOfFile(hookShmPtr_);
        hookShmPtr_ = nullptr;
    }
    if (hookShm_) {
        CloseHandle(hookShm_);
        hookShm_ = nullptr;
    }
    if (hookAliveEvent_) {
        CloseHandle(hookAliveEvent_);
        hookAliveEvent_ = nullptr;
    }
    if (hookDll_) {
        FreeLibrary(hookDll_);
        hookDll_ = nullptr;
    }
}

HICON PowerService::readTrayIconBitmap(HWND toolbarHwnd, int32_t iBitmap) {
    if (!hookDllEnabled_ || !isTaskbarHookActive() || hookCmdMsg_ == 0) return nullptr;
    if (!toolbarHwnd || iBitmap < 0 || !IsWindow(toolbarHwnd)) return nullptr;

    DWORD tbPid = 0;
    GetWindowThreadProcessId(toolbarHwnd, &tbPid);
    if (tbPid == 0 || tbPid != hookedExplorerPid_) return nullptr;

    HWND shellTray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!shellTray) return nullptr;
    DWORD trayPid = 0;
    GetWindowThreadProcessId(shellTray, &trayPid);
    if (trayPid != hookedExplorerPid_) return nullptr;

    if (!hookTrayIconShm_) {
        DWORD err = 0;
        int tier = -1;
        hookTrayIconShm_ = createSharedMappingWithFallback(
            kTrayIconShmName, sizeof(TrayIconShm), true, &err, &tier);
        if (!hookTrayIconShm_) {
            diagLog(L"CreateFileMappingW(TrayIcon) FAILED err=" + std::to_wstring(err));
            return nullptr;
        }
        hookTrayIconShmPtr_ = MapViewOfFile(
            hookTrayIconShm_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TrayIconShm));
        if (!hookTrayIconShmPtr_) {
            diagLog(L"MapViewOfFile(TrayIcon) FAILED err=" + std::to_wstring(GetLastError()));
            CloseHandle(hookTrayIconShm_);
            hookTrayIconShm_ = nullptr;
            return nullptr;
        }
    }

    auto* shm = static_cast<TrayIconShm*>(hookTrayIconShmPtr_);
    LONG seq = ++trayIconSeq_;
    if (seq <= 0) {
        trayIconSeq_ = 1;
        seq = 1;
    }

    shm->version = kTrayIconShmVersion;
    shm->size = sizeof(TrayIconShm);
    shm->toolbarHwnd = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(toolbarHwnd));
    shm->iBitmap = iBitmap;
    shm->width = 0;
    shm->height = 0;
    InterlockedExchange(&shm->status, kTrayIconStatusPending);
    InterlockedExchange(&shm->responseSeq, 0);
    InterlockedExchange(&shm->requestSeq, seq);

    DWORD_PTR res = 0;
    LRESULT sent = SendMessageTimeoutW(shellTray, hookCmdMsg_, kCmdReadTrayIcon,
                                       static_cast<LPARAM>(seq),
                                       SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &res);
    if (!sent) return nullptr;

    if (InterlockedCompareExchange(&shm->responseSeq, 0, 0) != seq) return nullptr;
    if (InterlockedCompareExchange(&shm->status, 0, 0) != kTrayIconStatusOk) return nullptr;

    const int w = shm->width;
    const int h = shm->height;
    return createIconFromBgra(shm->bgra, w, h);
}

void PowerService::reinstallTaskbarHook() {
    if (!taskbarHidden_) return;
    failedExplorerPid_ = 0;
    hookRetryAfterTick_ = 0;
    removeExplorerHook(false);
    saveAndEnableAutoHide();
    installWinEventHooks();
    if (hookDllEnabled_) {
        installExplorerHook();
    }
    enforceTaskbarHidden();
}

PowerService::~PowerService() {
    restoreTaskbar();
}

bool PowerService::lock() {
    return LockWorkStation() != FALSE;
}

bool PowerService::sleep() {
    enableShutdownPrivilege();
    return SetSuspendState(FALSE, FALSE, FALSE) != FALSE;
}

bool PowerService::signOut() {
    return ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_MAJOR_OTHER) != FALSE;
}

bool PowerService::restart() {
    if (!enableShutdownPrivilege()) return false;
    return ExitWindowsEx(EWX_REBOOT | EWX_FORCEIFHUNG, SHTDN_REASON_MAJOR_OTHER) != FALSE;
}

bool PowerService::shutdown() {
    if (!enableShutdownPrivilege()) return false;
    return ExitWindowsEx(EWX_SHUTDOWN | EWX_POWEROFF | EWX_FORCEIFHUNG, SHTDN_REASON_MAJOR_OTHER) != FALSE;
}

bool PowerService::setTaskbarHidden(bool hidden) {
    HWND hPrimary = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!hPrimary && hidden) return false;

    if (hidden) {
        if (!savedState_ && hPrimary) {
            origPrimaryVis_ = IsWindowVisible(hPrimary) != FALSE;
            savedState_ = true;
        }
        taskbarHidden_ = true;
        saveAndEnableAutoHide();

        if (hPrimary && IsWindowVisible(hPrimary)) {
            ShowWindow(hPrimary, SW_HIDE);
        }
        setSecondaryTaskbarsVisible(SW_HIDE);

        installWinEventHooks();

        // Open-Shell / ExplorerPatcher style in-process Shell_TrayWnd subclass hook.
        if (hookDllEnabled_) {
            installExplorerHook();
        }
    } else {
        removeExplorerHook(true);
        removeWinEventHooks();
        restoreAutoHideState();
        taskbarHidden_ = false;
        for (HWND hw : collectTrayWindows()) {
            clearWindowRegionIfSet(hw);
        }
        if (hPrimary && !IsWindowVisible(hPrimary)) {
            ShowWindow(hPrimary, SW_SHOW);
        }
        setSecondaryTaskbarsVisible(SW_SHOW);
        savedState_ = false;
        failedExplorerPid_ = 0;
        hookRetryAfterTick_ = 0;
    }
    return true;
}

void PowerService::enforceTaskbarHidden() {
    if (!taskbarHidden_) return;

    saveAndEnableAutoHide();
    installWinEventHooks();

    auto trays = collectTrayWindows();
    if (trays.empty()) return;

    if (hookDllEnabled_) {
        DWORD explorerPid = 0;
        GetWindowThreadProcessId(trays[0], &explorerPid);

        bool missingTid = false;
        if (explorerPid != 0) {
            HookTargets targets = collectHookTargets(explorerPid);
            for (HWND hw : targets.subclassWindows) {
                DWORD tid = GetWindowThreadProcessId(hw, nullptr);
                if (tid != 0 && std::find(hookedTids_.begin(), hookedTids_.end(), tid) == hookedTids_.end()) {
                    missingTid = true;
                    break;
                }
            }
            if (!missingTid) {
                for (HWND hw : targets.allHookWindows) {
                    DWORD tid = GetWindowThreadProcessId(hw, nullptr);
                    if (tid != 0 && std::find(hookedGetMsgTids_.begin(), hookedGetMsgTids_.end(), tid) == hookedGetMsgTids_.end()) {
                        missingTid = true;
                        break;
                    }
                }
            }
        }

        const bool needInstall = (explorerPid != 0 && (explorerPid != hookedExplorerPid_ || missingTid));
        const bool canRetry = (explorerPid != failedExplorerPid_) || (GetTickCount64() >= hookRetryAfterTick_);
        if (needInstall && canRetry) {
            installExplorerHook();
        } else if (hookShmPtr_) {
            auto* shm = static_cast<TaskbarHookShm*>(hookShmPtr_);
            InterlockedExchange(&shm->suppressTaskbar, 1);
            InterlockedExchange(&shm->unloadFlag, 0);
            InterlockedExchange(&shm->diagnosticsLog, diagnosticsLog_ ? 1 : 0);
            InterlockedExchange(&shm->customAltTab, altTabHookEnabled_ ? 1 : 0);
        }
    }

    for (HWND hw : trays) {
        if (IsWindowVisible(hw)) {
            diagLog(L"enforceTaskbarHidden: re-hiding visible tray hwnd");
            if (hookCmdMsg_ != 0 && !trayHooks_.empty()) {
                DWORD_PTR res = 0;
                SendMessageTimeoutW(hw, hookCmdMsg_, 1, 0,
                                    SMTO_ABORTIFHUNG | SMTO_BLOCK, 300, &res);
            }
            if (IsWindowVisible(hw)) {
                ShowWindow(hw, SW_HIDE);
            }
        }
    }
}

void PowerService::restoreTaskbar() {
    if (!taskbarHidden_ && !savedState_ && !savedAppBarState_ &&
        trayHooks_.empty() && getMsgHooks_.empty() && !showHook_ && !locHook_) {
        return;
    }
    const bool shouldRestore = origPrimaryVis_ && (taskbarHidden_ || savedState_);
    removeExplorerHook(shouldRestore);
    removeWinEventHooks();
    restoreAutoHideState();

    for (HWND hw : collectTrayWindows()) {
        clearWindowRegionIfSet(hw);
    }

    if (shouldRestore) {
        HWND hPrimary = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (hPrimary) {
            ShowWindow(hPrimary, SW_SHOW);
        }
        setSecondaryTaskbarsVisible(SW_SHOW);
    }
    taskbarHidden_ = false;
    savedState_ = false;
    failedExplorerPid_ = 0;
    hookRetryAfterTick_ = 0;
}

bool PowerService::restartElevated() {
    std::wstring exe = getCurrentExePath();
    if (exe.empty()) return false;

    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOASYNC;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.nShow = SW_SHOWNORMAL;

    return ShellExecuteExW(&sei) != FALSE;
}

bool PowerService::isAutoStartEnabled() {
    std::wstring runVal;
    if (readHkcuString(kRunKeyPath, kRunValueName, runVal) && !runVal.empty()) {
        return true;
    }
    std::wstring shellVal;
    if (readHkcuString(kWinlogonKeyPath, L"Shell", shellVal) &&
        containsCaseInsensitive(shellVal, L"winlite-pp.exe")) {
        return true;
    }
    return isStartupTaskInstalled();
}

bool PowerService::setAutoStartEnabled(bool enabled, std::wstring* outError) {
    if (enabled) {
        std::wstring exe = getCurrentExePath();
        if (exe.empty()) {
            if (outError) *outError = L"Unable to resolve executable path.";
            return false;
        }
        std::wstring quotedExe = L"\"" + exe + L"\"";

        HKEY hKey = nullptr;
        LONG rc = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, nullptr, 0,
                                  KEY_SET_VALUE, nullptr, &hKey, nullptr);
        if (rc != ERROR_SUCCESS) {
            if (outError) *outError = L"Failed to open HKCU Run key (error " + std::to_wstring(rc) + L").";
            return false;
        }
        DWORD bytes = static_cast<DWORD>((quotedExe.size() + 1) * sizeof(wchar_t));
        rc = RegSetValueExW(hKey, kRunValueName, 0, REG_SZ,
                            reinterpret_cast<const BYTE*>(quotedExe.c_str()), bytes);
        RegCloseKey(hKey);
        if (rc != ERROR_SUCCESS) {
            if (outError) *outError = L"Failed to write HKCU Run value (error " + std::to_wstring(rc) + L").";
            return false;
        }
        setStartupDelayZero();
        return true;
    }

    bool ok = true;
    LONG err = ERROR_SUCCESS;
    if (!deleteHkcuValue(kRunKeyPath, kRunValueName, &err)) {
        ok = false;
        if (outError) *outError = L"Failed to remove HKCU Run entry (error " + std::to_wstring(err) + L").";
    }

    std::wstring shellVal;
    if (readHkcuString(kWinlogonKeyPath, L"Shell", shellVal) &&
        containsCaseInsensitive(shellVal, L"winlite-pp.exe")) {
        if (!deleteHkcuValue(kWinlogonKeyPath, L"Shell", &err)) {
            ok = false;
            if (outError && outError->empty()) {
                *outError = L"Failed to restore default Winlogon\\Shell (error " + std::to_wstring(err) + L").";
            }
        }
    }

    if (isStartupTaskInstalled()) {
        std::wstring taskErr;
        if (!uninstallStartupTask(&taskErr)) {
            ok = false;
            if (outError && outError->empty()) {
                *outError = taskErr;
            }
        }
    }
    return ok;
}

bool PowerService::isStartupTaskInstalled() {
    DWORD exitCode = 1;
    if (!runHiddenProcess(L"schtasks.exe /Query /TN \"WinLitePP\"", exitCode)) {
        return false;
    }
    return exitCode == 0;
}

bool PowerService::installStartupTask(std::wstring* outError) {
    std::wstring exe = getCurrentExePath();
    if (exe.empty()) {
        if (outError) *outError = L"Unable to resolve executable path.";
        return false;
    }

    std::wstring workDir = exe;
    size_t slash = workDir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) workDir = workDir.substr(0, slash);

    wchar_t userBuf[256] = {};
    DWORD userLen = 256;
    GetUserNameW(userBuf, &userLen);
    std::wstring userId = userBuf;

    wchar_t domainBuf[256] = {};
    DWORD domainLen = 256;
    if (GetEnvironmentVariableW(L"USERDOMAIN", domainBuf, domainLen) > 0) {
        userId = std::wstring(domainBuf) + L"\\" + userBuf;
    }

    std::wstring xml =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.4\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"  <RegistrationInfo>\r\n"
        L"    <Description>WinLite++ desktop shell (instant logon, elevated admin-window parity)</Description>\r\n"
        L"  </RegistrationInfo>\r\n"
        L"  <Triggers>\r\n"
        L"    <LogonTrigger>\r\n"
        L"      <Enabled>true</Enabled>\r\n"
        L"      <UserId>" + xmlEscape(userId) + L"</UserId>\r\n"
        L"      <Delay>PT0S</Delay>\r\n"
        L"    </LogonTrigger>\r\n"
        L"  </Triggers>\r\n"
        L"  <Principals>\r\n"
        L"    <Principal id=\"Author\">\r\n"
        L"      <UserId>" + xmlEscape(userId) + L"</UserId>\r\n"
        L"      <LogonType>InteractiveToken</LogonType>\r\n"
        L"      <RunLevel>HighestAvailable</RunLevel>\r\n"
        L"    </Principal>\r\n"
        L"  </Principals>\r\n"
        L"  <Settings>\r\n"
        L"    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n"
        L"    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\r\n"
        L"    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\r\n"
        L"    <AllowHardTerminate>true</AllowHardTerminate>\r\n"
        L"    <StartWhenAvailable>true</StartWhenAvailable>\r\n"
        L"    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>\r\n"
        L"    <AllowStartOnDemand>true</AllowStartOnDemand>\r\n"
        L"    <Enabled>true</Enabled>\r\n"
        L"    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\r\n"
        L"    <Priority>2</Priority>\r\n"
        L"  </Settings>\r\n"
        L"  <Actions Context=\"Author\">\r\n"
        L"    <Exec>\r\n"
        L"      <Command>" + xmlEscape(exe) + L"</Command>\r\n"
        L"      <WorkingDirectory>" + xmlEscape(workDir) + L"</WorkingDirectory>\r\n"
        L"    </Exec>\r\n"
        L"  </Actions>\r\n"
        L"</Task>\r\n";

    wchar_t tempDir[MAX_PATH] = {};
    if (!GetTempPathW(MAX_PATH, tempDir)) {
        if (outError) *outError = L"GetTempPathW failed.";
        return false;
    }
    std::wstring xmlPath = std::wstring(tempDir) + L"winlite_pp_task.xml";

    HANDLE hFile = CreateFileW(xmlPath.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        if (outError) *outError = L"Failed to create temporary task XML.";
        return false;
    }
    const WORD bom = 0xFEFF;
    DWORD written = 0;
    WriteFile(hFile, &bom, sizeof(bom), &written, nullptr);
    WriteFile(hFile, xml.data(), static_cast<DWORD>(xml.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(hFile);

    std::wstring args = L"/Create /TN \"WinLitePP\" /XML \"" + xmlPath + L"\" /F";
    bool ok = false;
    if (isProcessElevatedLocal()) {
        DWORD exitCode = 1;
        ok = runHiddenProcess(L"schtasks.exe " + args, exitCode) && exitCode == 0;
    } else {
        SHELLEXECUTEINFOW sei = {};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = L"runas";
        sei.lpFile = L"schtasks.exe";
        sei.lpParameters = args.c_str();
        sei.nShow = SW_HIDE;
        if (ShellExecuteExW(&sei) && sei.hProcess) {
            WaitForSingleObject(sei.hProcess, 15000);
            DWORD exitCode = 1;
            GetExitCodeProcess(sei.hProcess, &exitCode);
            CloseHandle(sei.hProcess);
            ok = (exitCode == 0);
        }
    }

    DeleteFileW(xmlPath.c_str());
    if (ok) {
        // Remove Windows' artificial Explorer logon startup delay (only on explicit startup install).
        setStartupDelayZero();
    }
    if (!ok && outError) *outError = L"schtasks /Create failed or was cancelled.";
    return ok;
}

bool PowerService::uninstallStartupTask(std::wstring* outError) {
    std::wstring args = L"/Delete /TN \"WinLitePP\" /F";
    bool ok = false;
    if (isProcessElevatedLocal()) {
        DWORD exitCode = 1;
        ok = runHiddenProcess(L"schtasks.exe " + args, exitCode) && exitCode == 0;
    } else {
        SHELLEXECUTEINFOW sei = {};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = L"runas";
        sei.lpFile = L"schtasks.exe";
        sei.lpParameters = args.c_str();
        sei.nShow = SW_HIDE;
        if (ShellExecuteExW(&sei) && sei.hProcess) {
            WaitForSingleObject(sei.hProcess, 15000);
            DWORD exitCode = 1;
            GetExitCodeProcess(sei.hProcess, &exitCode);
            CloseHandle(sei.hProcess);
            ok = (exitCode == 0);
        }
    }
    if (!ok && outError) *outError = L"schtasks /Delete failed or task not found.";
    return ok;
}

bool PowerService::openWindowsSettings(const std::wstring& uri) {
    HINSTANCE res = ShellExecuteW(nullptr, L"open", uri.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<intptr_t>(res) > 32;
}

} // namespace winlite

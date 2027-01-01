#include "platform/tray.hpp"

#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

namespace winlite {

namespace {

// Exact 64-bit explorer.exe TBBUTTON & TRAYDATA layouts on Windows 10 19044.
struct TbButton64 {
    int32_t iBitmap;
    int32_t idCommand;
    uint8_t fsState;
    uint8_t fsStyle;
    uint8_t reserved[6];
    uint64_t dwData;
    uint64_t iString;
};
static_assert(sizeof(TbButton64) == 32, "TbButton64 must match x64 TBBUTTON");

struct TrayData64 {
    uint64_t hwnd;
    uint32_t uID;
    uint32_t uCallbackMsg;
    uint32_t reserved[2];
    uint64_t hIcon;
};
static_assert(sizeof(TrayData64) == 32, "TrayData64 must match Win10 x64 TRAYDATA");

struct TrayIconKey {
    HWND hwnd = nullptr;
    UINT uid = 0;

    bool operator==(const TrayIconKey& o) const noexcept {
        return hwnd == o.hwnd && uid == o.uid;
    }
};

struct TrayIconKeyHash {
    size_t operator()(const TrayIconKey& k) const noexcept {
        size_t h1 = std::hash<uintptr_t>{}(reinterpret_cast<uintptr_t>(k.hwnd));
        size_t h2 = std::hash<UINT>{}(k.uid);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
    }
};

std::wstring queryExePathSafe(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) return {};

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};

    wchar_t buf[MAX_PATH * 2] = {};
    DWORD len = MAX_PATH * 2;
    std::wstring res;
    if (QueryFullProcessImageNameW(hProc, 0, buf, &len)) {
        res.assign(buf, len);
    }
    CloseHandle(hProc);
    return res;
}

HWND findMainTrayToolbar() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray) return nullptr;
    HWND notify = FindWindowExW(tray, nullptr, L"TrayNotifyWnd", nullptr);
    if (!notify) return nullptr;
    HWND pager = FindWindowExW(notify, nullptr, L"SysPager", nullptr);
    if (!pager) return nullptr;
    return FindWindowExW(pager, nullptr, L"ToolbarWindow32", nullptr);
}

HWND findOverflowTrayToolbar() {
    HWND overflow = FindWindowW(L"NotifyIconOverflowWindow", nullptr);
    if (!overflow) return nullptr;
    return FindWindowExW(overflow, nullptr, L"ToolbarWindow32", nullptr);
}

} // namespace

struct TrayService::Impl {
    std::unordered_map<TrayIconKey, HICON, TrayIconKeyHash> iconCache;
    std::unordered_map<std::wstring, HICON> exeIconCache;

    void clear() {
        for (auto& kv : iconCache) {
            if (kv.second) DestroyIcon(kv.second);
        }
        iconCache.clear();
        for (auto& kv : exeIconCache) {
            if (kv.second) DestroyIcon(kv.second);
        }
        exeIconCache.clear();
    }

    HICON getExeFallbackIcon(const std::wstring& exePath) {
        if (exePath.empty()) return nullptr;
        auto it = exeIconCache.find(exePath);
        if (it != exeIconCache.end()) return it->second;

        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(exePath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
            exeIconCache[exePath] = sfi.hIcon;
            return sfi.hIcon;
        }
        return nullptr;
    }

    HICON cacheOrCopyIcon(HWND hwnd, UINT uid, HICON rawIcon, const std::wstring& exePath) {
        TrayIconKey key{ hwnd, uid };
        auto it = iconCache.find(key);
        if (it != iconCache.end() && it->second) {
            return it->second;
        }
        if (rawIcon) {
            HICON copied = CopyIcon(rawIcon);
            if (copied) {
                iconCache[key] = copied;
                return copied;
            }
        }
        return getExeFallbackIcon(exePath);
    }

    void enumerateToolbar(HWND toolbar, bool isOverflow,
                          std::vector<TrayIconItem>& out,
                          std::unordered_set<TrayIconKey, TrayIconKeyHash>& seenKeys) {
        if (!toolbar || !IsWindow(toolbar)) return;

        DWORD pid = 0;
        GetWindowThreadProcessId(toolbar, &pid);
        if (pid == 0) return;

        HANDLE hProc = OpenProcess(PROCESS_VM_READ | PROCESS_VM_OPERATION, FALSE, pid);
        if (!hProc) return;

        LRESULT btnCount = SendMessageW(toolbar, TB_BUTTONCOUNT, 0, 0);
        if (btnCount <= 0 || btnCount > 128) {
            CloseHandle(hProc);
            return;
        }

        const size_t kRemoteBufSize = 1024;
        void* remoteBuf = VirtualAllocEx(hProc, nullptr, kRemoteBufSize,
                                         MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!remoteBuf) {
            CloseHandle(hProc);
            return;
        }

        for (LRESULT i = 0; i < btnCount; ++i) {
            if (!SendMessageW(toolbar, TB_GETBUTTON, static_cast<WPARAM>(i),
                              reinterpret_cast<LPARAM>(remoteBuf))) {
                continue;
            }

            TbButton64 tb{};
            SIZE_T bytesRead = 0;
            if (!ReadProcessMemory(hProc, remoteBuf, &tb, sizeof(tb), &bytesRead) ||
                bytesRead < sizeof(tb)) {
                continue;
            }

            if (tb.fsState & TBSTATE_HIDDEN) continue;
            if (tb.dwData == 0) continue;

            TrayData64 td{};
            bytesRead = 0;
            if (!ReadProcessMemory(hProc, reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(tb.dwData)),
                                   &td, sizeof(td), &bytesRead) ||
                bytesRead < sizeof(td)) {
                continue;
            }

            HWND iconHwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(td.hwnd));
            if (!iconHwnd || !IsWindow(iconHwnd)) continue;

            TrayIconKey key{ iconHwnd, td.uID };
            if (seenKeys.count(key)) continue;

            // Read tooltip string safely from remote iString pointer (fallback to TB_GETBUTTONTEXTW).
            std::wstring tooltip;
            if (tb.iString > 0xFFFFULL) {
                wchar_t tipBuf[256] = {};
                SIZE_T tipRead = 0;
                if (ReadProcessMemory(hProc, reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(tb.iString)),
                                      tipBuf, sizeof(tipBuf) - sizeof(wchar_t), &tipRead) &&
                    tipRead >= sizeof(wchar_t)) {
                    tipBuf[255] = L'\0';
                    tooltip = tipBuf;
                }
            }
            if (tooltip.empty()) {
                LRESULT textLen = SendMessageW(toolbar, TB_GETBUTTONTEXTW,
                                               static_cast<WPARAM>(tb.idCommand),
                                               reinterpret_cast<LPARAM>(remoteBuf));
                if (textLen > 0 && textLen < 256) {
                    wchar_t tipBuf[256] = {};
                    SIZE_T tipRead = 0;
                    if (ReadProcessMemory(hProc, remoteBuf, tipBuf,
                                          static_cast<SIZE_T>(textLen) * sizeof(wchar_t), &tipRead)) {
                        tooltip.assign(tipBuf, std::min<size_t>(static_cast<size_t>(textLen), tipRead / sizeof(wchar_t)));
                    }
                }
            }

            // Trim newlines/spaces often found in multiline Windows tray tooltips
            while (!tooltip.empty() && (tooltip.back() == L'\r' || tooltip.back() == L'\n' || tooltip.back() == L' ')) {
                tooltip.pop_back();
            }

            std::wstring exePath = queryExePathSafe(iconHwnd);
            if (tooltip.empty() && !exePath.empty()) {
                size_t slash = exePath.find_last_of(L"\\/");
                tooltip = (slash != std::wstring::npos) ? exePath.substr(slash + 1) : exePath;
            }

            HICON rawIcon = reinterpret_cast<HICON>(static_cast<uintptr_t>(td.hIcon));
            HICON icon = cacheOrCopyIcon(iconHwnd, td.uID, rawIcon, exePath);

            TrayIconItem item;
            item.hwnd = iconHwnd;
            item.uid = td.uID;
            item.callbackMsg = td.uCallbackMsg;
            item.icon = icon;
            item.tooltip = std::move(tooltip);
            item.exePath = std::move(exePath);
            item.overflow = isOverflow;

            seenKeys.insert(key);
            out.push_back(std::move(item));
        }

        VirtualFreeEx(hProc, remoteBuf, 0, MEM_RELEASE);
        CloseHandle(hProc);
    }
};

TrayService::TrayService() : impl_(std::make_unique<Impl>()) {}

TrayService::~TrayService() {
    shutdown();
}

std::vector<TrayIconItem> TrayService::enumerate() {
    std::vector<TrayIconItem> out;
    std::unordered_set<TrayIconKey, TrayIconKeyHash> seenKeys;

    impl_->enumerateToolbar(findMainTrayToolbar(), false, out, seenKeys);
    impl_->enumerateToolbar(findOverflowTrayToolbar(), true, out, seenKeys);

    // Prune cached icons for destroyed windows so memory never grows.
    if (impl_->iconCache.size() > out.size() + 16) {
        for (auto it = impl_->iconCache.begin(); it != impl_->iconCache.end(); ) {
            if (!IsWindow(it->first.hwnd)) {
                if (it->second) DestroyIcon(it->second);
                it = impl_->iconCache.erase(it);
            } else {
                ++it;
            }
        }
    }

    return out;
}

bool TrayService::sendClick(HWND hwnd, UINT uid, UINT callbackMsg, int button, POINT screenPt) {
    if (!hwnd || !IsWindow(hwnd) || callbackMsg == 0) return false;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != 0) {
        AllowSetForegroundWindow(pid);
    }

    SetForegroundWindow(hwnd);
    SetCursorPos(screenPt.x, screenPt.y);

    if (button == 1) {
        PostMessageW(hwnd, callbackMsg, static_cast<WPARAM>(uid), WM_RBUTTONDOWN);
        PostMessageW(hwnd, callbackMsg, static_cast<WPARAM>(uid), WM_RBUTTONUP);
        PostMessageW(hwnd, callbackMsg, static_cast<WPARAM>(uid), WM_CONTEXTMENU);
    } else if (button == 2) {
        PostMessageW(hwnd, callbackMsg, static_cast<WPARAM>(uid), WM_LBUTTONDBLCLK);
        PostMessageW(hwnd, callbackMsg, static_cast<WPARAM>(uid), WM_LBUTTONUP);
    } else {
        PostMessageW(hwnd, callbackMsg, static_cast<WPARAM>(uid), WM_LBUTTONDOWN);
        PostMessageW(hwnd, callbackMsg, static_cast<WPARAM>(uid), WM_LBUTTONUP);
    }
    return true;
}

void TrayService::shutdown() {
    if (impl_) {
        impl_->clear();
    }
}

} // namespace winlite

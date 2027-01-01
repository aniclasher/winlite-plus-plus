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

struct IconFingerprint {
    uint64_t hash = 0;
    int width = 0;
    int height = 0;
    bool valid = false;

    bool operator==(const IconFingerprint& o) const noexcept {
        return valid && o.valid && hash == o.hash && width == o.width && height == o.height;
    }
};

struct IconInfoGuard {
    ICONINFO ii{};
    ~IconInfoGuard() {
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
    }
};

void hashMixBytes(uint64_t& h, const void* data, size_t len) noexcept {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= bytes[i];
        h *= 1099511628211ULL;
    }
}

bool hashBitmap(HDC memDc, HBITMAP hbm, uint8_t tag, std::vector<uint8_t>& scratch, uint64_t& h) {
    BITMAP bm{};
    if (!hbm || GetObjectW(hbm, sizeof(bm), &bm) == 0) return false;
    if (bm.bmWidth <= 0 || bm.bmHeight <= 0 || bm.bmWidth > 256 || bm.bmHeight > 256) return false;

    const size_t byteCount = static_cast<size_t>(bm.bmWidth) * static_cast<size_t>(bm.bmHeight) * 4u;
    if (scratch.size() < byteCount) scratch.resize(byteCount);

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = bm.bmWidth;
    bi.bmiHeader.biHeight = -bm.bmHeight; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    if (GetDIBits(memDc, hbm, 0, static_cast<UINT>(bm.bmHeight), scratch.data(), &bi, DIB_RGB_COLORS) <= 0) {
        return false;
    }

    hashMixBytes(h, &tag, sizeof(tag));
    hashMixBytes(h, &bm.bmWidth, sizeof(bm.bmWidth));
    hashMixBytes(h, &bm.bmHeight, sizeof(bm.bmHeight));
    hashMixBytes(h, scratch.data(), byteCount);
    return true;
}

IconFingerprint computeIconFingerprint(HICON hIcon, HDC memDc, std::vector<uint8_t>& scratch) {
    IconFingerprint fp;
    if (!hIcon || !memDc) return fp;

    IconInfoGuard guard;
    if (!GetIconInfo(hIcon, &guard.ii)) return fp;

    HBITMAP refBm = guard.ii.hbmColor ? guard.ii.hbmColor : guard.ii.hbmMask;
    BITMAP bm{};
    if (!refBm || GetObjectW(refBm, sizeof(bm), &bm) == 0) return fp;
    if (bm.bmWidth <= 0 || bm.bmHeight <= 0 || bm.bmWidth > 256 || bm.bmHeight > 256) return fp;

    uint64_t h = 14695981039346656037ULL; // FNV-1a 64-bit offset basis
    bool hashedAny = false;
    if (guard.ii.hbmColor) {
        hashedAny |= hashBitmap(memDc, guard.ii.hbmColor, 1, scratch, h);
    }
    if (guard.ii.hbmMask) {
        hashedAny |= hashBitmap(memDc, guard.ii.hbmMask, 2, scratch, h);
    }
    if (!hashedAny) return fp;

    fp.hash = h;
    fp.width = bm.bmWidth;
    fp.height = bm.bmHeight;
    fp.valid = true;
    return fp;
}

struct SnapshotEntry {
    HWND hwnd = nullptr;
    UINT uid = 0;
    UINT callbackMsg = 0;
    HICON icon = nullptr;
    bool overflow = false;
    std::wstring tooltip;

    bool operator==(const SnapshotEntry& o) const noexcept {
        return hwnd == o.hwnd && uid == o.uid && callbackMsg == o.callbackMsg &&
               icon == o.icon && overflow == o.overflow && tooltip == o.tooltip;
    }
};

} // namespace

struct TrayService::Impl {
    struct CachedIcon {
        HICON ownedIcon = nullptr;      // CopyIcon() handle owned by TrayService
        HICON lastRawIcon = nullptr;    // Last raw TRAYDATA::hIcon seen from explorer.exe
        IconFingerprint fingerprint{};
        int missingStrikes = 0;
    };

    std::unordered_map<TrayIconKey, CachedIcon, TrayIconKeyHash> iconCache;
    std::unordered_map<std::wstring, HICON> exeIconCache;
    std::vector<SnapshotEntry> lastSnapshot;
    TrayService::HookIconReader hookIconReader;
    DWORD lastExplorerPid = 0;
    bool lastChanged = true;

    void clear() {
        for (auto& kv : iconCache) {
            if (kv.second.ownedIcon) DestroyIcon(kv.second.ownedIcon);
        }
        iconCache.clear();
        for (auto& kv : exeIconCache) {
            if (kv.second) DestroyIcon(kv.second);
        }
        exeIconCache.clear();
        lastSnapshot.clear();
        lastExplorerPid = 0;
        lastChanged = true;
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

    HICON cacheOrCopyIcon(HWND hwnd, UINT uid, HICON rawIcon,
                          HWND toolbarHwnd, int32_t iBitmap,
                          const std::wstring& exePath,
                          HDC memDc, std::vector<uint8_t>& hashScratch) {
        TrayIconKey key{ hwnd, uid };
        auto it = iconCache.find(key);

        // Always obtain a fresh icon copy BEFORE destroying any previous copy so Windows'
        // USER handle uniqueness counter guarantees a distinct HICON value for
        // downstream D2D bitmap caches when pixel contents change.
        HICON copied = rawIcon ? CopyIcon(rawIcon) : nullptr;
        bool fromHook = false;
        if (!copied && hookIconReader && toolbarHwnd && iBitmap >= 0) {
            copied = hookIconReader(toolbarHwnd, iBitmap);
            fromHook = (copied != nullptr);
        }

        if (copied) {
            IconFingerprint fp = computeIconFingerprint(copied, memDc, hashScratch);
            if (it != iconCache.end() && it->second.ownedIcon) {
                it->second.missingStrikes = 0;
                const bool unchanged = (fp.valid && it->second.fingerprint.valid)
                    ? (fp == it->second.fingerprint)
                    : (!fromHook && rawIcon == it->second.lastRawIcon);
                if (unchanged) {
                    DestroyIcon(copied);
                    if (rawIcon) it->second.lastRawIcon = rawIcon;
                    return it->second.ownedIcon;
                }
                DestroyIcon(it->second.ownedIcon);
                it->second.ownedIcon = copied;
                it->second.lastRawIcon = rawIcon;
                it->second.fingerprint = fp;
                return copied;
            }

            CachedIcon entry;
            entry.ownedIcon = copied;
            entry.lastRawIcon = rawIcon;
            entry.fingerprint = fp;
            entry.missingStrikes = 0;
            iconCache[key] = entry;
            return copied;
        }

        // Preserve last known good icon on transient CopyIcon failure or null hIcon.
        if (it != iconCache.end() && it->second.ownedIcon) {
            it->second.missingStrikes = 0;
            return it->second.ownedIcon;
        }
        // Do not store exe fallback in iconCache so a valid rawIcon appearing later wins immediately.
        return getExeFallbackIcon(exePath);
    }

    bool enumerateToolbar(HWND toolbar, bool isOverflow,
                          HDC memDc, std::vector<uint8_t>& hashScratch,
                          std::vector<TrayIconItem>& out,
                          std::unordered_set<TrayIconKey, TrayIconKeyHash>& seenKeys) {
        if (!toolbar || !IsWindow(toolbar)) return false;

        DWORD pid = 0;
        GetWindowThreadProcessId(toolbar, &pid);
        if (pid == 0) return false;

        HANDLE hProc = OpenProcess(PROCESS_VM_READ | PROCESS_VM_OPERATION, FALSE, pid);
        if (!hProc) return false;

        LRESULT btnCount = SendMessageW(toolbar, TB_BUTTONCOUNT, 0, 0);
        if (btnCount == 0) {
            CloseHandle(hProc);
            return true;
        }
        if (btnCount < 0 || btnCount > 128) {
            CloseHandle(hProc);
            return false;
        }

        const size_t kRemoteBufSize = 1024;
        void* remoteBuf = VirtualAllocEx(hProc, nullptr, kRemoteBufSize,
                                         MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!remoteBuf) {
            CloseHandle(hProc);
            return false;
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
            HICON icon = cacheOrCopyIcon(iconHwnd, td.uID, rawIcon, toolbar, tb.iBitmap,
                                         exePath, memDc, hashScratch);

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
        return true;
    }
};

TrayService::TrayService() : impl_(std::make_unique<Impl>()) {}

TrayService::~TrayService() {
    shutdown();
}

std::vector<TrayIconItem> TrayService::enumerate() {
    std::vector<TrayIconItem> out;
    std::unordered_set<TrayIconKey, TrayIconKeyHash> seenKeys;

    HWND mainTb = findMainTrayToolbar();
    HWND overflowTb = findOverflowTrayToolbar();

    DWORD explorerPid = 0;
    if (mainTb) GetWindowThreadProcessId(mainTb, &explorerPid);
    else if (overflowTb) GetWindowThreadProcessId(overflowTb, &explorerPid);

    if (explorerPid != 0 && impl_->lastExplorerPid != 0 && explorerPid != impl_->lastExplorerPid) {
        impl_->clear();
    }
    if (explorerPid != 0) {
        impl_->lastExplorerPid = explorerPid;
    }

    HDC memDc = CreateCompatibleDC(nullptr);
    std::vector<uint8_t> hashScratch;

    const bool mainOk = mainTb
        ? impl_->enumerateToolbar(mainTb, false, memDc, hashScratch, out, seenKeys)
        : false;
    const bool overflowOk = overflowTb
        ? impl_->enumerateToolbar(overflowTb, true, memDc, hashScratch, out, seenKeys)
        : false;

    if (memDc) DeleteDC(memDc);

    const bool fullScanOk = (!mainTb || mainOk) && (!overflowTb || overflowOk) && (mainOk || overflowOk);

    // Prune cached icons for destroyed windows immediately, and remove deleted icons
    // after 3 consecutive complete scans so NIM_DELETE/re-ADD never leaks or flickers.
    for (auto it = impl_->iconCache.begin(); it != impl_->iconCache.end(); ) {
        if (!IsWindow(it->first.hwnd)) {
            if (it->second.ownedIcon) DestroyIcon(it->second.ownedIcon);
            it = impl_->iconCache.erase(it);
        } else if (fullScanOk && seenKeys.find(it->first) == seenKeys.end()) {
            it->second.missingStrikes++;
            if (it->second.missingStrikes >= 3) {
                if (it->second.ownedIcon) DestroyIcon(it->second.ownedIcon);
                it = impl_->iconCache.erase(it);
            } else {
                ++it;
            }
        } else {
            it->second.missingStrikes = 0;
            ++it;
        }
    }

    std::vector<SnapshotEntry> nextSnapshot;
    nextSnapshot.reserve(out.size());
    for (const auto& item : out) {
        nextSnapshot.push_back(SnapshotEntry{
            item.hwnd, item.uid, item.callbackMsg, item.icon, item.overflow, item.tooltip
        });
    }
    impl_->lastChanged = (nextSnapshot != impl_->lastSnapshot);
    impl_->lastSnapshot = std::move(nextSnapshot);

    return out;
}

bool TrayService::lastEnumerateChanged() const noexcept {
    return impl_ ? impl_->lastChanged : false;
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

void TrayService::setHookIconReader(HookIconReader reader) {
    if (impl_) {
        impl_->hookIconReader = std::move(reader);
    }
}

void TrayService::shutdown() {
    if (impl_) {
        impl_->clear();
    }
}

} // namespace winlite

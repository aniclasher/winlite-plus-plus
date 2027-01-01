#include "platform/wm.hpp"

#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#ifndef DWMWA_EXTENDED_FRAME_BOUNDS
#define DWMWA_EXTENDED_FRAME_BOUNDS 9
#endif

#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif

#ifndef DWM_CLOAKED_APP
#define DWM_CLOAKED_APP 0x00000001
#endif

#ifndef DWM_CLOAKED_SHELL
#define DWM_CLOAKED_SHELL 0x00000002
#endif

#ifndef DWM_CLOAKED_INHERITED
#define DWM_CLOAKED_INHERITED 0x00000004
#endif

#ifndef EVENT_OBJECT_CLOAKED
#define EVENT_OBJECT_CLOAKED 0x8017
#endif

#ifndef EVENT_OBJECT_UNCLOAKED
#define EVENT_OBJECT_UNCLOAKED 0x8018
#endif

namespace winlite {

namespace {

constexpr UINT kSettleDelayMs = 150;
constexpr UINT kDebounceDelayMs = 40;
constexpr UINT kMinMaxTimeoutMs = 50;

std::atomic<WmService*> g_activeWm{nullptr};

bool isNullGuid(const GUID& g) {
    static constexpr GUID kZero{};
    return std::memcmp(&g, &kZero, sizeof(GUID)) == 0;
}

bool guidEquals(const GUID& a, const GUID& b) {
    return std::memcmp(&a, &b, sizeof(GUID)) == 0;
}

struct DesktopMonitorKey {
    GUID desktopId{};
    HMONITOR monitor = nullptr;

    bool operator==(const DesktopMonitorKey& other) const {
        return guidEquals(desktopId, other.desktopId) && monitor == other.monitor;
    }
};

struct DesktopMonitorKeyHash {
    size_t operator()(const DesktopMonitorKey& k) const {
        uint64_t a = 0, b = 0;
        std::memcpy(&a, &k.desktopId, sizeof(uint64_t));
        std::memcpy(&b, reinterpret_cast<const char*>(&k.desktopId) + sizeof(uint64_t), sizeof(uint64_t));
        size_t h = std::hash<uint64_t>{}(a);
        h ^= std::hash<uint64_t>{}(b) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        h ^= std::hash<uintptr_t>{}(reinterpret_cast<uintptr_t>(k.monitor)) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        return h;
    }
};

std::wstring toLowerCopy(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return s;
}

WmConfig normalizeConfig(WmConfig cfg) {
    cfg.innerGapPx = std::clamp(cfg.innerGapPx, 0, 128);
    cfg.outerGapPx = std::clamp(cfg.outerGapPx, 0, 128);
    cfg.masterRatio = std::clamp(cfg.masterRatio, 0.25f, 0.80f);
    cfg.fullscreenTolPx = std::clamp(cfg.fullscreenTolPx, 0, 16);
    for (auto& c : cfg.excludeClasses) c = toLowerCopy(std::move(c));
    for (auto& e : cfg.excludeExes) e = toLowerCopy(std::move(e));
    return cfg;
}

int rectWidth(const RECT& r) { return static_cast<int>(r.right - r.left); }
int rectHeight(const RECT& r) { return static_cast<int>(r.bottom - r.top); }

bool isValidRect(const RECT& r) {
    return r.right > r.left && r.bottom > r.top;
}

bool rectCovers(const RECT& r, const RECT& target, int tolPx) {
    return r.left   <= target.left   + tolPx &&
           r.top    <= target.top    + tolPx &&
           r.right  >= target.right  - tolPx &&
           r.bottom >= target.bottom - tolPx;
}

bool rectApproxEqual(const RECT& a, const RECT& b, int tolPx) {
    return std::abs(a.left - b.left)     <= tolPx &&
           std::abs(a.top - b.top)       <= tolPx &&
           std::abs(a.right - b.right)   <= tolPx &&
           std::abs(a.bottom - b.bottom) <= tolPx;
}

bool ptInRectInclusive(const RECT& r, POINT pt) {
    return pt.x >= r.left && pt.x <= r.right && pt.y >= r.top && pt.y <= r.bottom;
}

POINT rectCenter(const RECT& r) {
    return POINT{ r.left + (r.right - r.left) / 2, r.top + (r.bottom - r.top) / 2 };
}

DWORD getDwmCloaked(HWND hwnd) {
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
        return cloaked;
    }
    return 0;
}

bool getWindowVisibleBounds(HWND hwnd, RECT& outExt, RECT& outWr) {
    if (!GetWindowRect(hwnd, &outWr)) return false;
    HRESULT hr = DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &outExt, sizeof(outExt));
    if (FAILED(hr) || !isValidRect(outExt)) {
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
    outClient = RECT{ tl.x, tl.y, br.x, br.y };
    return true;
}

std::wstring getWindowClassLower(HWND hwnd) {
    wchar_t cls[192] = {};
    int len = GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls) - 1));
    if (len <= 0) return {};
    return toLowerCopy(std::wstring(cls, len));
}

std::wstring getProcessBasenameLower(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) return {};

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};

    wchar_t path[MAX_PATH * 2] = {};
    DWORD size = static_cast<DWORD>(std::size(path));
    std::wstring base;
    if (QueryFullProcessImageNameW(proc, 0, path, &size) && size > 0) {
        std::wstring full(path, size);
        size_t slash = full.find_last_of(L"\\/");
        base = (slash != std::wstring::npos) ? full.substr(slash + 1) : full;
        base = toLowerCopy(std::move(base));
    }
    CloseHandle(proc);
    return base;
}

bool isShellHostExeLower(const std::wstring& exeLower) {
    return exeLower == L"explorer.exe" ||
           exeLower == L"startmenuexperiencehost.exe" ||
           exeLower == L"searchhost.exe" ||
           exeLower == L"searchapp.exe" ||
           exeLower == L"shellexperiencehost.exe" ||
           exeLower == L"textinputhost.exe" ||
           exeLower == L"lockapp.exe";
}

bool isIgnoredShellClassLower(const std::wstring& s) {
    if (s.empty()) return true;
    return s == L"progman" ||
           s == L"workerw" ||
           s == L"shell_traywnd" ||
           s == L"shell_secondarytraywnd" ||
           s == L"applicationframeinputsinkwindow" ||
           s == L"multitaskingviewframe" ||
           s == L"foregroundstaging" ||
           s == L"xamlexplorerhostislandwindow" ||
           s == L"dv2controlhost" ||
           s == L"tasklistthumbnailwnd" ||
           s == L"edgeuiinputtopwndclass" ||
           s == L"edgeuiinputwndclass" ||
           s == L"nativehwndhost" ||
           s == L"shell_charmwindow" ||
           s == L"ime" ||
           s == L"msctfime ui";
}

bool isIgnoredFullscreenWindow(HWND hwnd, const std::wstring& clsLower) {
    if (isIgnoredShellClassLower(clsLower)) return true;

    // Do not blindly ignore Windows.UI.Core.CoreWindow — UWP fullscreen apps/video players use it.
    // Ignore CoreWindows owned by Windows shell hosts, or where the process cannot be queried
    // (protected/elevated shell hosts like LockApp/TextInputHost).
    if (clsLower == L"windows.ui.core.corewindow") {
        std::wstring exe = getProcessBasenameLower(hwnd);
        if (exe.empty() || isShellHostExeLower(exe)) return true;
    }
    return false;
}

bool isUserExcluded(const std::wstring& clsLower,
                    const std::wstring& exeLower,
                    const WmConfig& cfg) {
    for (const auto& ec : cfg.excludeClasses) {
        if (!ec.empty() && clsLower == ec) return true;
    }
    if (!exeLower.empty()) {
        std::wstring exeNoExt = exeLower;
        if (exeNoExt.size() > 4 && exeNoExt.compare(exeNoExt.size() - 4, 4, L".exe") == 0) {
            exeNoExt.erase(exeNoExt.size() - 4);
        }
        for (const auto& ee : cfg.excludeExes) {
            if (ee.empty()) continue;
            if (exeLower == ee || exeNoExt == ee) return true;
        }
    }
    return false;
}

bool isStandardMaximizedWindow(HWND hwnd, const RECT& wr, const RECT& mr, const RECT& work, bool clientCovers) {
    if (!IsZoomed(hwnd)) return false;

    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    // Check WS_CAPTION strictly (WS_BORDER | WS_DLGFRAME) so bare WS_BORDER borderless
    // popup apps/visual novels are never misclassified as framed desktop windows.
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

    if (isOverlappedFramed && hasMaximizeOverhang) return true;
    if (hasCaption && !clientCovers) return true;

    // When rcWork == rcMonitor (e.g., taskbar hidden and AppBar not yet active),
    // a zoomed overlapped window (even with custom caption/WM_NCCALCSIZE) is
    // maximized, not fullscreen.
    const bool workDiffers = work.left   > mr.left   + 1 ||
                             work.top    > mr.top    + 1 ||
                             work.right  < mr.right  - 1 ||
                             work.bottom < mr.bottom - 1;
    if (!workDiffers && isOverlappedFramed) return true;

    return false;
}

bool detectWindowFullscreen(HWND hwnd,
                            DWORD ownPid,
                            int tolPx,
                            const std::function<bool(HWND)>& isFullscreenOverride,
                            HMONITOR& outMon,
                            MONITORINFO& outMi,
                            RECT& outWr,
                            RECT& outExt) {
    outMon = nullptr;
    outMi = {};
    outWr = {};
    outExt = {};

    if (!hwnd || !IsWindow(hwnd)) return false;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ownPid) return false;

    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;

    if (getDwmCloaked(hwnd) != 0) return false;

    std::wstring clsLower = getWindowClassLower(hwnd);
    if (isIgnoredFullscreenWindow(hwnd, clsLower)) return false;

    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const bool isAppWindow = (exStyle & WS_EX_APPWINDOW) != 0;
    const bool isOverlayExStyle =
        ((exStyle & WS_EX_NOACTIVATE) != 0) ||
        ((exStyle & WS_EX_TRANSPARENT) != 0) ||
        (((exStyle & WS_EX_TOOLWINDOW) != 0) && !isAppWindow);

    outMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!outMon) return false;

    outMi.cbSize = sizeof(MONITORINFO);
    if (!GetMonitorInfoW(outMon, &outMi)) return false;

    if (!getWindowVisibleBounds(hwnd, outExt, outWr)) return false;

    if (isFullscreenOverride && isFullscreenOverride(hwnd)) {
        return true;
    }

    // Signal A: OS notification state (exclusive D3D fullscreen / presentation mode)
    // when this window is foreground on that monitor.
    HWND fg = GetForegroundWindow();
    if (fg == hwnd) {
        QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
        if (SUCCEEDED(SHQueryUserNotificationState(&quns))) {
            if (quns == QUNS_RUNNING_D3D_FULL_SCREEN || quns == QUNS_PRESENTATION_MODE) {
                return true;
            }
        }
    }

    // Never let click-through / no-activate / tool overlays latch stickyFullscreen
    // via bounds coverage, which would freeze both tiling and AppBar reservation.
    if (isOverlayExStyle) return false;

    // Signal B: Window visible bounds cover rcMonitor within tolerance and it is NOT
    // a standard overlapped maximized window (matches sysinfo.cpp:303-390).
    const RECT& mr = outMi.rcMonitor;

    RECT client{};
    const bool hasClient = getClientScreenRect(hwnd, client);
    const bool extCovers = rectCovers(outExt, mr, tolPx);
    const bool wrCovers = rectCovers(outWr, mr, tolPx);
    const bool clientCovers = hasClient && rectCovers(client, mr, tolPx);

    if (!extCovers && !(wrCovers && clientCovers)) {
        return false;
    }

    // A standard overlapped maximized window (caption + thickframe, non-popup,
    // with 4-sided maximize overhang or visible title bar) is never fullscreen,
    // even if workDiffers is true while the window's bounds lag behind an AppBar update.
    if (isStandardMaximizedWindow(hwnd, outWr, mr, outMi.rcWork, clientCovers)) {
        return false;
    }

    return true;
}

bool isTileableWindow(HWND hwnd, DWORD ownPid, const WmConfig& cfg, bool& outIsMaximized) {
    outIsMaximized = false;
    if (!hwnd || !IsWindow(hwnd)) return false;
    if (IsHungAppWindow(hwnd)) return false;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ownPid) return false;

    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;
    if (getDwmCloaked(hwnd) != 0) return false;

    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);

    if ((style & WS_CHILD) != 0) return false;
    if ((style & WS_THICKFRAME) == 0) return false;
    if ((exStyle & WS_EX_NOACTIVATE) != 0) return false;

    const bool isAppWindow = (exStyle & WS_EX_APPWINDOW) != 0;
    if (((exStyle & WS_EX_TOOLWINDOW) != 0) && !isAppWindow) return false;
    if ((GetWindow(hwnd, GW_OWNER) != nullptr) && !isAppWindow) return false;

    if (GetWindowTextLengthW(hwnd) <= 0) return false;

    std::wstring clsLower = getWindowClassLower(hwnd);
    if (isIgnoredShellClassLower(clsLower)) return false;

    // Exclude raw CoreWindow when hosted by shell or non-standalone; standalone UWP windows
    // are typically hosted inside ApplicationFrameWindow.
    if (clsLower == L"windows.ui.core.corewindow") {
        std::wstring exe = getProcessBasenameLower(hwnd);
        if (exe.empty() || isShellHostExeLower(exe)) return false;
    }

    if (!cfg.excludeClasses.empty() || !cfg.excludeExes.empty()) {
        std::wstring exeLower = cfg.excludeExes.empty() ? std::wstring{} : getProcessBasenameLower(hwnd);
        if (isUserExcluded(clsLower, exeLower, cfg)) return false;
    }

    outIsMaximized = (IsZoomed(hwnd) != FALSE);
    return true;
}

struct DwmInsets {
    LONG left = 0;
    LONG top = 0;
    LONG right = 0;
    LONG bottom = 0;
};

DwmInsets getDwmInsets(HWND hwnd) {
    RECT wr{}, ext{};
    if (!getWindowVisibleBounds(hwnd, ext, wr)) return {};

    DwmInsets ins;
    ins.left = ext.left - wr.left;
    ins.top = ext.top - wr.top;
    ins.right = wr.right - ext.right;
    ins.bottom = wr.bottom - ext.bottom;

    // Guard against bogus/extreme insets from misbehaving windows.
    auto sane = [](LONG v) { return v >= -8 && v <= 64; };
    if (!sane(ins.left)) ins.left = 0;
    if (!sane(ins.top)) ins.top = 0;
    if (!sane(ins.right)) ins.right = 0;
    if (!sane(ins.bottom)) ins.bottom = 0;
    return ins;
}

RECT adjustForDwmMargins(const RECT& desiredVisible, const DwmInsets& ins) {
    return RECT{
        desiredVisible.left   - ins.left,
        desiredVisible.top    - ins.top,
        desiredVisible.right  + ins.right,
        desiredVisible.bottom + ins.bottom
    };
}

bool clampToMinMaxInfo(HWND hwnd,
                       const MONITORINFO& mi,
                       const RECT& usable,
                       const DwmInsets& ins,
                       RECT& inOutTarget) {
    if (IsHungAppWindow(hwnd)) return false;

    MINMAXINFO mmi{};
    mmi.ptMaxSize = POINT{ rectWidth(mi.rcMonitor), rectHeight(mi.rcMonitor) };
    mmi.ptMaxPosition = POINT{ 0, 0 };
    mmi.ptMinTrackSize = POINT{ GetSystemMetrics(SM_CXMINTRACK), GetSystemMetrics(SM_CYMINTRACK) };
    mmi.ptMaxTrackSize = POINT{ GetSystemMetrics(SM_CXMAXTRACK), GetSystemMetrics(SM_CYMAXTRACK) };

    DWORD_PTR result = 0;
    LRESULT ok = SendMessageTimeoutW(
        hwnd,
        WM_GETMINMAXINFO,
        0,
        reinterpret_cast<LPARAM>(&mmi),
        SMTO_ABORTIFHUNG | SMTO_NORMAL,
        kMinMaxTimeoutMs,
        &result);
    if (!ok) {
        const DWORD err = GetLastError();
        // If UIPI blocked the query (elevated window) or the window is hung, skip it.
        // On a transient timeout for a responsive app, fall back to default SM_C*MINTRACK.
        if (err != ERROR_TIMEOUT || IsHungAppWindow(hwnd)) {
            return false;
        }
    }

    int targetW = rectWidth(inOutTarget);
    int targetH = rectHeight(inOutTarget);
    if (targetW <= 0 || targetH <= 0) return false;

    // Keep the *visible* frame strictly inside `usable` so a window's minimum width
    // can never shove it left under the Bar (previously allowed usable.left - 16).
    const LONG minLeft = usable.left - ins.left;
    const LONG maxRight = usable.right + ins.right;
    const LONG minTop = usable.top - ins.top;
    const LONG maxBottom = usable.bottom + ins.bottom;
    const int availW = static_cast<int>(maxRight - minLeft);
    const int availH = static_cast<int>(maxBottom - minTop);

    int minW = (mmi.ptMinTrackSize.x > 0 && mmi.ptMinTrackSize.x < 10000)
                   ? static_cast<int>(mmi.ptMinTrackSize.x)
                   : 0;
    int minH = (mmi.ptMinTrackSize.y > 0 && mmi.ptMinTrackSize.y < 10000)
                   ? static_cast<int>(mmi.ptMinTrackSize.y)
                   : 0;
    int maxW = (mmi.ptMaxTrackSize.x > 0 && mmi.ptMaxTrackSize.x < 20000)
                   ? static_cast<int>(mmi.ptMaxTrackSize.x)
                   : 0;
    int maxH = (mmi.ptMaxTrackSize.y > 0 && mmi.ptMaxTrackSize.y < 20000)
                   ? static_cast<int>(mmi.ptMaxTrackSize.y)
                   : 0;

    // Skip if minimum size cannot fit within the monitor's usable area without overlapping the Bar/frame.
    if (minW > availW || minH > availH) {
        return false;
    }

    if (minW > 0 && targetW < minW) {
        targetW = minW;
        if (inOutTarget.left + targetW > maxRight) {
            inOutTarget.left = std::max(minLeft, maxRight - targetW);
        }
        if (inOutTarget.left < minLeft) {
            inOutTarget.left = minLeft;
        }
    }
    if (minH > 0 && targetH < minH) {
        targetH = minH;
        if (inOutTarget.top + targetH > maxBottom) {
            inOutTarget.top = std::max(minTop, maxBottom - targetH);
        }
        if (inOutTarget.top < minTop) {
            inOutTarget.top = minTop;
        }
    }

    if (maxW > 0 && targetW > maxW) targetW = maxW;
    if (maxH > 0 && targetH > maxH) targetH = maxH;

    inOutTarget.right = inOutTarget.left + targetW;
    inOutTarget.bottom = inOutTarget.top + targetH;
    return isValidRect(inOutTarget);
}

void computeMasterStack(const RECT& usable,
                        size_t count,
                        float masterRatio,
                        int innerGap,
                        std::vector<RECT>& outRects) {
    outRects.clear();
    if (count == 0 || !isValidRect(usable)) return;
    outRects.resize(count);

    if (count == 1) {
        outRects[0] = usable;
        return;
    }

    const int totalW = rectWidth(usable);
    const int totalH = rectHeight(usable);
    const int minPane = std::min(120, totalW / 4);
    const int availW = std::max(0, totalW - innerGap);
    int masterW = static_cast<int>(std::lround(availW * masterRatio));
    masterW = std::clamp(masterW, minPane, std::max(minPane, availW - minPane));

    outRects[0] = RECT{ usable.left, usable.top, usable.left + masterW, usable.bottom };

    const int stackLeft = usable.left + masterW + innerGap;
    const int stackRight = usable.right;
    const size_t stackCount = count - 1;
    const int availH = std::max(static_cast<int>(stackCount), totalH - innerGap * static_cast<int>(stackCount - 1));
    const int baseH = availH / static_cast<int>(stackCount);

    int y = usable.top;
    for (size_t i = 0; i < stackCount; ++i) {
        const bool isLast = (i + 1 == stackCount);
        const int bottom = isLast ? usable.bottom : (y + baseH);
        outRects[i + 1] = RECT{ stackLeft, y, stackRight, std::max(y + 1, bottom) };
        y = bottom + innerGap;
    }
}

void computeDwindleRec(const RECT& area,
                       size_t startIdx,
                       size_t count,
                       float rootRatio,
                       int innerGap,
                       int depth,
                       std::vector<RECT>& outRects) {
    if (count == 0) return;
    if (count == 1) {
        outRects[startIdx] = area;
        return;
    }

    const int w = rectWidth(area);
    const int h = rectHeight(area);
    const float ratio = (depth == 0) ? rootRatio : 0.5f;

    if (w >= h) {
        const int avail = std::max(2, w - innerGap);
        int firstW = static_cast<int>(std::lround(avail * ratio));
        firstW = std::clamp(firstW, 1, avail - 1);

        RECT first{ area.left, area.top, area.left + firstW, area.bottom };
        RECT rest{ first.right + innerGap, area.top, area.right, area.bottom };
        if (rest.left >= rest.right) {
            first = area;
            rest = area;
        }
        outRects[startIdx] = first;
        computeDwindleRec(rest, startIdx + 1, count - 1, rootRatio, innerGap, depth + 1, outRects);
    } else {
        const int avail = std::max(2, h - innerGap);
        int firstH = static_cast<int>(std::lround(avail * ratio));
        firstH = std::clamp(firstH, 1, avail - 1);

        RECT first{ area.left, area.top, area.right, area.top + firstH };
        RECT rest{ area.left, first.bottom + innerGap, area.right, area.bottom };
        if (rest.top >= rest.bottom) {
            first = area;
            rest = area;
        }
        outRects[startIdx] = first;
        computeDwindleRec(rest, startIdx + 1, count - 1, rootRatio, innerGap, depth + 1, outRects);
    }
}

void computeLayoutRects(WmLayout layout,
                        const RECT& usable,
                        size_t count,
                        float masterRatio,
                        int innerGap,
                        std::vector<RECT>& outRects) {
    if (layout == WmLayout::Dwindle) {
        outRects.assign(count, RECT{});
        if (count > 0 && isValidRect(usable)) {
            computeDwindleRec(usable, 0, count, masterRatio, innerGap, 0, outRects);
        }
    } else {
        computeMasterStack(usable, count, masterRatio, innerGap, outRects);
    }
}

struct EnumWindowsCtx {
    std::vector<HWND> hwnds;
};

BOOL CALLBACK collectTopLevelWindowsProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumWindowsCtx*>(lParam);
    if (hwnd) ctx->hwnds.push_back(hwnd);
    return TRUE;
}

std::vector<HWND> enumerateTopLevelWindows() {
    EnumWindowsCtx ctx;
    ctx.hwnds.reserve(128);
    EnumWindows(collectTopLevelWindowsProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.hwnds;
}

struct TrackedWindow {
    HWND hwnd = nullptr;
    GUID desktopId{};
    bool hasDesktopId = false;
    HMONITOR monitor = nullptr;
    WmWindowState state = WmWindowState::Ignored;
    bool stickyFullscreen = false;
    bool hasSavedFullscreenRect = false;
    RECT savedFullscreenRect{};
    bool hasSavedPlacement = false;
    WINDOWPLACEMENT savedPlacement{};
    bool hasLastTiledVisibleRect = false;
    RECT lastTiledVisibleRect{};
    bool isDragging = false;
    ULONGLONG lastSeenTick = 0;
};

struct PlacementOp {
    HWND hwnd = nullptr;
    RECT target{};
    RECT visibleTarget{};
};

} // namespace

struct WmService::Impl {
    mutable std::mutex mutex_;

    HWND msgHwnd_ = nullptr;
    UINT timerId_ = 0;
    DWORD ownPid_ = 0;
    bool initialized_ = false;

    WmConfig cfg_{};
    WmCallbacks cbs_{};
    WmStatus status_{};

    GUID activeDesktopId_{};
    bool hasActiveDesktopId_ = false;

    std::unordered_map<HWND, TrackedWindow> tracked_;
    std::unordered_map<DesktopMonitorKey, std::vector<HWND>, DesktopMonitorKeyHash> tileOrders_;

    ULONGLONG settleDeadlineMs_ = 0;
    ULONGLONG debounceDeadlineMs_ = 0;
    bool pendingRetile_ = false;

    std::vector<HWINEVENTHOOK> hooks_;

    static void CALLBACK winEventProc(HWINEVENTHOOK hook,
                                      DWORD event,
                                      HWND hwnd,
                                      LONG idObject,
                                      LONG idChild,
                                      DWORD eventThread,
                                      DWORD eventTime) {
        if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) return;
        WmService* self = g_activeWm.load(std::memory_order_acquire);
        if (!self || !self->impl_) return;
        self->impl_->handleWinEvent(event, hwnd);
    }

    void registerHooks() {
        unhookAll();
        constexpr DWORD kFlags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
        const std::pair<DWORD, DWORD> ranges[] = {
            { EVENT_SYSTEM_FOREGROUND,    EVENT_SYSTEM_FOREGROUND },
            { EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND },
            { EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND },
            { EVENT_OBJECT_DESTROY,       EVENT_OBJECT_HIDE },       // DESTROY, SHOW, HIDE
            { EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE },
            { EVENT_OBJECT_CLOAKED,       EVENT_OBJECT_UNCLOAKED },
        };
        for (const auto& r : ranges) {
            HWINEVENTHOOK h = SetWinEventHook(r.first, r.second, nullptr, winEventProc, 0, 0, kFlags);
            if (h) hooks_.push_back(h);
        }
    }

    void unhookAll() {
        for (HWINEVENTHOOK h : hooks_) {
            if (h) UnhookWinEvent(h);
        }
        hooks_.clear();
    }

    void setTimerOnHwnd(HWND msgHwnd, UINT timerId, UINT ms) {
        if (!msgHwnd || timerId == 0) return;
        SetTimer(msgHwnd, timerId, std::max<UINT>(1, ms), nullptr);
    }

    void killTimerOnHwnd(HWND msgHwnd, UINT timerId) {
        if (!msgHwnd || timerId == 0) return;
        KillTimer(msgHwnd, timerId);
    }

    void scheduleSettle(UINT delayMs = kSettleDelayMs) {
        HWND msgHwnd = nullptr;
        UINT timerId = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!initialized_) return;
            const ULONGLONG now = GetTickCount64();
            settleDeadlineMs_ = now + delayMs;
            debounceDeadlineMs_ = 0;
            pendingRetile_ = true;
            msgHwnd = msgHwnd_;
            timerId = timerId_;
        }
        setTimerOnHwnd(msgHwnd, timerId, delayMs);
    }

    void scheduleDebounce(UINT delayMs = kDebounceDelayMs) {
        HWND msgHwnd = nullptr;
        UINT timerId = 0;
        bool shouldArm = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!initialized_) return;
            const ULONGLONG now = GetTickCount64();
            pendingRetile_ = true;
            // Never let a short debounce overwrite/shorten an active 150ms settle timer.
            if (settleDeadlineMs_ > now) {
                return;
            }
            debounceDeadlineMs_ = now + delayMs;
            msgHwnd = msgHwnd_;
            timerId = timerId_;
            shouldArm = true;
        }
        if (shouldArm) setTimerOnHwnd(msgHwnd, timerId, delayMs);
    }

    GUID queryCurrentDesktopId(const WmCallbacks& cbs) const {
        if (cbs.getCurrentDesktopId) {
            return cbs.getCurrentDesktopId();
        }
        return GUID{};
    }

    bool queryWindowDesktopId(const WmCallbacks& cbs, HWND hwnd, const GUID& fallbackDesktopId, GUID& outId) const {
        if (cbs.getWindowDesktopId) {
            GUID id{};
            if (cbs.getWindowDesktopId(hwnd, id) && !isNullGuid(id)) {
                outId = id;
                return true;
            }
        }
        if (!isNullGuid(fallbackDesktopId)) {
            outId = fallbackDesktopId;
            return true;
        }
        outId = GUID{};
        return false;
    }

    bool desktopHasFullscreenLocked(const GUID& desktopId) const {
        const bool matchNull = isNullGuid(desktopId);
        for (const auto& [hwnd, tw] : tracked_) {
            (void)hwnd;
            if (tw.state != WmWindowState::Fullscreen && !tw.stickyFullscreen) continue;
            if (matchNull) {
                if (!hasActiveDesktopId_ || !tw.hasDesktopId || guidEquals(tw.desktopId, activeDesktopId_)) {
                    return true;
                }
            } else if (tw.hasDesktopId && guidEquals(tw.desktopId, desktopId)) {
                return true;
            }
        }
        return false;
    }

    void updateStatusAndMaybeNotify(int managedCountOverride = -1) {
        WmStatus snapshot{};
        std::function<void(const WmStatus&)> onStatus;
        bool changed = false;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            const int prevManaged = status_.managedCount;
            const bool prevEnabled = status_.enabled;
            const WmLayout prevLayout = status_.layout;
            const bool prevFs = status_.activeDesktopHasFullscreen;

            int managedCount = managedCountOverride;
            if (managedCount < 0) {
                managedCount = 0;
                for (const auto& [hwnd, tw] : tracked_) {
                    (void)hwnd;
                    if (tw.state == WmWindowState::Managed) {
                        if (!hasActiveDesktopId_ || !tw.hasDesktopId || guidEquals(tw.desktopId, activeDesktopId_)) {
                            ++managedCount;
                        }
                    }
                }
            }

            status_.enabled = cfg_.enabled;
            status_.layout = cfg_.layout;
            status_.managedCount = managedCount;
            status_.activeDesktopHasFullscreen = desktopHasFullscreenLocked(activeDesktopId_);

            changed = (prevEnabled != status_.enabled) ||
                      (prevLayout != status_.layout) ||
                      (prevManaged != status_.managedCount) ||
                      (prevFs != status_.activeDesktopHasFullscreen);

            snapshot = status_;
            onStatus = cbs_.onStatusChanged;
        }

        if (changed && onStatus) {
            onStatus(snapshot);
        }
    }

    void snapshotFullscreenOnDesktop(const GUID& desktopId, bool isOutgoingSwitch) {
        WmConfig cfg;
        WmCallbacks cbs;
        DWORD ownPid = 0;
        GUID activeId{};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            cfg = cfg_;
            cbs = cbs_;
            ownPid = ownPid_;
            activeId = activeDesktopId_;
        }

        const GUID targetDesktop = !isNullGuid(desktopId) ? desktopId : activeId;
        const std::vector<HWND> hwnds = enumerateTopLevelWindows();
        const ULONGLONG now = GetTickCount64();

        struct FsHit {
            HWND hwnd = nullptr;
            GUID desktopId{};
            bool hasDesktopId = false;
            HMONITOR mon = nullptr;
            RECT wr{};
            bool coversMonitor = false;
        };
        std::vector<FsHit> hits;

        for (HWND hwnd : hwnds) {
            HMONITOR mon = nullptr;
            MONITORINFO mi{};
            RECT wr{}, ext{};
            if (!detectWindowFullscreen(hwnd, ownPid, cfg.fullscreenTolPx,
                                        cbs.isFullscreenOverride, mon, mi, wr, ext)) {
                continue;
            }

            GUID winDesk{};
            bool hasDesk = queryWindowDesktopId(cbs, hwnd, targetDesktop, winDesk);
            if (isOutgoingSwitch && !isNullGuid(targetDesktop) && hasDesk && !guidEquals(winDesk, targetDesktop)) {
                // Belongs to another desktop; leave it to that desktop's state.
                continue;
            }
            if (!hasDesk && !isNullGuid(targetDesktop)) {
                winDesk = targetDesktop;
                hasDesk = true;
            }

            const bool covers = rectCovers(wr, mi.rcMonitor, cfg.fullscreenTolPx) ||
                                rectCovers(ext, mi.rcMonitor, cfg.fullscreenTolPx);
            hits.push_back(FsHit{ hwnd, winDesk, hasDesk, mon, wr, covers });
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& hit : hits) {
                auto& tw = tracked_[hit.hwnd];
                tw.hwnd = hit.hwnd;
                tw.monitor = hit.mon;
                if (hit.hasDesktopId) {
                    tw.desktopId = hit.desktopId;
                    tw.hasDesktopId = true;
                }
                tw.state = WmWindowState::Fullscreen;
                tw.stickyFullscreen = true;
                tw.hasLastTiledVisibleRect = false;
                tw.lastTiledVisibleRect = {};
                if (hit.coversMonitor || !tw.hasSavedFullscreenRect) {
                    tw.savedFullscreenRect = hit.wr;
                    tw.hasSavedFullscreenRect = true;
                }
                tw.lastSeenTick = now;
            }
        }
    }

    void removeFromTileOrdersLocked(HWND hwnd) {
        for (auto it = tileOrders_.begin(); it != tileOrders_.end(); ) {
            auto& vec = it->second;
            vec.erase(std::remove(vec.begin(), vec.end(), hwnd), vec.end());
            if (vec.empty()) it = tileOrders_.erase(it);
            else ++it;
        }
    }

    void pruneDeadWindowsLocked() {
        for (auto it = tracked_.begin(); it != tracked_.end(); ) {
            if (!IsWindow(it->first)) {
                removeFromTileOrdersLocked(it->first);
                it = tracked_.erase(it);
            } else {
                ++it;
            }
        }
    }

    void runPostSettleGuard() {
        struct GuardCandidate {
            HWND hwnd = nullptr;
            RECT savedRect{};
            bool hasSavedRect = false;
        };

        WmConfig cfg;
        WmCallbacks cbs;
        DWORD ownPid = 0;
        GUID curDesk{};
        std::vector<GuardCandidate> candidates;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            cfg = cfg_;
            cbs = cbs_;
            ownPid = ownPid_;
            curDesk = activeDesktopId_;
            for (const auto& [hwnd, tw] : tracked_) {
                if (!tw.stickyFullscreen) continue;
                if (!isNullGuid(curDesk) && tw.hasDesktopId && !guidEquals(tw.desktopId, curDesk)) {
                    continue;
                }
                candidates.push_back(GuardCandidate{
                    hwnd,
                    tw.savedFullscreenRect,
                    tw.hasSavedFullscreenRect
                });
            }
        }

        // Process outside lock.
        std::vector<HWND> toRemove;
        std::vector<HWND> toMinimize;
        std::vector<std::pair<HWND, RECT>> toUpdateSavedRect;

        for (const auto& c : candidates) {
            if (!IsWindow(c.hwnd)) {
                toRemove.push_back(c.hwnd);
                continue;
            }
            if (IsIconic(c.hwnd)) {
                toMinimize.push_back(c.hwnd);
                continue;
            }
            // Still cloaked (e.g., DWM_CLOAKED_SHELL): keep sticky untouched.
            if (getDwmCloaked(c.hwnd) != 0) {
                continue;
            }

            HMONITOR mon = nullptr;
            MONITORINFO mi{};
            RECT wr{}, ext{};
            if (detectWindowFullscreen(c.hwnd, ownPid, cfg.fullscreenTolPx,
                                       cbs.isFullscreenOverride, mon, mi, wr, ext)) {
                // Already fullscreen (including exclusive D3D): never touch it!
                if (rectCovers(wr, mi.rcMonitor, cfg.fullscreenTolPx) ||
                    rectCovers(ext, mi.rcMonitor, cfg.fullscreenTolPx)) {
                    toUpdateSavedRect.emplace_back(c.hwnd, wr);
                }
                continue;
            }

            // Window is uncloaked on the active desktop, not minimized, and drifted off rcMonitor.
            // Only restore savedFullscreenRect when drift looks like AppBar/work-area clamping or
            // shell-switch shift — never yank back a window that intentionally exited fullscreen.
            if (!c.hasSavedRect || IsHungAppWindow(c.hwnd)) continue;

            mon = MonitorFromWindow(c.hwnd, MONITOR_DEFAULTTONEAREST);
            mi.cbSize = sizeof(MONITORINFO);
            if (!mon || !GetMonitorInfoW(mon, &mi)) continue;
            if (!rectCovers(c.savedRect, mi.rcMonitor, cfg.fullscreenTolPx)) continue;

            RECT curWr{}, curExt{};
            if (!getWindowVisibleBounds(c.hwnd, curExt, curWr)) continue;

            RECT work = mi.rcWork;
            if (cbs.getWorkArea) {
                RECT overrideWork = cbs.getWorkArea(mon);
                if (isValidRect(overrideWork)) work = overrideWork;
            }

            const LONG_PTR style = GetWindowLongPtrW(c.hwnd, GWL_STYLE);
            const bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
            const bool isNormalFramed =
                hasCaption && ((style & WS_THICKFRAME) != 0) && ((style & WS_POPUP) == 0);
            // Never yank a normal maximized overlapped window back over the Bar/work area.
            if (isNormalFramed && IsZoomed(c.hwnd)) continue;
            const int workTol = cfg.fullscreenTolPx + 8;
            const bool clampedToWorkArea =
                rectApproxEqual(curExt, work, workTol) ||
                rectApproxEqual(curWr, work, workTol) ||
                rectApproxEqual(curExt, mi.rcWork, workTol) ||
                rectApproxEqual(curWr, mi.rcWork, workTol);
            const bool nearlyFullscreen =
                rectCovers(curExt, mi.rcMonitor, 64) ||
                rectCovers(curWr, mi.rcMonitor, 64);

            if (clampedToWorkArea || (!isNormalFramed && nearlyFullscreen)) {
                SetWindowPos(
                    c.hwnd,
                    nullptr,
                    c.savedRect.left,
                    c.savedRect.top,
                    rectWidth(c.savedRect),
                    rectHeight(c.savedRect),
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }

        if (!toRemove.empty() || !toMinimize.empty() || !toUpdateSavedRect.empty()) {
            std::lock_guard<std::mutex> lock(mutex_);
            for (HWND h : toRemove) {
                removeFromTileOrdersLocked(h);
                tracked_.erase(h);
            }
            for (HWND h : toMinimize) {
                auto it = tracked_.find(h);
                if (it != tracked_.end()) {
                    it->second.stickyFullscreen = false;
                    it->second.state = WmWindowState::Minimized;
                }
            }
            for (const auto& [h, r] : toUpdateSavedRect) {
                auto it = tracked_.find(h);
                if (it != tracked_.end() && it->second.stickyFullscreen) {
                    it->second.savedFullscreenRect = r;
                    it->second.hasSavedFullscreenRect = true;
                }
            }
        }
    }

    bool detectExternalDesktopSwitch() {
        WmCallbacks cbs;
        GUID oldDesk{};
        bool hadOld = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            cbs = cbs_;
            oldDesk = activeDesktopId_;
            hadOld = hasActiveDesktopId_;
        }

        GUID curDesk = queryCurrentDesktopId(cbs);
        if (isNullGuid(curDesk)) return false;

        if (!hadOld) {
            std::lock_guard<std::mutex> lock(mutex_);
            activeDesktopId_ = curDesk;
            hasActiveDesktopId_ = true;
            return false;
        }

        if (!guidEquals(oldDesk, curDesk)) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                activeDesktopId_ = curDesk;
                hasActiveDesktopId_ = true;
            }
            scheduleSettle(kSettleDelayMs);
            updateStatusAndMaybeNotify();
            return true;
        }
        return false;
    }

    void handleWinEvent(DWORD event, HWND hwnd) {
        if (event == EVENT_OBJECT_DESTROY) {
            bool affected = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                auto it = tracked_.find(hwnd);
                if (it != tracked_.end()) {
                    removeFromTileOrdersLocked(hwnd);
                    tracked_.erase(it);
                    affected = true;
                }
            }
            if (affected) {
                updateStatusAndMaybeNotify();
                scheduleDebounce();
            }
            return;
        }

        if (event == EVENT_SYSTEM_MOVESIZESTART) {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = tracked_.find(hwnd);
            if (it != tracked_.end()) {
                it->second.isDragging = true;
            }
            return;
        }

        if (event == EVENT_SYSTEM_MOVESIZEEND) {
            handleMoveSizeEnd(hwnd);
            return;
        }

        if (event == EVENT_SYSTEM_MINIMIZESTART) {
            bool wasFs = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                auto it = tracked_.find(hwnd);
                if (it != tracked_.end()) {
                    wasFs = it->second.stickyFullscreen || it->second.state == WmWindowState::Fullscreen;
                    it->second.stickyFullscreen = false;
                    it->second.state = WmWindowState::Minimized;
                }
            }
            if (wasFs) updateStatusAndMaybeNotify();
            scheduleDebounce();
            return;
        }

        if (event == EVENT_SYSTEM_MINIMIZEEND) {
            scheduleDebounce();
            return;
        }

        if (event == EVENT_OBJECT_CLOAKED) {
            // Do NOT clear stickyFullscreen on DWM_CLOAKED_SHELL (virtual desktop switch)!
            // Only schedule a debounce if tiling is enabled.
            bool enabled = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                enabled = cfg_.enabled;
            }
            if (enabled) scheduleDebounce();
            return;
        }

        if (event == EVENT_OBJECT_UNCLOAKED) {
            // If we're in the middle of a desktop switch, detectExternalDesktopSwitch will
            // kick off the 150ms settle timer and preserve stickyFullscreen.
            const bool switched = detectExternalDesktopSwitch();
            bool shouldDebounce = false;
            if (!switched) {
                std::lock_guard<std::mutex> lock(mutex_);
                shouldDebounce = cfg_.enabled || tracked_.find(hwnd) != tracked_.end();
            }
            if (shouldDebounce) scheduleDebounce();
            return;
        }

        if (event == EVENT_OBJECT_SHOW) {
            bool shouldDebounce = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                shouldDebounce = cfg_.enabled || tracked_.find(hwnd) != tracked_.end();
            }
            if (shouldDebounce) scheduleDebounce();
            return;
        }

        if (event == EVENT_OBJECT_HIDE) {
            bool relevant = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                relevant = cfg_.enabled || tracked_.find(hwnd) != tracked_.end();
            }
            if (relevant) scheduleDebounce();
            return;
        }

        if (event == EVENT_SYSTEM_FOREGROUND) {
            if (!detectExternalDesktopSwitch()) {
                // Fast check for newly entered exclusive D3D / borderless fullscreen.
                WmConfig cfg;
                WmCallbacks cbs;
                DWORD ownPid = 0;
                GUID curDesk{};
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    cfg = cfg_;
                    cbs = cbs_;
                    ownPid = ownPid_;
                    curDesk = activeDesktopId_;
                }
                HMONITOR mon = nullptr;
                MONITORINFO mi{};
                RECT wr{}, ext{};
                if (detectWindowFullscreen(hwnd, ownPid, cfg.fullscreenTolPx,
                                           cbs.isFullscreenOverride, mon, mi, wr, ext)) {
                    GUID winDesk{};
                    const bool hasDesk = queryWindowDesktopId(cbs, hwnd, curDesk, winDesk);
                    const bool covers = rectCovers(wr, mi.rcMonitor, cfg.fullscreenTolPx) ||
                                        rectCovers(ext, mi.rcMonitor, cfg.fullscreenTolPx);
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        auto& tw = tracked_[hwnd];
                        tw.hwnd = hwnd;
                        tw.monitor = mon;
                        if (hasDesk) {
                            tw.desktopId = winDesk;
                            tw.hasDesktopId = true;
                        }
                        tw.state = WmWindowState::Fullscreen;
                        tw.stickyFullscreen = true;
                        tw.hasLastTiledVisibleRect = false;
                        tw.lastTiledVisibleRect = {};
                        if (covers || !tw.hasSavedFullscreenRect) {
                            tw.savedFullscreenRect = wr;
                            tw.hasSavedFullscreenRect = true;
                        }
                        tw.lastSeenTick = GetTickCount64();
                    }
                    updateStatusAndMaybeNotify();
                } else {
                    bool enabled = false;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        enabled = cfg_.enabled;
                    }
                    if (enabled) scheduleDebounce();
                }
            }
            return;
        }

        if (event == EVENT_OBJECT_LOCATIONCHANGE) {
            bool shouldReact = false;
            bool enabled = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                enabled = cfg_.enabled;
                auto it = tracked_.find(hwnd);
                if (it != tracked_.end()) {
                    if (it->second.isDragging) return;
                    shouldReact = enabled || it->second.stickyFullscreen ||
                                  it->second.state == WmWindowState::Fullscreen;
                }
            }
            if (!shouldReact && enabled && hwnd == GetForegroundWindow()) {
                shouldReact = true;
            }
            if (shouldReact) {
                scheduleDebounce();
            }
        }
    }

    void handleMoveSizeEnd(HWND hwnd) {
        bool wasManaged = false;
        bool wasFullscreen = false;
        GUID desktopId{};
        HMONITOR oldMonitor = nullptr;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = tracked_.find(hwnd);
            if (it == tracked_.end()) return;
            it->second.isDragging = false;
            wasManaged = (it->second.state == WmWindowState::Managed) && cfg_.enabled;
            wasFullscreen = it->second.stickyFullscreen || it->second.state == WmWindowState::Fullscreen;
            desktopId = it->second.desktopId;
            oldMonitor = it->second.monitor;
        }

        if (wasFullscreen || !wasManaged || !IsWindow(hwnd) || IsIconic(hwnd)) {
            return;
        }

        RECT wr{}, ext{};
        if (!getWindowVisibleBounds(hwnd, ext, wr)) return;

        HMONITOR newMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        POINT dropPt{};
        if (!GetCursorPos(&dropPt)) {
            dropPt = rectCenter(ext);
        }
        const POINT winCenter = rectCenter(ext);

        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto itSelf = tracked_.find(hwnd);
            if (itSelf == tracked_.end()) return;

            if (newMon && newMon != oldMonitor) {
                removeFromTileOrdersLocked(hwnd);
                itSelf->second.monitor = newMon;
                DesktopMonitorKey newKey{ desktopId, newMon };
                tileOrders_[newKey].push_back(hwnd);
            } else if (newMon) {
                DesktopMonitorKey key{ desktopId, newMon };
                auto ordIt = tileOrders_.find(key);
                if (ordIt != tileOrders_.end()) {
                    auto& order = ordIt->second;
                    auto selfPos = std::find(order.begin(), order.end(), hwnd);
                    if (selfPos != order.end()) {
                        HWND swapTarget = nullptr;
                        double bestDistSq = 1e18;

                        auto findTarget = [&](POINT pt) {
                            for (HWND other : order) {
                                if (other == hwnd) continue;
                                auto otherIt = tracked_.find(other);
                                if (otherIt == tracked_.end() || !otherIt->second.hasLastTiledVisibleRect) continue;
                                if (otherIt->second.state != WmWindowState::Managed) continue;
                                const RECT& r = otherIt->second.lastTiledVisibleRect;
                                if (ptInRectInclusive(r, pt)) {
                                    const POINT c = rectCenter(r);
                                    const double dx = static_cast<double>(pt.x - c.x);
                                    const double dy = static_cast<double>(pt.y - c.y);
                                    const double d2 = dx * dx + dy * dy;
                                    if (d2 < bestDistSq) {
                                        bestDistSq = d2;
                                        swapTarget = other;
                                    }
                                }
                            }
                        };

                        findTarget(dropPt);
                        if (!swapTarget) findTarget(winCenter);

                        if (swapTarget) {
                            auto targetPos = std::find(order.begin(), order.end(), swapTarget);
                            if (targetPos != order.end()) {
                                std::iter_swap(selfPos, targetPos);
                            }
                        }
                    }
                }
            }
        }

        scheduleDebounce(10);
    }

    void reconcileAndTile(bool forceImmediate) {
        WmConfig cfg;
        WmCallbacks cbs;
        DWORD ownPid = 0;
        GUID activeDesk{};
        bool inSettle = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            cfg = cfg_;
            cbs = cbs_;
            ownPid = ownPid_;
            activeDesk = activeDesktopId_;
            inSettle = (settleDeadlineMs_ > GetTickCount64());
        }

        if (inSettle && !forceImmediate) {
            return;
        }

        // Refresh active desktop ID if callback is available.
        GUID queriedDesk = queryCurrentDesktopId(cbs);
        if (!isNullGuid(queriedDesk)) {
            activeDesk = queriedDesk;
            std::lock_guard<std::mutex> lock(mutex_);
            activeDesktopId_ = queriedDesk;
            hasActiveDesktopId_ = true;
        }

        const std::vector<HWND> allWindows = enumerateTopLevelWindows();
        const ULONGLONG now = GetTickCount64();

        // Snapshot prior sticky fullscreen metadata under lock.
        std::unordered_map<HWND, TrackedWindow> prevSnapshot;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            pruneDeadWindowsLocked();
            prevSnapshot = tracked_;
        }

        bool activeHasFullscreen = false;
        struct ClassifiedWin {
            HWND hwnd = nullptr;
            HMONITOR mon = nullptr;
            GUID desktopId{};
            bool hasDesktopId = false;
            WmWindowState state = WmWindowState::Ignored;
            bool stickyFullscreen = false;
            bool hasSavedFullscreenRect = false;
            RECT savedFullscreenRect{};
        };

        std::vector<ClassifiedWin> updates;
        std::unordered_map<HMONITOR, std::vector<HWND>> monitorBuckets;
        std::unordered_set<HWND> activeVisibleManaged;

        for (HWND hwnd : allWindows) {
            if (!IsWindow(hwnd)) continue;

            const DWORD cloaked = getDwmCloaked(hwnd);
            const bool iconic = (IsIconic(hwnd) != FALSE);
            const auto prevIt = prevSnapshot.find(hwnd);
            const bool prevSticky = (prevIt != prevSnapshot.end()) && prevIt->second.stickyFullscreen;

            // Minimized window: clears sticky fullscreen.
            if (iconic) {
                if (prevIt != prevSnapshot.end()) {
                    ClassifiedWin cw;
                    cw.hwnd = hwnd;
                    cw.mon = prevIt->second.monitor;
                    cw.desktopId = prevIt->second.desktopId;
                    cw.hasDesktopId = prevIt->second.hasDesktopId;
                    cw.state = WmWindowState::Minimized;
                    cw.stickyFullscreen = false;
                    updates.push_back(cw);
                }
                continue;
            }

            // Cloaked window (e.g., DWM_CLOAKED_SHELL on another virtual desktop):
            // NEVER clear stickyFullscreen and NEVER retile it!
            if (cloaked != 0) {
                if (prevSticky) {
                    // Check if it belongs to active desktop (shouldn't happen while DWM_CLOAKED_SHELL).
                    if (!isNullGuid(activeDesk) && prevIt->second.hasDesktopId &&
                        guidEquals(prevIt->second.desktopId, activeDesk) &&
                        (cloaked & DWM_CLOAKED_SHELL) != 0) {
                        activeHasFullscreen = true;
                    }
                }
                continue;
            }

            // Uncloaked, non-minimized window on the current desktop.
            HMONITOR mon = nullptr;
            MONITORINFO mi{};
            RECT wr{}, ext{};
            const bool isFs = detectWindowFullscreen(hwnd, ownPid, cfg.fullscreenTolPx,
                                                     cbs.isFullscreenOverride, mon, mi, wr, ext);

            if (isFs) {
                GUID winDesk{};
                const bool hasDesk = queryWindowDesktopId(cbs, hwnd, activeDesk, winDesk);
                const bool covers = rectCovers(wr, mi.rcMonitor, cfg.fullscreenTolPx) ||
                                    rectCovers(ext, mi.rcMonitor, cfg.fullscreenTolPx);

                ClassifiedWin cw;
                cw.hwnd = hwnd;
                cw.mon = mon;
                cw.desktopId = winDesk;
                cw.hasDesktopId = hasDesk;
                cw.state = WmWindowState::Fullscreen;
                cw.stickyFullscreen = true;
                cw.hasSavedFullscreenRect = covers || (prevIt != prevSnapshot.end() && prevIt->second.hasSavedFullscreenRect);
                cw.savedFullscreenRect = covers ? wr : (prevIt != prevSnapshot.end() ? prevIt->second.savedFullscreenRect : wr);
                updates.push_back(cw);

                if (isNullGuid(activeDesk) || !hasDesk || guidEquals(winDesk, activeDesk)) {
                    activeHasFullscreen = true;
                }
                continue;
            }

            // Sticky fullscreen clearing rule:
            // Clear ONLY when uncloaked on the current desktop AND after settle its bounds
            // genuinely exited fullscreen AND don't match the work-area tile rect.
            if (prevSticky) {
                bool onActive = isNullGuid(activeDesk) || !prevIt->second.hasDesktopId ||
                                guidEquals(prevIt->second.desktopId, activeDesk);
                if (!onActive || inSettle) {
                    if (onActive) activeHasFullscreen = true;
                    continue;
                }

                // Re-check bounds against monitor & saved tile rect.
                HMONITOR curMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO curMi{};
                curMi.cbSize = sizeof(MONITORINFO);
                RECT curWr{}, curExt{};
                const bool gotBounds = curMon && GetMonitorInfoW(curMon, &curMi) &&
                                       getWindowVisibleBounds(hwnd, curExt, curWr);

                if (gotBounds) {
                    RECT curClient{};
                    const bool hasClient = getClientScreenRect(hwnd, curClient);
                    const bool clientCovers = hasClient && rectCovers(curClient, curMi.rcMonitor, cfg.fullscreenTolPx);
                    const bool extCovers = rectCovers(curExt, curMi.rcMonitor, cfg.fullscreenTolPx);
                    const bool wrCovers = rectCovers(curWr, curMi.rcMonitor, cfg.fullscreenTolPx);
                    const bool stillCoversMon = (extCovers || (wrCovers && clientCovers)) &&
                                                !isStandardMaximizedWindow(hwnd, curWr, curMi.rcMonitor, curMi.rcWork, clientCovers);
                    const bool matchesTileRect = prevIt->second.hasLastTiledVisibleRect &&
                                                 rectApproxEqual(curExt, prevIt->second.lastTiledVisibleRect, 4);
                    if (stillCoversMon || matchesTileRect) {
                        activeHasFullscreen = true;
                        continue;
                    }
                }
                // Genuinely exited fullscreen -> allow falling through to normal classification.
            }

            if (!cfg.enabled) {
                // When disabled, we still track fullscreen windows (handled above), and clear sticky
                // state if a previously sticky window genuinely exited fullscreen.
                if (prevSticky) {
                    ClassifiedWin cw;
                    cw.hwnd = hwnd;
                    cw.mon = prevIt->second.monitor;
                    cw.desktopId = prevIt->second.desktopId;
                    cw.hasDesktopId = prevIt->second.hasDesktopId;
                    cw.state = WmWindowState::Floating;
                    cw.stickyFullscreen = false;
                    updates.push_back(cw);
                }
                continue;
            }

            bool isMaximized = false;
            if (!isTileableWindow(hwnd, ownPid, cfg, isMaximized)) {
                if (prevIt != prevSnapshot.end()) {
                    ClassifiedWin cw;
                    cw.hwnd = hwnd;
                    cw.mon = prevIt->second.monitor;
                    cw.desktopId = prevIt->second.desktopId;
                    cw.hasDesktopId = prevIt->second.hasDesktopId;
                    cw.state = WmWindowState::Ignored;
                    cw.stickyFullscreen = false;
                    updates.push_back(cw);
                }
                continue;
            }

            mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            if (!mon) continue;

            GUID winDesk{};
            const bool hasDesk = queryWindowDesktopId(cbs, hwnd, activeDesk, winDesk);
            if (!isNullGuid(activeDesk) && hasDesk && !guidEquals(winDesk, activeDesk)) {
                continue;
            }

            if (isMaximized && cfg.respectMaximized) {
                ClassifiedWin cw;
                cw.hwnd = hwnd;
                cw.mon = mon;
                cw.desktopId = winDesk;
                cw.hasDesktopId = hasDesk;
                cw.state = WmWindowState::Maximized;
                cw.stickyFullscreen = false;
                updates.push_back(cw);
                continue;
            }

            ClassifiedWin cw;
            cw.hwnd = hwnd;
            cw.mon = mon;
            cw.desktopId = winDesk;
            cw.hasDesktopId = hasDesk;
            cw.state = WmWindowState::Managed;
            cw.stickyFullscreen = false;
            updates.push_back(cw);

            monitorBuckets[mon].push_back(hwnd);
            activeVisibleManaged.insert(hwnd);
        }

        // Apply classification updates under lock & resolve tile order per monitor.
        std::vector<std::pair<HMONITOR, std::vector<HWND>>> orderedBuckets;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& cw : updates) {
                auto& tw = tracked_[cw.hwnd];
                tw.hwnd = cw.hwnd;
                tw.monitor = cw.mon;
                if (cw.hasDesktopId) {
                    tw.desktopId = cw.desktopId;
                    tw.hasDesktopId = true;
                }
                tw.state = cw.state;
                tw.stickyFullscreen = cw.stickyFullscreen;
                if (cw.state == WmWindowState::Fullscreen) {
                    tw.hasLastTiledVisibleRect = false;
                    tw.lastTiledVisibleRect = {};
                    if (cw.hasSavedFullscreenRect) {
                        tw.savedFullscreenRect = cw.savedFullscreenRect;
                        tw.hasSavedFullscreenRect = true;
                    }
                } else {
                    tw.hasSavedFullscreenRect = false;
                }
                tw.lastSeenTick = now;

                if (cw.state != WmWindowState::Managed) {
                    removeFromTileOrdersLocked(cw.hwnd);
                }
            }

            // Reconcile per-monitor tile order (preserve existing order, append new ones).
            for (auto& [mon, hwnds] : monitorBuckets) {
                DesktopMonitorKey key{ activeDesk, mon };
                auto& order = tileOrders_[key];
                std::unordered_set<HWND> present(hwnds.begin(), hwnds.end());

                // Keep existing windows still present on this monitor.
                order.erase(std::remove_if(order.begin(), order.end(), [&](HWND h) {
                    return present.find(h) == present.end();
                }), order.end());

                // Remove duplicates and append newly appearing windows.
                std::unordered_set<HWND> inOrder(order.begin(), order.end());
                for (HWND h : hwnds) {
                    if (inOrder.insert(h).second) {
                        order.push_back(h);
                    }
                }
                orderedBuckets.emplace_back(mon, order);
            }

            // Also treat any remaining sticky fullscreen windows on active desktop as blocking retile.
            if (!activeHasFullscreen && desktopHasFullscreenLocked(activeDesk)) {
                activeHasFullscreen = true;
            }
        }

        // Skip retiling if disabled or if the active desktop has any Fullscreen/stickyFullscreen window.
        if (!cfg.enabled || activeHasFullscreen) {
            updateStatusAndMaybeNotify(static_cast<int>(activeVisibleManaged.size()));
            return;
        }

        // Snapshot pre-tile WINDOWPLACEMENT before first tiling any newly managed window,
        // and build placement ops outside the lock.
        std::vector<std::pair<HWND, WINDOWPLACEMENT>> newPlacements;
        std::vector<PlacementOp> ops;

        for (const auto& [mon, hwnds] : orderedBuckets) {
            if (hwnds.empty()) continue;

            MONITORINFO mi{};
            mi.cbSize = sizeof(MONITORINFO);
            if (!GetMonitorInfoW(mon, &mi)) continue;

            RECT work = mi.rcWork;
            if (cbs.getWorkArea) {
                RECT overrideWork = cbs.getWorkArea(mon);
                if (isValidRect(overrideWork)) work = overrideWork;
            }

            RECT usable{
                work.left   + cfg.outerGapPx,
                work.top    + cfg.outerGapPx,
                work.right  - cfg.outerGapPx,
                work.bottom - cfg.outerGapPx
            };
            if (!isValidRect(usable)) continue;

            std::vector<HWND> tileableHwnds;
            tileableHwnds.reserve(hwnds.size());
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (HWND h : hwnds) {
                    auto it = tracked_.find(h);
                    if (it == tracked_.end()) continue;
                    if (it->second.state != WmWindowState::Managed) continue;
                    if (it->second.stickyFullscreen || it->second.isDragging) continue;
                    tileableHwnds.push_back(h);
                }
            }
            tileableHwnds.erase(std::remove_if(tileableHwnds.begin(), tileableHwnds.end(), [&](HWND h) {
                if (!IsWindow(h) || IsHungAppWindow(h) || IsIconic(h) || getDwmCloaked(h) != 0) return true;
                return cfg.respectMaximized && IsZoomed(h);
            }), tileableHwnds.end());
            if (tileableHwnds.empty()) continue;

            std::vector<RECT> desiredRects;
            computeLayoutRects(cfg.layout, usable, tileableHwnds.size(),
                               cfg.masterRatio, cfg.innerGapPx, desiredRects);

            for (size_t i = 0; i < tileableHwnds.size(); ++i) {
                HWND h = tileableHwnds[i];
                if (!IsWindow(h) || IsHungAppWindow(h) || IsIconic(h)) continue;
                if (getDwmCloaked(h) != 0) continue;

                bool needsPlacementSave = false;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    auto it = tracked_.find(h);
                    if (it != tracked_.end() && !it->second.hasSavedPlacement) {
                        needsPlacementSave = true;
                    }
                }
                if (needsPlacementSave) {
                    WINDOWPLACEMENT wp{};
                    wp.length = sizeof(WINDOWPLACEMENT);
                    if (GetWindowPlacement(h, &wp)) {
                        newPlacements.emplace_back(h, wp);
                    }
                }

                // When respectMaximized is false, restore asynchronously and let the next
                // debounce tick tile the window cleanly without fighting restore animation.
                if (IsZoomed(h)) {
                    if (!cfg.respectMaximized) {
                        ShowWindowAsync(h, SW_RESTORE);
                        scheduleDebounce();
                    }
                    continue;
                }

                const DwmInsets ins = getDwmInsets(h);
                RECT target = adjustForDwmMargins(desiredRects[i], ins);
                if (!clampToMinMaxInfo(h, mi, usable, ins, target)) {
                    continue;
                }

                RECT curWr{};
                if (GetWindowRect(h, &curWr) && rectApproxEqual(curWr, target, 1)) {
                    // Already positioned accurately; still record lastTiledVisibleRect.
                    std::lock_guard<std::mutex> lock(mutex_);
                    auto it = tracked_.find(h);
                    if (it != tracked_.end()) {
                        it->second.lastTiledVisibleRect = desiredRects[i];
                        it->second.hasLastTiledVisibleRect = true;
                    }
                    continue;
                }

                ops.push_back(PlacementOp{ h, target, desiredRects[i] });
            }
        }

        if (!newPlacements.empty()) {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& [h, wp] : newPlacements) {
                auto it = tracked_.find(h);
                if (it != tracked_.end() && !it->second.hasSavedPlacement) {
                    it->second.savedPlacement = wp;
                    it->second.hasSavedPlacement = true;
                }
            }
        }

        // Atomic compositor commit via BeginDeferWindowPos / DeferWindowPos / EndDeferWindowPos.
        // Note: SWP_ASYNCWINDOWPOS is invalid for DeferWindowPos (fails with ERROR_INVALID_PARAMETER);
        // keep it only for the per-window SetWindowPos fallback.
        if (!ops.empty()) {
            constexpr UINT kDwpFlags = SWP_NOZORDER | SWP_NOACTIVATE;
            constexpr UINT kSwpFallbackFlags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS;
            std::vector<PlacementOp> fallbackOps;
            std::vector<const PlacementOp*> succeededOps;
            succeededOps.reserve(ops.size());

            HDWP hdwp = BeginDeferWindowPos(static_cast<int>(ops.size()));
            if (!hdwp) {
                fallbackOps = ops;
            } else {
                size_t deferredCount = 0;
                bool failed = false;
                for (size_t i = 0; i < ops.size(); ++i) {
                    const auto& op = ops[i];
                    if (!IsWindow(op.hwnd) || IsHungAppWindow(op.hwnd)) continue;

                    HDWP next = DeferWindowPos(
                        hdwp,
                        op.hwnd,
                        nullptr,
                        op.target.left,
                        op.target.top,
                        rectWidth(op.target),
                        rectHeight(op.target),
                        kDwpFlags);
                    if (!next) {
                        // On failure, MSDN specifies hdwp is invalidated and must NOT be passed to EndDeferWindowPos.
                        // Requeue ALL ops (not just from index i) so earlier deferred moves are not lost.
                        hdwp = nullptr;
                        failed = true;
                        fallbackOps = ops;
                        break;
                    }
                    hdwp = next;
                    ++deferredCount;
                }

                if (!failed && hdwp) {
                    if (deferredCount > 0) {
                        if (!EndDeferWindowPos(hdwp)) {
                            fallbackOps = ops;
                        } else {
                            for (const auto& op : ops) {
                                if (IsWindow(op.hwnd) && !IsHungAppWindow(op.hwnd)) {
                                    succeededOps.push_back(&op);
                                }
                            }
                        }
                    } else {
                        EndDeferWindowPos(hdwp);
                    }
                }
            }

            for (const auto& op : fallbackOps) {
                if (!IsWindow(op.hwnd) || IsHungAppWindow(op.hwnd)) continue;
                if (SetWindowPos(
                        op.hwnd,
                        nullptr,
                        op.target.left,
                        op.target.top,
                        rectWidth(op.target),
                        rectHeight(op.target),
                        kSwpFallbackFlags)) {
                    succeededOps.push_back(&op);
                }
            }

            if (!succeededOps.empty()) {
                std::lock_guard<std::mutex> lock(mutex_);
                for (const PlacementOp* op : succeededOps) {
                    auto it = tracked_.find(op->hwnd);
                    if (it != tracked_.end()) {
                        it->second.lastTiledVisibleRect = op->visibleTarget;
                        it->second.hasLastTiledVisibleRect = true;
                    }
                }
            }
        }

        updateStatusAndMaybeNotify(static_cast<int>(activeVisibleManaged.size()));
    }

    void restoreSavedPlacements() {
        std::vector<std::pair<HWND, WINDOWPLACEMENT>> toRestore;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (auto& [hwnd, tw] : tracked_) {
                if (!tw.hasSavedPlacement) continue;
                if (tw.stickyFullscreen || tw.state == WmWindowState::Fullscreen || tw.state == WmWindowState::Minimized) {
                    continue;
                }
                toRestore.emplace_back(hwnd, tw.savedPlacement);
                tw.hasSavedPlacement = false;
                tw.hasLastTiledVisibleRect = false;
                tw.lastTiledVisibleRect = {};
                if (tw.state == WmWindowState::Managed) {
                    tw.state = WmWindowState::Floating;
                }
            }
            tileOrders_.clear();
        }

        for (auto& [hwnd, wp] : toRestore) {
            if (!IsWindow(hwnd) || IsHungAppWindow(hwnd) || IsIconic(hwnd)) continue;
            // Never restore over a user-maximized window or force SW_HIDE/SW_SHOWMINIMIZED.
            if (wp.showCmd == SW_SHOWMINIMIZED || wp.showCmd == SW_HIDE) continue;
            if (IsZoomed(hwnd) && wp.showCmd != SW_SHOWMAXIMIZED) continue;
            wp.length = sizeof(WINDOWPLACEMENT);
            if (wp.showCmd == SW_SHOWNORMAL || wp.showCmd == SW_SHOWMAXIMIZED) {
                SetWindowPlacement(hwnd, &wp);
            }
        }
    }
};

WmService::WmService() : impl_(std::make_unique<Impl>()) {}

WmService::~WmService() {
    shutdown();
}

bool WmService::init(HWND msgHwnd, UINT timerId, const WmConfig& cfg, WmCallbacks cbs) {
    if (!msgHwnd || timerId == 0) return false;
    shutdown();

    GUID initialDesk{};
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        impl_->msgHwnd_ = msgHwnd;
        impl_->timerId_ = timerId;
        impl_->ownPid_ = GetCurrentProcessId();
        impl_->cfg_ = normalizeConfig(cfg);
        impl_->cbs_ = std::move(cbs);
        impl_->status_.enabled = impl_->cfg_.enabled;
        impl_->status_.layout = impl_->cfg_.layout;
        impl_->status_.managedCount = 0;
        impl_->status_.activeDesktopHasFullscreen = false;
        impl_->settleDeadlineMs_ = 0;
        impl_->debounceDeadlineMs_ = 0;
        impl_->pendingRetile_ = false;
        impl_->initialized_ = true;
    }

    WmCallbacks cbsCopy;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        cbsCopy = impl_->cbs_;
    }
    initialDesk = impl_->queryCurrentDesktopId(cbsCopy);
    if (!isNullGuid(initialDesk)) {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        impl_->activeDesktopId_ = initialDesk;
        impl_->hasActiveDesktopId_ = true;
    }

    g_activeWm.store(this, std::memory_order_release);
    impl_->registerHooks();

    // Always capture currently fullscreen windows at startup so doesDesktopHaveFullscreen()
    // is accurate even when tiling starts disabled.
    impl_->snapshotFullscreenOnDesktop(initialDesk, false);
    if (cfg.enabled) {
        impl_->reconcileAndTile(true);
    } else {
        impl_->updateStatusAndMaybeNotify(0);
    }
    return true;
}

void WmService::shutdown() {
    if (!impl_) return;

    WmService* expected = this;
    g_activeWm.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);

    HWND msgHwnd = nullptr;
    UINT timerId = 0;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        if (!impl_->initialized_ && impl_->hooks_.empty()) return;
        msgHwnd = impl_->msgHwnd_;
        timerId = impl_->timerId_;
        impl_->initialized_ = false;
        impl_->settleDeadlineMs_ = 0;
        impl_->debounceDeadlineMs_ = 0;
        impl_->pendingRetile_ = false;
        impl_->cbs_ = {};
        impl_->tracked_.clear();
        impl_->tileOrders_.clear();
        impl_->status_.managedCount = 0;
        impl_->status_.activeDesktopHasFullscreen = false;
    }

    impl_->killTimerOnHwnd(msgHwnd, timerId);
    impl_->unhookAll();
}

void WmService::updateConfig(const WmConfig& cfg) {
    bool wasEnabled = false;
    bool nowEnabled = false;
    bool restore = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        wasEnabled = impl_->cfg_.enabled;
        impl_->cfg_ = normalizeConfig(cfg);
        nowEnabled = impl_->cfg_.enabled;
        restore = impl_->cfg_.restoreOnDisable;
    }

    if (wasEnabled && !nowEnabled) {
        if (restore) impl_->restoreSavedPlacements();
        impl_->updateStatusAndMaybeNotify(0);
    } else if (nowEnabled) {
        impl_->reconcileAndTile(false);
    } else {
        impl_->updateStatusAndMaybeNotify(0);
    }
}

void WmService::setEnabled(bool enabled) {
    bool wasEnabled = false;
    bool restore = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        wasEnabled = impl_->cfg_.enabled;
        if (wasEnabled == enabled) return;
        impl_->cfg_.enabled = enabled;
        restore = impl_->cfg_.restoreOnDisable;
    }

    if (enabled) {
        impl_->reconcileAndTile(true);
    } else {
        if (restore) impl_->restoreSavedPlacements();
        impl_->updateStatusAndMaybeNotify(0);
    }
}

bool WmService::toggleEnabled() {
    bool target = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        target = !impl_->cfg_.enabled;
    }
    setEnabled(target);
    return target;
}

bool WmService::isEnabled() const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->cfg_.enabled;
}

void WmService::setLayout(WmLayout layout) {
    bool enabled = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        impl_->cfg_.layout = layout;
        enabled = impl_->cfg_.enabled;
    }
    if (enabled) {
        impl_->reconcileAndTile(true);
    } else {
        impl_->updateStatusAndMaybeNotify();
    }
}

WmLayout WmService::cycleLayout() {
    WmLayout next = WmLayout::MasterStack;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        next = (impl_->cfg_.layout == WmLayout::MasterStack)
                   ? WmLayout::Dwindle
                   : WmLayout::MasterStack;
    }
    setLayout(next);
    return next;
}

void WmService::retileNow() {
    bool enabled = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        enabled = impl_->cfg_.enabled;
    }
    if (enabled) {
        impl_->reconcileAndTile(true);
    }
}

void WmService::onDesktopWillSwitch(const GUID& fromDesktopId) {
    GUID effectiveFrom = fromDesktopId;
    if (isNullGuid(effectiveFrom)) {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        effectiveFrom = impl_->activeDesktopId_;
    } else {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        impl_->activeDesktopId_ = effectiveFrom;
        impl_->hasActiveDesktopId_ = true;
    }
    impl_->snapshotFullscreenOnDesktop(effectiveFrom, true);
    impl_->updateStatusAndMaybeNotify();
}

void WmService::onDesktopChanged(const GUID& toDesktopId, int desktopIndex) {
    (void)desktopIndex;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        if (!isNullGuid(toDesktopId)) {
            impl_->activeDesktopId_ = toDesktopId;
            impl_->hasActiveDesktopId_ = true;
        }
    }
    // Start 150ms post-switch settle window. Never retile synchronously on switch!
    impl_->scheduleSettle(kSettleDelayMs);
    impl_->updateStatusAndMaybeNotify();
}

void WmService::onWorkAreaChanged() {
    bool enabled = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        enabled = impl_->cfg_.enabled;
    }
    if (enabled) {
        impl_->scheduleDebounce(kDebounceDelayMs);
    }
}

void WmService::onTimerTick(UINT_PTR timerId) {
    HWND msgHwnd = nullptr;
    UINT ownTimerId = 0;
    bool runSettle = false;
    bool runDebounce = false;
    UINT rearmMs = 0;

    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        if (!impl_->initialized_ || timerId != impl_->timerId_) return;
        msgHwnd = impl_->msgHwnd_;
        ownTimerId = impl_->timerId_;

        const ULONGLONG now = GetTickCount64();

        if (impl_->settleDeadlineMs_ > 0) {
            if (now < impl_->settleDeadlineMs_) {
                rearmMs = static_cast<UINT>(std::max<ULONGLONG>(1, impl_->settleDeadlineMs_ - now));
            } else {
                impl_->settleDeadlineMs_ = 0;
                impl_->debounceDeadlineMs_ = 0;
                impl_->pendingRetile_ = false;
                runSettle = true;
            }
        } else if (impl_->debounceDeadlineMs_ > 0) {
            if (now < impl_->debounceDeadlineMs_) {
                rearmMs = static_cast<UINT>(std::max<ULONGLONG>(1, impl_->debounceDeadlineMs_ - now));
            } else {
                impl_->debounceDeadlineMs_ = 0;
                impl_->pendingRetile_ = false;
                runDebounce = true;
            }
        } else if (impl_->pendingRetile_) {
            impl_->pendingRetile_ = false;
            runDebounce = true;
        }
    }

    if (rearmMs > 0) {
        impl_->setTimerOnHwnd(msgHwnd, ownTimerId, rearmMs);
        return;
    }

    impl_->killTimerOnHwnd(msgHwnd, ownTimerId);

    if (runSettle) {
        impl_->runPostSettleGuard();
        impl_->reconcileAndTile(false);
    } else if (runDebounce) {
        impl_->reconcileAndTile(false);
    }
}

void WmService::onExplorerRestarted() {
    bool initialized = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        initialized = impl_->initialized_;
    }
    if (!initialized) return;

    g_activeWm.store(this, std::memory_order_release);
    impl_->registerHooks();
    impl_->scheduleSettle(kSettleDelayMs);
}

WmStatus WmService::getStatus() const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    WmStatus s = impl_->status_;
    s.activeDesktopHasFullscreen = impl_->desktopHasFullscreenLocked(impl_->activeDesktopId_);
    return s;
}

bool WmService::doesDesktopHaveFullscreen(const GUID& desktopId) const {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->desktopHasFullscreenLocked(desktopId);
}

} // namespace winlite

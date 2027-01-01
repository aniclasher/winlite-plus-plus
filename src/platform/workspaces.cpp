#include "platform/workspaces.hpp"
#include "platform/apps.hpp"

#include <dwmapi.h>
#include <objbase.h>
#include <objectarray.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <cwctype>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace winlite {

// Kept outside an anonymous namespace so GCC -O2 does not devirtualize
// external COM interface pointers into __cxa_pure_virtual calls.
namespace vd_abi {

struct IVirtualDesktop10 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE IsViewVisible(IUnknown* pView, int* pfVisible) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetID(GUID* pGuid) = 0;
};

struct IVirtualDesktopManagerInternal10 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetCount(UINT* pCount) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveViewToDesktop(IUnknown* pView, IVirtualDesktop10* pDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CanViewMoveDesktops(IUnknown* pView, int* pfCanViewMoveDesktops) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentDesktop(IVirtualDesktop10** desktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDesktops(IObjectArray** ppDesktops) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAdjacentDesktop(IVirtualDesktop10* pDesktopReference, int uDirection, IVirtualDesktop10** ppAdjacentDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktop(IVirtualDesktop10* pDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateDesktopW(IVirtualDesktop10** ppNewDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveDesktop(IVirtualDesktop10* pRemove, IVirtualDesktop10* pFallbackDesktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindDesktop(const GUID* desktopId, IVirtualDesktop10** ppDesktop) = 0;
};

struct IApplicationViewCollection10 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetViews(IObjectArray** array) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewsByZOrder(IObjectArray** array) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewsByAppUserModelId(LPCWSTR id, IObjectArray** array) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewForHwnd(HWND hwnd, IUnknown** view) = 0;
};

struct IVirtualDesktopPinnedApps10 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE IsAppIdPinned(LPCWSTR appId, BOOL* pinned) = 0;
    virtual HRESULT STDMETHODCALLTYPE PinAppID(LPCWSTR appId) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnpinAppID(LPCWSTR appId) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsViewPinned(IUnknown* view, BOOL* pinned) = 0;
    virtual HRESULT STDMETHODCALLTYPE PinView(IUnknown* view) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnpinView(IUnknown* view) = 0;
};

} // namespace vd_abi

using vd_abi::IVirtualDesktop10;
using vd_abi::IVirtualDesktopManagerInternal10;
using vd_abi::IApplicationViewCollection10;
using vd_abi::IVirtualDesktopPinnedApps10;

namespace {

// Windows 10 19041-19045 (20H1-22H2) ImmersiveShell Virtual Desktop COM GUIDs
const CLSID kClsidImmersiveShell = {
    0xC2F03A33, 0x21F5, 0x47FA, { 0xB4, 0xBB, 0x15, 0x63, 0x62, 0xA2, 0xF2, 0x39 }
};
const CLSID kClsidVirtualDesktopManagerInternal = {
    0xC5E0CDCA, 0x7B6E, 0x41B2, { 0x9F, 0xC4, 0xD9, 0x39, 0x75, 0xCC, 0x46, 0x7B }
};
const IID kIidVirtualDesktopManagerInternal19044 = {
    0xF31574D6, 0xB682, 0x4CDC, { 0xBD, 0x56, 0x18, 0x27, 0x86, 0x0A, 0xBE, 0xC6 }
};
const IID kIidVirtualDesktop19044 = {
    0xFF72FFDD, 0xBE7E, 0x43FC, { 0x9C, 0x03, 0xAD, 0x81, 0x68, 0x1E, 0x88, 0xE4 }
};
const IID kIidApplicationViewCollection19044 = {
    0x1841C6D7, 0x4F9D, 0x42C0, { 0xAF, 0x41, 0x87, 0x47, 0x53, 0x8F, 0x10, 0xE5 }
};
const CLSID kClsidVirtualDesktopPinnedApps = {
    0xB5A399E7, 0x1C87, 0x46B8, { 0x88, 0xE9, 0xFC, 0x57, 0x47, 0xB1, 0x71, 0xBD }
};
const IID kIidVirtualDesktopPinnedApps19044 = {
    0x4CE81583, 0x1E4C, 0x4632, { 0xA6, 0x21, 0x07, 0xA5, 0x35, 0x43, 0x14, 0x8F }
};

inline bool isComDisconnected(HRESULT hr) {
    return hr == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) ||
           hr == RPC_E_DISCONNECTED ||
           hr == CO_E_SERVER_STOPPING ||
           hr == static_cast<HRESULT>(0x800706BE); // RPC_S_CALL_FAILED
}

std::wstring getWindowClassName(HWND hwnd) {
    wchar_t buf[128] = {};
    int len = GetClassNameW(hwnd, buf, 127);
    return len > 0 ? std::wstring(buf, len) : std::wstring();
}

bool isIgnoredShellClass(const std::wstring& cls) {
    return cls == L"Shell_TrayWnd" ||
           cls == L"Shell_SecondaryTrayWnd" ||
           cls == L"Progman" ||
           cls == L"WorkerW" ||
           cls == L"DV2ControlHost" ||
           cls == L"Windows.UI.Core.CoreWindow" ||
           cls == L"MultitaskingViewFrame" ||
           cls == L"ForegroundStaging" ||
           cls == L"TaskListThumbnailWnd" ||
           cls == L"ApplicationFrameInputSinkWindow";
}

std::wstring friendlyAppNameFromExe(const std::wstring& exeName) {
    if (exeName.empty()) return {};
    std::wstring stem = exeName;
    if (stem.size() > 4) {
        std::wstring tail = stem.substr(stem.size() - 4);
        std::transform(tail.begin(), tail.end(), tail.begin(), ::towlower);
        if (tail == L".exe") stem.resize(stem.size() - 4);
    }
    if (!stem.empty()) {
        stem[0] = static_cast<wchar_t>(towupper(stem[0]));
    }
    return stem;
}

void sendDesktopArrowKey(bool right) {
    INPUT inputs[6] = {};
    WORD arrow = right ? VK_RIGHT : VK_LEFT;

    inputs[0].type = INPUT_KEYBOARD; inputs[0].ki.wVk = VK_LWIN;
    inputs[1].type = INPUT_KEYBOARD; inputs[1].ki.wVk = VK_LCONTROL;
    inputs[2].type = INPUT_KEYBOARD; inputs[2].ki.wVk = arrow;
    inputs[3].type = INPUT_KEYBOARD; inputs[3].ki.wVk = arrow;     inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[4].type = INPUT_KEYBOARD; inputs[4].ki.wVk = VK_LCONTROL; inputs[4].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[5].type = INPUT_KEYBOARD; inputs[5].ki.wVk = VK_LWIN;     inputs[5].ki.dwFlags = KEYEVENTF_KEYUP;

    SendInput(6, inputs, sizeof(INPUT));
}

bool isNullGuid(const GUID& g) {
    static const GUID kNull{};
    return IsEqualGUID(g, kNull) != FALSE;
}

bool isBaseAppWindow(HWND hwnd, DWORD ignoredPid) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return false;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == ignoredPid || pid == GetCurrentProcessId()) return false;

    if (GetWindowTextLengthW(hwnd) == 0) return false;

    LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) && !(exStyle & WS_EX_APPWINDOW)) return false;
    if (exStyle & WS_EX_NOACTIVATE) return false;

    HWND owner = GetWindow(hwnd, GW_OWNER);
    if (owner && !(exStyle & WS_EX_APPWINDOW)) return false;

    std::wstring cls = getWindowClassName(hwnd);
    if (isIgnoredShellClass(cls)) return false;

    return true;
}

} // namespace

struct WorkspaceService::Impl {
    inline static Impl* s_activeHookImpl = nullptr;

    mutable std::mutex mutex;
    WorkspaceInfo info;
    ChangeCallback onChange;

    bool comOwned = false;
    int minDisplayedCount = 1;
    int realCount = 1;
    DWORD ignoredPid = GetCurrentProcessId();
    uint64_t lastNameTickMs = 0;
    HWND lastNameHwnd = nullptr;

    // COM pointers accessed only on the UI thread (no mutex held across cross-process COM).
    IVirtualDesktopManager* vdm = nullptr;
    IVirtualDesktopManagerInternal10* vdmi = nullptr;
    IApplicationViewCollection10* viewCol = nullptr;
    IVirtualDesktopPinnedApps10* pinnedApps = nullptr;

    HWINEVENTHOOK hookFg = nullptr;
    HWINEVENTHOOK hookName = nullptr;

    // Cache owned icons so handles remain valid for D2D's bitmap cache.
    std::unordered_map<std::wstring, HICON> exeIconCache;
    std::unordered_map<HWND, HICON> hwndIconCache;
    HICON lastDirectIcon = nullptr;
    HWND lastDirectIconHwnd = nullptr;

    void releaseCom() {
        if (pinnedApps) { pinnedApps->Release(); pinnedApps = nullptr; }
        if (viewCol)    { viewCol->Release();    viewCol = nullptr; }
        if (vdmi)       { vdmi->Release();       vdmi = nullptr; }
        if (vdm)        { vdm->Release();        vdm = nullptr; }
    }

    void initComInterfaces() {
        releaseCom();

        CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(&vdm));

        IServiceProvider* sp = nullptr;
        HRESULT hr = CoCreateInstance(kClsidImmersiveShell, nullptr, CLSCTX_LOCAL_SERVER,
                                      IID_PPV_ARGS(&sp));
        if (SUCCEEDED(hr) && sp) {
            sp->QueryService(kClsidVirtualDesktopManagerInternal,
                             kIidVirtualDesktopManagerInternal19044,
                             reinterpret_cast<void**>(&vdmi));
            sp->QueryService(kIidApplicationViewCollection19044,
                             kIidApplicationViewCollection19044,
                             reinterpret_cast<void**>(&viewCol));
            sp->QueryService(kClsidVirtualDesktopPinnedApps,
                             kIidVirtualDesktopPinnedApps19044,
                             reinterpret_cast<void**>(&pinnedApps));
            sp->Release();
        }
    }

    void clearIconCache() {
        for (auto& kv : exeIconCache) {
            if (kv.second) DestroyIcon(kv.second);
        }
        exeIconCache.clear();
        for (auto& kv : hwndIconCache) {
            if (kv.second) DestroyIcon(kv.second);
        }
        hwndIconCache.clear();
        if (lastDirectIcon) {
            DestroyIcon(lastDirectIcon);
            lastDirectIcon = nullptr;
        }
        lastDirectIconHwnd = nullptr;
    }

    void pruneDeadHwndIcons() {
        if (hwndIconCache.size() < 64) return;
        for (auto it = hwndIconCache.begin(); it != hwndIconCache.end(); ) {
            if (!IsWindow(it->first)) {
                if (it->second) DestroyIcon(it->second);
                it = hwndIconCache.erase(it);
            } else {
                ++it;
            }
        }
    }

    std::wstring queryExePath(HWND hwnd) const {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0) return L"";

        // PROCESS_QUERY_LIMITED_INFORMATION works even on elevated/admin windows!
        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!hProc) return L"";

        wchar_t path[MAX_PATH * 2] = {};
        DWORD size = MAX_PATH * 2;
        std::wstring result;
        if (QueryFullProcessImageNameW(hProc, 0, path, &size)) {
            result.assign(path, size);
        }
        CloseHandle(hProc);
        return result;
    }

    static bool isGenericClassIcon(HICON h) {
        if (!h) return true;
        static HICON s_appIcon = LoadIconW(nullptr, IDI_APPLICATION);
        static HICON s_winIcon = LoadIconW(nullptr, IDI_WINLOGO);
        return h == s_appIcon || h == s_winIcon;
    }

    static std::wstring normalizeLowerPath(std::wstring s) {
        for (auto& ch : s) {
            if (ch == L'/') ch = L'\\';
            else ch = static_cast<wchar_t>(towlower(ch));
        }
        return s;
    }

    HICON getCachedExeIcon(const std::wstring& exePath) {
        if (exePath.empty()) return nullptr;
        std::wstring key = normalizeLowerPath(exePath);
        auto it = exeIconCache.find(key);
        if (it != exeIconCache.end()) return it->second;

        // PE-first extraction avoids Explorer's blank paper icon for portable apps.
        HICON extracted = AppIndexService::extractBestIcon(exePath, 0);
        if (extracted) {
            exeIconCache[key] = extracted;
            return extracted;
        }
        return nullptr;
    }

    HICON getIconFastForWindow(HWND hwnd, const std::wstring& exePath, bool allowSendMsg) {
        if (!hwnd) return nullptr;

        auto hit = hwndIconCache.find(hwnd);
        if (hit != hwndIconCache.end()) {
            return hit->second;
        }

        // Fast non-blocking class icon lookup (skip generic IDI_APPLICATION/IDI_WINLOGO).
        HICON rawIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
        if (isGenericClassIcon(rawIcon)) {
            rawIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
        }
        if (isGenericClassIcon(rawIcon)) {
            rawIcon = nullptr;
        }

        // Short WM_GETICON probe for responsive windows (portable Electron/Qt/SDL/Win32 apps
        // frequently assign their real icon dynamically via WM_SETICON instead of class icon).
        if (!rawIcon && !IsHungAppWindow(hwnd)) {
            DWORD timeoutMs = allowSendMsg ? 35 : 15;
            DWORD_PTR iconRes = 0;
            if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0,
                                    SMTO_ABORTIFHUNG | SMTO_BLOCK, timeoutMs, &iconRes) &&
                iconRes && !isGenericClassIcon(reinterpret_cast<HICON>(iconRes))) {
                rawIcon = reinterpret_cast<HICON>(iconRes);
            } else if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL2, 0,
                                           SMTO_ABORTIFHUNG | SMTO_BLOCK, timeoutMs, &iconRes) &&
                       iconRes && !isGenericClassIcon(reinterpret_cast<HICON>(iconRes))) {
                rawIcon = reinterpret_cast<HICON>(iconRes);
            }
        }

        if (rawIcon) {
            pruneDeadHwndIcons();
            HICON copied = CopyIcon(rawIcon);
            if (copied) {
                hwndIconCache[hwnd] = copied;
                return copied;
            }
        }

        // Reliable UIPI/portable fallback: direct PE icon extraction from exePath.
        if (HICON exeIcon = getCachedExeIcon(exePath)) {
            return exeIcon;
        }

        // Absolute last resort: accept class icon even if generic.
        HICON fallback = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
        if (!fallback) fallback = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
        if (fallback) {
            pruneDeadHwndIcons();
            HICON copied = CopyIcon(fallback);
            if (copied) {
                hwndIconCache[hwnd] = copied;
                return copied;
            }
        }
        return nullptr;
    }

    void queryDesktopIds(std::vector<GUID>& desktopIds, GUID& currentId, bool& haveCurrent) {
        desktopIds.clear();
        currentId = {};
        haveCurrent = false;

        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!vdmi) {
                initComInterfaces();
            }
            if (!vdmi) return;

            bool needReconnect = false;
            desktopIds.clear();
            currentId = {};
            haveCurrent = false;

            IVirtualDesktop10* curDesk = nullptr;
            HRESULT hrCur = vdmi->GetCurrentDesktop(&curDesk);
            if (isComDisconnected(hrCur)) {
                needReconnect = true;
            } else if (SUCCEEDED(hrCur) && curDesk) {
                if (SUCCEEDED(curDesk->GetID(&currentId))) {
                    haveCurrent = true;
                }
                curDesk->Release();
            }

            if (!needReconnect) {
                IObjectArray* arr = nullptr;
                HRESULT hrArr = vdmi->GetDesktops(&arr);
                if (isComDisconnected(hrArr)) {
                    needReconnect = true;
                } else if (SUCCEEDED(hrArr) && arr) {
                    UINT count = 0;
                    arr->GetCount(&count);
                    desktopIds.reserve(count);
                    for (UINT i = 0; i < count; ++i) {
                        IVirtualDesktop10* desk = nullptr;
                        if (SUCCEEDED(arr->GetAt(i, kIidVirtualDesktop19044, reinterpret_cast<void**>(&desk))) && desk) {
                            GUID id = {};
                            if (SUCCEEDED(desk->GetID(&id))) {
                                desktopIds.push_back(id);
                            }
                            desk->Release();
                        }
                    }
                    arr->Release();
                }
            }

            if (!needReconnect) {
                if (!desktopIds.empty()) {
                    std::lock_guard<std::mutex> lock(mutex);
                    realCount = static_cast<int>(desktopIds.size());
                }
                return;
            }
            initComInterfaces();
        }
    }

    int findDesktopIndex(const std::vector<GUID>& desktopIds, const GUID& id) const {
        for (size_t i = 0; i < desktopIds.size(); ++i) {
            if (IsEqualGUID(desktopIds[i], id)) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    void computeDesktopState(WorkspaceInfo& target, DWORD ignorePidVal, int minDisp) {
        std::vector<GUID> desktopIds;
        GUID currentId = {};
        bool haveCurrent = false;
        queryDesktopIds(desktopIds, currentId, haveCurrent);

        if (!desktopIds.empty()) {
            int realCount = static_cast<int>(desktopIds.size());
            target.count = std::max(realCount, minDisp);
            target.occupied.assign(target.count, false);

            if (haveCurrent) {
                int idx = findDesktopIndex(desktopIds, currentId);
                if (idx >= 0) target.current = idx;
            }

            if (vdm) {
                struct EnumCtx {
                    IVirtualDesktopManager* vdm;
                    const std::vector<GUID>* ids;
                    std::vector<bool>* occupied;
                    DWORD ignoredPid;
                } ctx{ vdm, &desktopIds, &target.occupied, ignorePidVal };

                EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
                    auto* c = reinterpret_cast<EnumCtx*>(lParam);
                    if (!isBaseAppWindow(hwnd, c->ignoredPid)) return TRUE;

                    DWORD cloaked = 0;
                    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
                        if (cloaked != 0 && cloaked != DWM_CLOAKED_SHELL) return TRUE;
                    }

                    GUID wid = {};
                    if (SUCCEEDED(c->vdm->GetWindowDesktopId(hwnd, &wid)) && !isNullGuid(wid)) {
                        for (size_t i = 0; i < c->ids->size(); ++i) {
                            if (IsEqualGUID((*c->ids)[i], wid)) {
                                if (i < c->occupied->size()) (*c->occupied)[i] = true;
                                break;
                            }
                        }
                    }
                    return TRUE;
                }, reinterpret_cast<LPARAM>(&ctx));
            }

            if (target.current >= 0 && target.current < target.count) {
                target.occupied[target.current] = true;
            }
        } else {
            if (target.count < minDisp) target.count = minDisp;
            if (target.count < 1) target.count = 1;
            target.occupied.assign(target.count, false);
            if (target.current < 0 || target.current >= target.count) target.current = 0;
            target.occupied[target.current] = true;
        }
    }

    void computeActiveWindow(WorkspaceInfo& target, DWORD ignorePidVal, HWND hwndHint, bool isTitleOnlyTick) {
        HWND fg = hwndHint ? hwndHint : GetForegroundWindow();
        if (!fg) {
            target.activeHwnd = nullptr;
            target.activeTitle.clear();
            target.activeExe.clear();
            target.activeIconHandle = nullptr;
            return;
        }

        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        if (pid == ignorePidVal || pid == GetCurrentProcessId()) {
            return; // Keep previous meaningful active window when interacting with our shell!
        }

        std::wstring cls = getWindowClassName(fg);
        if (cls == L"Shell_TrayWnd" || cls == L"Shell_SecondaryTrayWnd" ||
            cls == L"Progman" || cls == L"WorkerW") {
            target.activeHwnd = fg;
            target.activeTitle = L"Desktop";
            target.activeExe.clear();
            target.activeIconHandle = nullptr;
            return;
        }

        wchar_t titleBuf[512] = {};
        int titleLen = GetWindowTextW(fg, titleBuf, 511);
        std::wstring title = titleLen > 0 ? std::wstring(titleBuf, titleLen) : L"";

        std::wstring exePath = queryExePath(fg);
        std::wstring exeName = exePath;
        size_t slash = exeName.find_last_of(L"\\/");
        if (slash != std::wstring::npos) exeName = exeName.substr(slash + 1);

        if (title.empty()) {
            title = exeName;
        }

        HICON icon = target.activeIconHandle;
        if (!isTitleOnlyTick || fg != target.activeHwnd || !icon) {
            icon = getIconFastForWindow(fg, exePath, !isTitleOnlyTick);
        }

        target.activeHwnd = fg;
        target.activeTitle = std::move(title);
        target.activeExe = std::move(exeName);
        target.activeIconHandle = icon;
    }

    void refreshAll(bool notify, HWND fgHint = nullptr) {
        WorkspaceInfo next;
        DWORD ignorePidVal = 0;
        int minDisp = 1;
        ChangeCallback cbCopy;
        {
            std::lock_guard<std::mutex> lock(mutex);
            next = info;
            ignorePidVal = ignoredPid;
            minDisp = minDisplayedCount;
            cbCopy = onChange;
        }

        // Run COM / EnumWindows / Win32 queries WITHOUT holding mutex!
        computeDesktopState(next, ignorePidVal, minDisp);
        computeActiveWindow(next, ignorePidVal, fgHint, false);

        {
            std::lock_guard<std::mutex> lock(mutex);
            info = next;
        }
        if (notify && cbCopy) {
            cbCopy(next);
        }
    }

    static void CALLBACK winEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                      LONG idObject, LONG idChild, DWORD, DWORD) {
        if (!s_activeHookImpl) return;
        Impl* self = s_activeHookImpl;

        if (event == EVENT_SYSTEM_FOREGROUND) {
            self->refreshAll(true, hwnd);
            return;
        }

        if (event == EVENT_OBJECT_NAMECHANGE && idObject == OBJID_WINDOW && idChild == CHILDID_SELF) {
            if (!hwnd || hwnd != GetForegroundWindow()) return;

            // Rate-limit frequent title updates (e.g., YouTube/video players/browsers)
            uint64_t nowMs = GetTickCount64();
            if (hwnd == self->lastNameHwnd && (nowMs - self->lastNameTickMs) < 150) {
                return;
            }
            self->lastNameHwnd = hwnd;
            self->lastNameTickMs = nowMs;

            WorkspaceInfo next;
            std::wstring prevTitle;
            DWORD ignorePidVal = 0;
            ChangeCallback cbCopy;
            {
                std::lock_guard<std::mutex> lock(self->mutex);
                next = self->info;
                prevTitle = self->info.activeTitle;
                ignorePidVal = self->ignoredPid;
                cbCopy = self->onChange;
            }

            self->computeActiveWindow(next, ignorePidVal, hwnd, true);
            bool changed = (next.activeTitle != prevTitle);
            if (changed) {
                {
                    std::lock_guard<std::mutex> lock(self->mutex);
                    self->info = next;
                }
                if (cbCopy) {
                    cbCopy(next);
                }
            }
        }
    }
};

WorkspaceService::WorkspaceService() : impl_(std::make_unique<Impl>()) {}

WorkspaceService::~WorkspaceService() {
    shutdown();
}

bool WorkspaceService::init(ChangeCallback onChange) {
    shutdown();
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->onChange = std::move(onChange);
    }

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (hr == S_OK || hr == S_FALSE) {
        impl_->comOwned = true;
    } else if (hr != RPC_E_CHANGED_MODE) {
        return false;
    }

    impl_->initComInterfaces();

    Impl::s_activeHookImpl = impl_.get();
    impl_->hookFg = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                                    nullptr, Impl::winEventProc, 0, 0,
                                    WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    impl_->hookName = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE,
                                      nullptr, Impl::winEventProc, 0, 0,
                                      WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    impl_->refreshAll(false);
    return true;
}

void WorkspaceService::shutdown() {
    if (!impl_) return;
    if (Impl::s_activeHookImpl == impl_.get()) {
        Impl::s_activeHookImpl = nullptr;
    }
    if (impl_->hookFg) {
        UnhookWinEvent(impl_->hookFg);
        impl_->hookFg = nullptr;
    }
    if (impl_->hookName) {
        UnhookWinEvent(impl_->hookName);
        impl_->hookName = nullptr;
    }
    impl_->releaseCom();
    impl_->clearIconCache();
    if (impl_->comOwned) {
        CoUninitialize();
        impl_->comOwned = false;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->onChange = {};
}

void WorkspaceService::refresh() {
    impl_->refreshAll(false);
}

void WorkspaceService::onExplorerRestarted() {
    impl_->initComInterfaces();
    impl_->refreshAll(true);
}

WorkspaceInfo WorkspaceService::getInfo() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->info;
}

int WorkspaceService::getCount() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->info.count;
}

int WorkspaceService::getCurrent() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->info.current;
}

int WorkspaceService::getRealCount() const {
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!impl_->vdmi) {
            impl_->initComInterfaces();
        }
        if (!impl_->vdmi) {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            return impl_->realCount;
        }

        UINT count = 0;
        HRESULT hr = impl_->vdmi->GetCount(&count);
        if (isComDisconnected(hr)) {
            impl_->initComInterfaces();
            continue;
        }
        if (SUCCEEDED(hr)) {
            int real = static_cast<int>(count);
            std::lock_guard<std::mutex> lock(impl_->mutex);
            impl_->realCount = real;
            return real;
        }
        break;
    }

    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->realCount;
}

GUID WorkspaceService::getCurrentDesktopId() const {
    GUID currentId = {};
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!impl_->vdmi) {
            impl_->initComInterfaces();
        }
        if (!impl_->vdmi) return {};

        IVirtualDesktop10* curDesk = nullptr;
        HRESULT hr = impl_->vdmi->GetCurrentDesktop(&curDesk);
        if (isComDisconnected(hr)) {
            impl_->initComInterfaces();
            continue;
        }
        if (SUCCEEDED(hr) && curDesk) {
            HRESULT hrId = curDesk->GetID(&currentId);
            curDesk->Release();
            if (SUCCEEDED(hrId)) {
                return currentId;
            }
        }
        return {};
    }
    return {};
}

std::vector<GUID> WorkspaceService::getDesktopIds() const {
    std::vector<GUID> ids;
    GUID currentId = {};
    bool haveCurrent = false;
    impl_->queryDesktopIds(ids, currentId, haveCurrent);
    return ids;
}

bool WorkspaceService::getWindowDesktopId(HWND hwnd, GUID& outId) const {
    outId = {};
    if (!hwnd || !IsWindow(hwnd)) return false;

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!impl_->vdm) {
            impl_->initComInterfaces();
        }
        if (!impl_->vdm) return false;

        GUID wid = {};
        HRESULT hr = impl_->vdm->GetWindowDesktopId(hwnd, &wid);
        if (isComDisconnected(hr)) {
            impl_->initComInterfaces();
            continue;
        }
        if (SUCCEEDED(hr) && !isNullGuid(wid)) {
            outId = wid;
            return true;
        }
        return false;
    }
    return false;
}

int WorkspaceService::getWindowDesktopIndex(HWND hwnd) const {
    GUID wid = {};
    if (!getWindowDesktopId(hwnd, wid)) return -1;

    std::vector<GUID> desktopIds;
    GUID currentId = {};
    bool haveCurrent = false;
    impl_->queryDesktopIds(desktopIds, currentId, haveCurrent);
    if (desktopIds.empty()) return -1;

    return impl_->findDesktopIndex(desktopIds, wid);
}

bool WorkspaceService::moveWindowToDesktop(HWND hwnd, int index) {
    if (!hwnd || !IsWindow(hwnd) || index < 0) return false;

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!impl_->vdmi || !impl_->viewCol) {
            impl_->initComInterfaces();
        }
        if (!impl_->vdmi || !impl_->viewCol) return false;

        IObjectArray* arr = nullptr;
        HRESULT hr = impl_->vdmi->GetDesktops(&arr);
        if (isComDisconnected(hr)) {
            impl_->initComInterfaces();
            continue;
        }
        if (FAILED(hr) || !arr) return false;

        UINT count = 0;
        arr->GetCount(&count);
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            impl_->realCount = static_cast<int>(count);
        }
        if (static_cast<UINT>(index) >= count) {
            arr->Release();
            return false;
        }

        IVirtualDesktop10* target = nullptr;
        hr = arr->GetAt(static_cast<UINT>(index), kIidVirtualDesktop19044,
                        reinterpret_cast<void**>(&target));
        arr->Release();
        if (isComDisconnected(hr)) {
            impl_->initComInterfaces();
            continue;
        }
        if (FAILED(hr) || !target) return false;

        IUnknown* view = nullptr;
        hr = impl_->viewCol->GetViewForHwnd(hwnd, &view);
        if (isComDisconnected(hr)) {
            target->Release();
            impl_->initComInterfaces();
            continue;
        }
        if (FAILED(hr) || !view) {
            target->Release();
            return false;
        }

        hr = impl_->vdmi->MoveViewToDesktop(view, target);
        view->Release();
        target->Release();
        if (isComDisconnected(hr)) {
            impl_->initComInterfaces();
            continue;
        }
        if (SUCCEEDED(hr)) {
            impl_->refreshAll(true);
            return true;
        }
        return false;
    }
    return false;
}

bool WorkspaceService::moveActiveWindowToDesktop(int index) {
    HWND target = GetForegroundWindow();
    DWORD ignorePidVal = 0;
    HWND cachedActive = nullptr;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        ignorePidVal = impl_->ignoredPid;
        cachedActive = impl_->info.activeHwnd;
    }

    if (target) {
        DWORD pid = 0;
        GetWindowThreadProcessId(target, &pid);
        if (pid == 0 || pid == ignorePidVal || pid == GetCurrentProcessId()) {
            target = cachedActive;
        }
    } else {
        target = cachedActive;
    }

    if (!target || !IsWindow(target)) return false;

    std::wstring cls = getWindowClassName(target);
    if (isIgnoredShellClass(cls)) return false;

    return moveWindowToDesktop(target, index);
}

bool WorkspaceService::isWindowCloakedForDesktop(HWND hwnd) const {
    if (!hwnd || !IsWindow(hwnd)) return false;
    DWORD cloaked = 0;
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
        return false;
    }
    return (cloaked & DWM_CLOAKED_SHELL) != 0;
}

void WorkspaceService::setMinDisplayedCount(int minCount) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->minDisplayedCount = std::max(1, minCount);
}

void WorkspaceService::setIgnoredProcessId(DWORD pid) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->ignoredPid = pid;
}

bool WorkspaceService::switchTo(int index) {
    if (index < 0) return false;

    int realCount = getRealCount();
    if (realCount <= 0 || index >= realCount) {
        return false;
    }

    bool switchedViaCom = false;
    int curIdx = 0;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        curIdx = impl_->info.current;
    }

    if (!impl_->vdmi) {
        impl_->initComInterfaces();
    }

    if (impl_->vdmi) {
        IObjectArray* arr = nullptr;
        HRESULT hr = impl_->vdmi->GetDesktops(&arr);
        if (isComDisconnected(hr)) {
            impl_->initComInterfaces();
            if (impl_->vdmi) hr = impl_->vdmi->GetDesktops(&arr);
        }
        if (SUCCEEDED(hr) && arr) {
            UINT count = 0;
            arr->GetCount(&count);
            {
                std::lock_guard<std::mutex> lock(impl_->mutex);
                impl_->realCount = static_cast<int>(count);
            }
            if (static_cast<UINT>(index) >= count) {
                arr->Release();
                return false;
            }
            IVirtualDesktop10* target = nullptr;
            if (SUCCEEDED(arr->GetAt(static_cast<UINT>(index), kIidVirtualDesktop19044,
                                     reinterpret_cast<void**>(&target))) && target) {
                if (SUCCEEDED(impl_->vdmi->SwitchDesktop(target))) {
                    switchedViaCom = true;
                }
                target->Release();
            }
            arr->Release();
        }
    }

    if (!switchedViaCom) {
        int delta = index - curIdx;
        if (delta == 0) return true;
        int steps = delta > 0 ? delta : -delta;
        bool right = delta > 0;
        for (int i = 0; i < steps && i < 16; ++i) {
            sendDesktopArrowKey(right);
        }
    }

    impl_->refreshAll(true);
    return true;
}

bool WorkspaceService::cycle(int delta) {
    if (delta == 0) return true;
    WorkspaceInfo snap = getInfo();
    int count = std::max(1, getRealCount());
    int target = ((snap.current + delta) % count + count) % count;
    return switchTo(target);
}

bool WorkspaceService::createDesktop() {
    if (!impl_->vdmi) {
        impl_->initComInterfaces();
    }
    if (!impl_->vdmi) return false;

    IVirtualDesktop10* newDesk = nullptr;
    HRESULT hr = impl_->vdmi->CreateDesktopW(&newDesk);
    if (isComDisconnected(hr)) {
        impl_->initComInterfaces();
        if (impl_->vdmi) hr = impl_->vdmi->CreateDesktopW(&newDesk);
    }
    if (SUCCEEDED(hr) && newDesk) {
        newDesk->Release();
        impl_->refreshAll(true);
        return true;
    }
    return false;
}

bool WorkspaceService::pinWindowToAllDesktops(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    if (!impl_->viewCol || !impl_->pinnedApps) {
        impl_->initComInterfaces();
    }
    if (!impl_->viewCol || !impl_->pinnedApps) return false;

    IUnknown* view = nullptr;
    HRESULT hr = impl_->viewCol->GetViewForHwnd(hwnd, &view);
    if (isComDisconnected(hr)) {
        impl_->initComInterfaces();
        if (impl_->viewCol) hr = impl_->viewCol->GetViewForHwnd(hwnd, &view);
    }
    if (FAILED(hr) || !view) return false;

    BOOL already = FALSE;
    impl_->pinnedApps->IsViewPinned(view, &already);
    bool ok = true;
    if (!already) {
        ok = SUCCEEDED(impl_->pinnedApps->PinView(view));
    }
    view->Release();
    return ok;
}

bool WorkspaceService::unpinWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    if (!impl_->viewCol || !impl_->pinnedApps) return false;

    IUnknown* view = nullptr;
    if (FAILED(impl_->viewCol->GetViewForHwnd(hwnd, &view)) || !view) return false;
    HRESULT hr = impl_->pinnedApps->UnpinView(view);
    view->Release();
    return SUCCEEDED(hr);
}

bool WorkspaceService::isWindowPinned(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    if (!impl_->viewCol || !impl_->pinnedApps) {
        impl_->initComInterfaces();
    }
    if (!impl_->viewCol || !impl_->pinnedApps) return false;

    IUnknown* view = nullptr;
    if (FAILED(impl_->viewCol->GetViewForHwnd(hwnd, &view)) || !view) return false;
    BOOL pinned = FALSE;
    HRESULT hr = impl_->pinnedApps->IsViewPinned(view, &pinned);
    view->Release();
    return SUCCEEDED(hr) && pinned != FALSE;
}

bool WorkspaceService::checkDesktopChangedAndNotify() {
    int prevCurrent = 0;
    int prevCount = 0;
    DWORD ignorePidVal = 0;
    int minDisp = 1;
    ChangeCallback cbCopy;
    WorkspaceInfo next;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        prevCurrent = impl_->info.current;
        prevCount = impl_->info.count;
        ignorePidVal = impl_->ignoredPid;
        minDisp = impl_->minDisplayedCount;
        next = impl_->info;
        cbCopy = impl_->onChange;
    }

    std::vector<GUID> desktopIds;
    GUID currentId = {};
    bool haveCurrent = false;
    impl_->queryDesktopIds(desktopIds, currentId, haveCurrent);

    if (desktopIds.empty()) return false;

    int newCount = std::max(static_cast<int>(desktopIds.size()), minDisp);
    int newCurrent = prevCurrent;
    if (haveCurrent) {
        int idx = impl_->findDesktopIndex(desktopIds, currentId);
        if (idx >= 0) newCurrent = idx;
    }

    if (newCount == prevCount && newCurrent == prevCurrent) {
        return false;
    }

    impl_->computeDesktopState(next, ignorePidVal, minDisp);
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->info = next;
    }
    if (cbCopy) cbCopy(next);
    return true;
}

std::vector<WindowItem> WorkspaceService::enumerateWindows() {
    std::vector<GUID> desktopIds;
    GUID currentId = {};
    bool haveCurrent = false;
    impl_->queryDesktopIds(desktopIds, currentId, haveCurrent);

    int currentDesktopIdx = 0;
    if (haveCurrent) {
        int found = impl_->findDesktopIndex(desktopIds, currentId);
        if (found >= 0) currentDesktopIdx = found;
    }

    DWORD ignorePidVal = 0;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        ignorePidVal = impl_->ignoredPid;
    }

    HWND fg = GetForegroundWindow();

    struct EnumWinCtx {
        Impl* self;
        const std::vector<GUID>* desktopIds;
        int currentDesktopIdx;
        DWORD ignorePid;
        HWND fg;
        std::vector<WindowItem> items;
    } ctx{ impl_.get(), &desktopIds, currentDesktopIdx, ignorePidVal, fg, {} };

    // EnumWindows walks top-level windows in Z-order (MRU Alt+Tab order!).
    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<EnumWinCtx*>(lParam);
        if (!isBaseAppWindow(hwnd, c->ignorePid)) return TRUE;

        DWORD cloaked = 0;
        bool hasCloaked = SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)));

        int deskIdx = c->currentDesktopIdx;
        bool onValidDesktop = false;
        if (c->self->vdm && !c->desktopIds->empty()) {
            GUID wid = {};
            if (SUCCEEDED(c->self->vdm->GetWindowDesktopId(hwnd, &wid)) && !isNullGuid(wid)) {
                int idx = c->self->findDesktopIndex(*c->desktopIds, wid);
                if (idx >= 0) {
                    deskIdx = idx;
                    onValidDesktop = true;
                }
            }
        }

        // CRITICAL for Win10 Virtual Desktops: windows on OTHER desktops have
        // DWMWA_CLOAKED == DWM_CLOAKED_SHELL (2). Include them when mapped to a real desktop!
        if (hasCloaked && cloaked != 0) {
            if (cloaked != DWM_CLOAKED_SHELL || !onValidDesktop) {
                return TRUE;
            }
        }

        wchar_t titleBuf[512] = {};
        int titleLen = GetWindowTextW(hwnd, titleBuf, 511);
        if (titleLen <= 0) return TRUE;

        std::wstring exePath = c->self->queryExePath(hwnd);
        std::wstring exeName = exePath;
        size_t slash = exeName.find_last_of(L"\\/");
        if (slash != std::wstring::npos) exeName = exeName.substr(slash + 1);

        WindowItem item;
        item.hwnd = hwnd;
        item.title.assign(titleBuf, titleLen);
        item.exePath = exePath;
        item.appName = friendlyAppNameFromExe(exeName);
        if (item.appName.empty()) item.appName = L"App";
        item.iconHandle = c->self->getIconFastForWindow(hwnd, exePath, false);
        item.desktopIndex = deskIdx;
        item.isCurrentDesktop = (deskIdx == c->currentDesktopIdx);
        item.minimized = (IsIconic(hwnd) != FALSE);
        item.active = (hwnd == c->fg);

        c->items.push_back(std::move(item));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    return ctx.items;
}

bool WorkspaceService::activateWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;

    // 1. If window lives on another Virtual Desktop, switch to that desktop first!
    std::vector<GUID> desktopIds;
    GUID currentId = {};
    bool haveCurrent = false;
    impl_->queryDesktopIds(desktopIds, currentId, haveCurrent);

    if (impl_->vdm && !desktopIds.empty()) {
        GUID wid = {};
        if (SUCCEEDED(impl_->vdm->GetWindowDesktopId(hwnd, &wid)) && !isNullGuid(wid)) {
            int targetIdx = impl_->findDesktopIndex(desktopIds, wid);
            int curIdx = haveCurrent ? impl_->findDesktopIndex(desktopIds, currentId) : -1;
            if (targetIdx >= 0 && targetIdx != curIdx) {
                switchTo(targetIdx);
            }
        }
    }

    // 2. Restore if minimized.
    if (IsIconic(hwnd)) {
        ShowWindowAsync(hwnd, SW_RESTORE);
    }

    // 3. Activate reliably (brief AttachThreadInput fallback if foreground lock resists).
    if (SetForegroundWindow(hwnd)) {
        BringWindowToTop(hwnd);
        return true;
    }

    HWND curFg = GetForegroundWindow();
    DWORD curTid = GetCurrentThreadId();
    DWORD fgTid = curFg ? GetWindowThreadProcessId(curFg, nullptr) : 0;
    DWORD targetTid = GetWindowThreadProcessId(hwnd, nullptr);

    bool attachedFg = (fgTid && fgTid != curTid) ? (AttachThreadInput(curTid, fgTid, TRUE) != FALSE) : false;
    bool attachedTarget = (targetTid && targetTid != curTid && targetTid != fgTid)
                              ? (AttachThreadInput(curTid, targetTid, TRUE) != FALSE)
                              : false;

    bool ok = (SetForegroundWindow(hwnd) != FALSE);
    BringWindowToTop(hwnd);

    if (attachedTarget) AttachThreadInput(curTid, targetTid, FALSE);
    if (attachedFg) AttachThreadInput(curTid, fgTid, FALSE);
    return ok;
}

bool WorkspaceService::closeWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    return PostMessageW(hwnd, WM_CLOSE, 0, 0) != FALSE;
}

bool WorkspaceService::isDesktopFocused() const {
    HWND fg = GetForegroundWindow();
    if (!fg) return true;
    std::wstring cls = getWindowClassName(fg);
    if (cls == L"Progman" || cls == L"WorkerW" || cls == L"SHELLDLL_DefView") {
        return true;
    }
    return false;
}

std::wstring WorkspaceService::getExecutablePath(HWND hwnd) const {
    if (!hwnd || !IsWindow(hwnd)) return {};
    return impl_->queryExePath(hwnd);
}

bool WorkspaceService::focusOrCycleAppByPath(const std::wstring& exeOrPath) {
    if (exeOrPath.empty()) return false;

    auto toLower = [](std::wstring s) {
        std::transform(s.begin(), s.end(), s.begin(), ::towlower);
        return s;
    };
    auto baseName = [](const std::wstring& p) {
        size_t slash = p.find_last_of(L"\\/");
        return slash != std::wstring::npos ? p.substr(slash + 1) : p;
    };

    std::wstring targetPath = exeOrPath;
    std::wstring targetLower = toLower(targetPath);

    // Resolve .lnk target path if needed so Dock shortcuts match running exe windows.
    if (targetLower.size() > 4 && targetLower.substr(targetLower.size() - 4) == L".lnk") {
        IShellLinkW* psl = nullptr;
        IPersistFile* ppf = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&psl))) && psl) {
            if (SUCCEEDED(psl->QueryInterface(IID_PPV_ARGS(&ppf))) && ppf) {
                if (SUCCEEDED(ppf->Load(exeOrPath.c_str(), STGM_READ))) {
                    wchar_t tbuf[MAX_PATH * 2] = {};
                    if (SUCCEEDED(psl->GetPath(tbuf, MAX_PATH * 2, nullptr, SLGP_RAWPATH)) && tbuf[0]) {
                        targetPath = tbuf;
                        targetLower = toLower(targetPath);
                    }
                }
                ppf->Release();
            }
            psl->Release();
        }
    }

    // Special case: Windows Settings URI isn't matched by a plain exe path cleanly
    // unless ApplicationFrameWindow matches; let caller launch ms-settings: directly.
    if (targetLower.rfind(L"ms-settings:", 0) == 0) {
        return false;
    }

    std::wstring targetBase = toLower(baseName(targetPath));
    // Alias wt.exe -> windowsterminal.exe
    bool matchTerminalAlias = (targetBase == L"wt.exe");

    auto wins = enumerateWindows();
    std::vector<WindowItem> matches;
    for (const auto& w : wins) {
        std::wstring wBase = toLower(baseName(w.exePath));
        std::wstring wPath = toLower(w.exePath);
        bool hit = (!targetBase.empty() && wBase == targetBase) ||
                   (!targetLower.empty() && wPath == targetLower) ||
                   (matchTerminalAlias && wBase == L"windowsterminal.exe");
        if (hit) {
            matches.push_back(w);
        }
    }

    if (matches.empty()) return false;

    HWND fg = GetForegroundWindow();
    HWND pick = matches[0].hwnd;
    if (matches.size() > 1) {
        for (size_t i = 0; i < matches.size(); ++i) {
            if (matches[i].hwnd == fg) {
                pick = matches[(i + 1) % matches.size()].hwnd;
                break;
            }
        }
    }

    return activateWindow(pick);
}

} // namespace winlite

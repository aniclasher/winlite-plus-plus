#include "taskbar_hook_ipc.hpp"

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>

#include <atomic>
#include <cstring>
#include <cwchar>

namespace {

using namespace winlite::hook_ipc;

constexpr UINT_PTR kTraySubclassId    = 0x574C5050; // "WLPP"
constexpr UINT_PTR kProgmanSubclassId = 0x574C504D; // "WLPM"

constexpr ULONGLONG kWinTapDebounceMs = 100;
constexpr ULONGLONG kAltTabDebounceMs = 35;

// Verified Windows 10 RS1-22H2 (14393-19045) ImmersiveLauncher COM GUIDs
// (matches Open-Shell StartMenuDLL.cpp:235-242 and ExplorerPatcher StartMenu.h:31-41).
constexpr CLSID kClsidImmersiveShell = {
    0xc2f03a33, 0x21f5, 0x47fa, { 0xb4, 0xbb, 0x15, 0x63, 0x62, 0xa2, 0xf2, 0x39 }
};
constexpr GUID kSidImmersiveLauncher = {
    0x6f86e01c, 0xc649, 0x4d61, { 0xbe, 0x23, 0xf1, 0x32, 0x2d, 0xde, 0xca, 0x9d }
};
constexpr GUID kIidIImmersiveLauncher10RS = {
    0xd8d60399, 0xa0f1, 0xf987, { 0x55, 0x51, 0x32, 0x1f, 0xd1, 0xb4, 0x98, 0x64 }
};
constexpr GUID kIidServiceProvider = {
    0x6d5140c1, 0x7436, 0x11ce, { 0x80, 0x34, 0x00, 0xaa, 0x00, 0x60, 0x09, 0xfa }
};

// IImmersiveLauncher10RS inherits IUnknown (slots 0..2); slot 3 is ShowStartView(int method, int flags).
constexpr size_t kShowStartViewVtblIndex = 3;

struct IServiceProviderMin : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE QueryService(REFGUID guidService, REFIID riid, void** ppvObject) = 0;
};

using ShowStartViewFn      = HRESULT(STDMETHODCALLTYPE*)(void* pThis, int method, int flags);
using CreateRectRgnFn      = HRGN(WINAPI*)(int, int, int, int);
using DeleteObjectFn       = BOOL(WINAPI*)(HGDIOBJ);
using CreateCompatibleDCFn = HDC(WINAPI*)(HDC);
using DeleteDCFn           = BOOL(WINAPI*)(HDC);
using GetObjectWFn         = int(WINAPI*)(HANDLE, int, LPVOID);
using GetDIBitsFn          = int(WINAPI*)(HDC, HBITMAP, UINT, UINT, LPVOID, LPBITMAPINFO, UINT);
using RtlGetVersionFn      = LONG(WINAPI*)(OSVERSIONINFOW*);

UINT g_cmdMsg = 0;
UINT g_winTapMsg = 0;
UINT g_altTabMsg = 0;
HMODULE g_selfModule = nullptr;

SRWLOCK g_shmLock = SRWLOCK_INIT;
HANDLE g_shmHandle = nullptr;
TaskbarHookShm* g_shm = nullptr;

CreateRectRgnFn      g_createRectRgn      = nullptr;
DeleteObjectFn       g_deleteObject       = nullptr;
CreateCompatibleDCFn g_createCompatibleDC = nullptr;
DeleteDCFn           g_deleteDC           = nullptr;
GetObjectWFn         g_getObjectW         = nullptr;
GetDIBitsFn          g_getDIBits          = nullptr;
std::atomic<bool> g_gdiResolved{ false };

std::atomic<LONG>      g_subclassCount{ 0 };
std::atomic<ULONGLONG> g_lastWinTapMs{ 0 };
std::atomic<ULONGLONG> g_lastAltTabMs{ 0 };
std::atomic<bool>      g_selfPinned{ false };

std::atomic<bool>            g_launcherHookInstalled{ false };
std::atomic<void**>          g_launcherVtableSlot{ nullptr };
std::atomic<ShowStartViewFn> g_origShowStartView{ nullptr };
std::atomic<LONG>            g_inShowStartView{ 0 };

thread_local bool t_inHide = false;

LRESULT CALLBACK ProgmanSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                     UINT_PTR uIdSubclass, DWORD_PTR dwRefData);

// Pin this DLL inside explorer.exe before registering any subclass proc or COM vtable
// hook. If the host crashes/is killed without sending wp==2, Windows unhooks WH_CALLWNDPROC
// and WH_GETMESSAGE automatically; without pinning, the DLL unmaps while Explorer still
// holds pointers to ProgmanSubclassProc/TraySubclassProc/HookedShowStartView -> 0xc0000005.
// Must NEVER be called from DllMain.
bool ensureSelfPinned() {
    if (g_selfPinned.load(std::memory_order_acquire)) return true;
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&ProgmanSubclassProc), &pinned) || !pinned) {
        return false;
    }
    g_selfPinned.store(true, std::memory_order_release);
    return true;
}

void logDiag(const wchar_t* msg) {
    if (!msg) return;
    OutputDebugStringW(msg);
}

void logDiagFlagged(const wchar_t* msg) {
    AcquireSRWLockShared(&g_shmLock);
    const bool enabled = (g_shm && g_shm->diagnosticsLog != 0);
    ReleaseSRWLockShared(&g_shmLock);
    if (enabled) {
        logDiag(msg);
    }
}

void ensureRegisteredMessages() {
    if (g_cmdMsg == 0) {
        g_cmdMsg = RegisterWindowMessageW(kHookCmdMsgName);
    }
    if (g_winTapMsg == 0) {
        g_winTapMsg = RegisterWindowMessageW(kWinTapMsgName);
    }
    if (g_altTabMsg == 0) {
        g_altTabMsg = RegisterWindowMessageW(kAltTabMsgName);
    }
}

void ensureGdiProcs() {
    if (g_gdiResolved.load(std::memory_order_acquire)) return;
    HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
    if (!gdi) {
        gdi = LoadLibraryW(L"gdi32.dll");
    }
    if (gdi) {
        FARPROC pCreate      = GetProcAddress(gdi, "CreateRectRgn");
        FARPROC pDelete      = GetProcAddress(gdi, "DeleteObject");
        FARPROC pCreateDC    = GetProcAddress(gdi, "CreateCompatibleDC");
        FARPROC pDeleteDC    = GetProcAddress(gdi, "DeleteDC");
        FARPROC pGetObjectW  = GetProcAddress(gdi, "GetObjectW");
        FARPROC pGetDIBits   = GetProcAddress(gdi, "GetDIBits");
        std::memcpy(&g_createRectRgn, &pCreate, sizeof(g_createRectRgn));
        std::memcpy(&g_deleteObject, &pDelete, sizeof(g_deleteObject));
        std::memcpy(&g_createCompatibleDC, &pCreateDC, sizeof(g_createCompatibleDC));
        std::memcpy(&g_deleteDC, &pDeleteDC, sizeof(g_deleteDC));
        std::memcpy(&g_getObjectW, &pGetObjectW, sizeof(g_getObjectW));
        std::memcpy(&g_getDIBits, &pGetDIBits, sizeof(g_getDIBits));
        g_gdiResolved.store(true, std::memory_order_release);
    }
}

bool isToolbarWindowInThisProcess(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId()) return false;
    wchar_t cls[64] = {};
    int len = GetClassNameW(hwnd, cls, 63);
    return len > 0 && wcscmp(cls, L"ToolbarWindow32") == 0;
}

bool extractIconToBgra(HICON hIcon, uint8_t* outBgra, int32_t& outW, int32_t& outH) {
    outW = 0;
    outH = 0;
    if (!hIcon || !outBgra) return false;
    ensureGdiProcs();
    if (!g_createCompatibleDC || !g_deleteDC || !g_getObjectW || !g_getDIBits || !g_deleteObject) {
        return false;
    }

    ICONINFO ii{};
    if (!GetIconInfo(hIcon, &ii)) return false;

    HDC memDc = g_createCompatibleDC(nullptr);
    bool ok = false;

    if (memDc) {
        if (ii.hbmColor) {
            BITMAP bm{};
            if (g_getObjectW(ii.hbmColor, sizeof(bm), &bm) != 0 &&
                bm.bmWidth > 0 && bm.bmHeight > 0 &&
                bm.bmWidth <= kMaxTrayIconDim && bm.bmHeight <= kMaxTrayIconDim) {
                const int w = bm.bmWidth;
                const int h = bm.bmHeight;
                const size_t byteCount = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;

                BITMAPINFO bi{};
                bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bi.bmiHeader.biWidth = w;
                bi.bmiHeader.biHeight = -h; // top-down
                bi.bmiHeader.biPlanes = 1;
                bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;

                if (g_getDIBits(memDc, ii.hbmColor, 0, static_cast<UINT>(h), outBgra, &bi, DIB_RGB_COLORS) > 0) {
                    bool hasAlpha = false;
                    const size_t pxCount = static_cast<size_t>(w) * static_cast<size_t>(h);
                    for (size_t i = 0; i < pxCount; ++i) {
                        if (outBgra[i * 4 + 3] != 0) {
                            hasAlpha = true;
                            break;
                        }
                    }

                    // Legacy non-alpha color icons store transparency in hbmMask (white = transparent).
                    if (!hasAlpha && ii.hbmMask) {
                        BITMAP maskBm{};
                        if (g_getObjectW(ii.hbmMask, sizeof(maskBm), &maskBm) != 0 &&
                            maskBm.bmWidth == w && maskBm.bmHeight >= h) {
                            auto* maskBuf = static_cast<uint8_t*>(HeapAlloc(GetProcessHeap(), 0, byteCount));
                            if (maskBuf) {
                                if (g_getDIBits(memDc, ii.hbmMask, 0, static_cast<UINT>(h), maskBuf, &bi, DIB_RGB_COLORS) > 0) {
                                    for (size_t i = 0; i < pxCount; ++i) {
                                        outBgra[i * 4 + 3] = (maskBuf[i * 4] == 0) ? 0xFF : 0x00;
                                    }
                                }
                                HeapFree(GetProcessHeap(), 0, maskBuf);
                            }
                        }
                    }

                    outW = w;
                    outH = h;
                    ok = true;
                }
            }
        } else if (ii.hbmMask) {
            // Monochrome icon: top half is AND mask, bottom half is XOR mask.
            BITMAP bm{};
            if (g_getObjectW(ii.hbmMask, sizeof(bm), &bm) != 0 &&
                bm.bmWidth > 0 && bm.bmHeight >= 2 && (bm.bmHeight % 2) == 0) {
                const int w = bm.bmWidth;
                const int h = bm.bmHeight / 2;
                if (w <= kMaxTrayIconDim && h <= kMaxTrayIconDim) {
                    const size_t fullBytes = static_cast<size_t>(w) * static_cast<size_t>(bm.bmHeight) * 4u;
                    auto* maskBuf = static_cast<uint8_t*>(HeapAlloc(GetProcessHeap(), 0, fullBytes));
                    if (maskBuf) {
                        BITMAPINFO bi{};
                        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                        bi.bmiHeader.biWidth = w;
                        bi.bmiHeader.biHeight = -bm.bmHeight; // top-down
                        bi.bmiHeader.biPlanes = 1;
                        bi.bmiHeader.biBitCount = 32;
                        bi.bmiHeader.biCompression = BI_RGB;

                        if (g_getDIBits(memDc, ii.hbmMask, 0, static_cast<UINT>(bm.bmHeight),
                                        maskBuf, &bi, DIB_RGB_COLORS) > 0) {
                            const size_t pxCount = static_cast<size_t>(w) * static_cast<size_t>(h);
                            const uint8_t* andPx = maskBuf;
                            const uint8_t* xorPx = maskBuf + pxCount * 4u;
                            for (size_t i = 0; i < pxCount; ++i) {
                                const bool andBit = (andPx[i * 4] != 0);
                                const bool xorBit = (xorPx[i * 4] != 0);
                                uint8_t* dst = outBgra + i * 4u;
                                if (!andBit && !xorBit) {
                                    dst[0] = dst[1] = dst[2] = 0; dst[3] = 255;
                                } else if (!andBit && xorBit) {
                                    dst[0] = dst[1] = dst[2] = 255; dst[3] = 255;
                                } else {
                                    dst[0] = dst[1] = dst[2] = 0; dst[3] = 0;
                                }
                            }
                            outW = w;
                            outH = h;
                            ok = true;
                        }
                        HeapFree(GetProcessHeap(), 0, maskBuf);
                    }
                }
            }
        }
        g_deleteDC(memDc);
    }

    if (ii.hbmColor) g_deleteObject(ii.hbmColor);
    if (ii.hbmMask) g_deleteObject(ii.hbmMask);
    return ok;
}

bool isHostAlive();

void handleReadTrayIcon(LPARAM reqSeqParam) {
    if (!isHostAlive()) return;
    const LONG seq = static_cast<LONG>(reqSeqParam);
    if (seq <= 0) return;

    // Open/map per request so host restarts never leave stale mappings in Explorer.
    HANDLE hMap = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, kTrayIconShmName);
    if (!hMap) return;

    auto* shm = static_cast<TrayIconShm*>(
        MapViewOfFile(hMap, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(TrayIconShm)));
    if (!shm) {
        CloseHandle(hMap);
        return;
    }

    bool ok = false;
    if (shm->version == kTrayIconShmVersion &&
        shm->size == sizeof(TrayIconShm) &&
        InterlockedCompareExchange(&shm->requestSeq, 0, 0) == seq) {
        HWND tb = reinterpret_cast<HWND>(static_cast<uintptr_t>(shm->toolbarHwnd));
        const int32_t iBitmap = shm->iBitmap;
        if (iBitmap >= 0 && isToolbarWindowInThisProcess(tb)) {
            auto himl = reinterpret_cast<HIMAGELIST>(SendMessageW(tb, TB_GETIMAGELIST, 0, 0));
            if (himl) {
                const int count = ImageList_GetImageCount(himl);
                if (iBitmap < count) {
                    HICON hIcon = ImageList_GetIcon(himl, iBitmap, ILD_TRANSPARENT);
                    if (hIcon) {
                        int32_t w = 0;
                        int32_t h = 0;
                        if (extractIconToBgra(hIcon, shm->bgra, w, h)) {
                            shm->width = w;
                            shm->height = h;
                            ok = true;
                        }
                        DestroyIcon(hIcon);
                    }
                }
            }
        }
        InterlockedExchange(&shm->status, ok ? kTrayIconStatusOk : kTrayIconStatusError);
        InterlockedExchange(&shm->responseSeq, seq);
    }

    UnmapViewOfFile(shm);
    CloseHandle(hMap);
}

bool isPrimaryTrayWindow(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[64] = {};
    int len = GetClassNameW(hwnd, cls, 63);
    return len > 0 && wcscmp(cls, L"Shell_TrayWnd") == 0;
}

bool isTaskbarWindow(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[64] = {};
    int len = GetClassNameW(hwnd, cls, 63);
    if (len <= 0) return false;
    return wcscmp(cls, L"Shell_TrayWnd") == 0 ||
           wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

bool isProgmanWindow(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[64] = {};
    int len = GetClassNameW(hwnd, cls, 63);
    return len > 0 && wcscmp(cls, L"Progman") == 0;
}

bool isWin10RSBuild() {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return false;
    FARPROC raw = GetProcAddress(ntdll, "RtlGetVersion");
    RtlGetVersionFn fn = nullptr;
    std::memcpy(&fn, &raw, sizeof(fn));
    if (!fn) return false;
    OSVERSIONINFOW ovi = {};
    ovi.dwOSVersionInfoSize = sizeof(ovi);
    if (fn(&ovi) != 0) return false;
    // Windows 10 RS1 (14393) through 22H2 (19045).
    // Windows 11 (22000+) uses a different Start/hotkey path (ShellRegisterHotKey).
    return ovi.dwMajorVersion == 10 &&
           ovi.dwBuildNumber >= 14393 &&
           ovi.dwBuildNumber <= 19045;
}

bool isAddressInTwinUi(const void* addr) {
    if (!addr) return false;
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(addr), &mod) || !mod) {
        return false;
    }
    wchar_t path[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(mod, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return false;
    const wchar_t* base = wcsrchr(path, L'\\');
    base = base ? (base + 1) : path;
    return _wcsicmp(base, L"twinui.pcshell.dll") == 0 ||
           _wcsicmp(base, L"twinui.dll") == 0;
}

bool ensureShmMapped() {
    AcquireSRWLockShared(&g_shmLock);
    const bool already = (g_shm != nullptr);
    ReleaseSRWLockShared(&g_shmLock);
    if (already) return true;

    AcquireSRWLockExclusive(&g_shmLock);
    if (g_shm) {
        ReleaseSRWLockExclusive(&g_shmLock);
        return true;
    }
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, kShmName);
    if (!h) {
        ReleaseSRWLockExclusive(&g_shmLock);
        return false;
    }
    auto* p = static_cast<TaskbarHookShm*>(MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(TaskbarHookShm)));
    if (!p) {
        CloseHandle(h);
        ReleaseSRWLockExclusive(&g_shmLock);
        return false;
    }
    g_shmHandle = h;
    g_shm = p;
    ReleaseSRWLockExclusive(&g_shmLock);
    return true;
}

void releaseShm() {
    AcquireSRWLockExclusive(&g_shmLock);
    if (g_shm) {
        UnmapViewOfFile(g_shm);
        g_shm = nullptr;
    }
    if (g_shmHandle) {
        CloseHandle(g_shmHandle);
        g_shmHandle = nullptr;
    }
    ReleaseSRWLockExclusive(&g_shmLock);
}

void releaseShmIfUnused() {
    if (g_subclassCount.load(std::memory_order_acquire) <= 0 &&
        !g_launcherHookInstalled.load(std::memory_order_acquire)) {
        releaseShm();
    }
}

bool readShmState(bool& suppress, DWORD& hostPid, bool& diag) {
    suppress = false;
    hostPid = 0;
    diag = false;
    if (!ensureShmMapped()) return false;
    AcquireSRWLockShared(&g_shmLock);
    if (g_shm) {
        suppress = (g_shm->suppressTaskbar != 0 && g_shm->unloadFlag == 0);
        hostPid = g_shm->hostPid;
        diag = (g_shm->diagnosticsLog != 0);
    }
    ReleaseSRWLockShared(&g_shmLock);
    return true;
}

bool isProcessAliveByPid(DWORD pid) {
    if (pid == 0) return false;
    HANDLE hProc = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (hProc) {
        DWORD wr = WaitForSingleObject(hProc, 0);
        CloseHandle(hProc);
        return wr == WAIT_TIMEOUT;
    }
    if (GetLastError() == ERROR_ACCESS_DENIED) {
        // Medium IL Explorer cannot open a High IL process with SYNCHRONIZE;
        // PROCESS_QUERY_LIMITED_INFORMATION succeeds across integrity levels.
        hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (hProc) {
            DWORD exitCode = 0;
            BOOL ok = GetExitCodeProcess(hProc, &exitCode);
            CloseHandle(hProc);
            return ok && exitCode == STILL_ACTIVE;
        }
    }
    return false;
}

bool isHostAlive() {
    // Primary check: alive event exists solely while winlite-pp.exe holds its handle open.
    // If the shell crashes or is force-killed, the kernel closes it immediately.
    HANDLE hAlive = OpenEventW(SYNCHRONIZE, FALSE, kAliveEventName);
    if (hAlive) {
        CloseHandle(hAlive);
        return true;
    }
    if (GetLastError() == ERROR_ACCESS_DENIED) {
        // Event exists in kernel namespace (e.g. elevated host); host is alive.
        return true;
    }

    // Secondary fallback: verify host process directly via SHM hostPid so transient
    // event-lookup failures never spuriously unsubclass and flash the native taskbar.
    if (ensureShmMapped()) {
        DWORD pid = 0;
        LONG unload = 1;
        AcquireSRWLockShared(&g_shmLock);
        if (g_shm) {
            unload = g_shm->unloadFlag;
            pid = g_shm->hostPid;
        }
        ReleaseSRWLockShared(&g_shmLock);
        if (unload == 0) {
            return isProcessAliveByPid(pid);
        }
    }
    return false;
}

bool isSuppressActive() {
    bool suppress = false;
    DWORD pid = 0;
    bool diag = false;
    if (!readShmState(suppress, pid, diag)) return false;
    return suppress;
}

bool isCustomAltTabActive() {
    if (!ensureShmMapped()) return false;
    bool active = false;
    AcquireSRWLockShared(&g_shmLock);
    if (g_shm) {
        active = (g_shm->customAltTab != 0 && g_shm->unloadFlag == 0);
    }
    ReleaseSRWLockShared(&g_shmLock);
    return active;
}

bool isShellAltTabTargetWindow(HWND hwnd) {
    if (!hwnd) return true; // Thread-targeted hotkey / system command
    wchar_t cls[64] = {};
    int len = GetClassNameW(hwnd, cls, 63);
    if (len <= 0) return false;
    return wcscmp(cls, L"Shell_TrayWnd") == 0 ||
           wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
           wcscmp(cls, L"Progman") == 0 ||
           wcscmp(cls, L"ApplicationManager_DesktopShellWindow") == 0 ||
           wcscmp(cls, L"ForegroundStaging") == 0 ||
           wcscmp(cls, L"MultitaskingViewFrame") == 0 ||
           wcscmp(cls, L"TaskSwitcherWnd") == 0 ||
           wcscmp(cls, L"TaskSwitcherOverlayWnd") == 0;
}

void postAltTabToHost(int delta, bool sticky, WORD sourceTag) {
    ensureRegisteredMessages();
    if (g_altTabMsg == 0) return;

    const ULONGLONG now = GetTickCount64();
    ULONGLONG prev = g_lastAltTabMs.load(std::memory_order_acquire);
    if (prev != 0 && (now - prev) < kAltTabDebounceMs) {
        return;
    }
    if (!g_lastAltTabMs.compare_exchange_strong(prev, now, std::memory_order_acq_rel)) {
        return;
    }

    bool suppress = false;
    DWORD hostPid = 0;
    bool diag = false;
    readShmState(suppress, hostPid, diag);

    HWND host = FindWindowW(kHostMsgClass, nullptr);
    if (!host) {
        if (diag) {
            logDiag(L"[WinLite++ Hook] Alt+Tab intercepted, but WinLitePPMsgWnd not found");
        }
        return;
    }

    if (hostPid != 0) {
        // Explorer holds foreground permission from the shell hotkey; hand it off to WinLite++
        // so the Alt+Tab drawer can take focus even when Task Manager or an admin window was active.
        AllowSetForegroundWindow(hostPid);
    }
    PostMessageW(host, g_altTabMsg,
                 static_cast<WPARAM>(delta),
                 MAKELPARAM(sticky ? 1 : 0, sourceTag));
}

void postWinTapToHost(WPARAM sourceTag) {
    ensureRegisteredMessages();
    if (g_winTapMsg == 0) return;

    const ULONGLONG now = GetTickCount64();
    ULONGLONG prev = g_lastWinTapMs.load(std::memory_order_acquire);
    if (prev != 0 && (now - prev) < kWinTapDebounceMs) {
        return;
    }
    if (!g_lastWinTapMs.compare_exchange_strong(prev, now, std::memory_order_acq_rel)) {
        return;
    }

    bool suppress = false;
    DWORD hostPid = 0;
    bool diag = false;
    readShmState(suppress, hostPid, diag);

    HWND host = FindWindowW(kHostMsgClass, nullptr);
    if (!host) {
        if (diag) {
            logDiag(L"[WinLite++ Hook] Win tap intercepted, but WinLitePPMsgWnd not found");
        }
        return;
    }

    if (hostPid != 0) {
        // Explorer is permitted to grant foreground activation right after Win/Ctrl+Esc.
        AllowSetForegroundWindow(hostPid);
    }
    PostMessageW(host, g_winTapMsg, sourceTag, 0);
}

// ============================================================================
// Layer 2: Windows 10 IImmersiveLauncher10RS::ShowStartView vtable hook
// ============================================================================

HRESULT STDMETHODCALLTYPE HookedShowStartView(void* pThis, int method, int flags) {
    g_inShowStartView.fetch_add(1, std::memory_order_acq_rel);
    ShowStartViewFn orig = g_origShowStartView.load(std::memory_order_acquire);

    HRESULT hr = S_OK;
    if (isHostAlive() && isSuppressActive()) {
        logDiagFlagged(L"[WinLite++ Hook] Suppressed IImmersiveLauncher10RS::ShowStartView");
        postWinTapToHost(kTapSourceShowStartView);
        hr = S_OK;
    } else if (orig) {
        hr = orig(pThis, method, flags);
    }

    g_inShowStartView.fetch_sub(1, std::memory_order_acq_rel);
    return hr;
}

bool replacePointerAtomic(void** slot, void* newPtr, void** outOldPtr) {
    if (!slot) return false;
    DWORD oldProt = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
        return false;
    }
    void* oldVal = InterlockedExchangePointer(slot, newPtr);
    DWORD unused = 0;
    VirtualProtect(slot, sizeof(void*), oldProt, &unused);
    if (outOldPtr) *outOldPtr = oldVal;
    return true;
}

void refreshShmIfStale() {
    AcquireSRWLockShared(&g_shmLock);
    const bool hasShm = (g_shm != nullptr);
    const LONG unload = hasShm ? g_shm->unloadFlag : 0;
    const DWORD pid = hasShm ? g_shm->hostPid : 0;
    ReleaseSRWLockShared(&g_shmLock);

    if (hasShm && (unload != 0 || !isProcessAliveByPid(pid))) {
        releaseShm();
        g_lastWinTapMs.store(0, std::memory_order_release);
        g_lastAltTabMs.store(0, std::memory_order_release);
    }
    ensureShmMapped();
}

void installImmersiveLauncherHook() {
    if (g_launcherHookInstalled.load(std::memory_order_acquire)) return;
    if (!ensureSelfPinned()) {
        logDiagFlagged(L"[WinLite++ Hook] Aborting ShowStartView hook: failed to pin DLL");
        return;
    }
    if (!isWin10RSBuild()) {
        logDiagFlagged(L"[WinLite++ Hook] Skipping IImmersiveLauncher10RS vtable hook (non-Win10 RS build)");
        return;
    }

    // Must never be called from DllMain; runs on Explorer's already-initialized Shell_TrayWnd STA thread.
    IServiceProviderMin* sp = nullptr;
    HRESULT hr = CoCreateInstance(kClsidImmersiveShell, nullptr, CLSCTX_LOCAL_SERVER,
                                  kIidServiceProvider, reinterpret_cast<void**>(&sp));
    if (FAILED(hr) || !sp) {
        logDiagFlagged(L"[WinLite++ Hook] CoCreateInstance(CLSID_ImmersiveShell) failed");
        return;
    }

    IUnknown* launcher = nullptr;
    hr = sp->QueryService(kSidImmersiveLauncher, kIidIImmersiveLauncher10RS,
                          reinterpret_cast<void**>(&launcher));
    sp->Release();
    if (FAILED(hr) || !launcher) {
        logDiagFlagged(L"[WinLite++ Hook] QueryService(SID_ImmersiveLauncher) failed");
        return;
    }

    void** vtbl = *reinterpret_cast<void***>(launcher);
    void** slot = vtbl ? &vtbl[kShowStartViewVtblIndex] : nullptr;
    void* curFn = slot ? *slot : nullptr;

    // Never patch a COM proxy/stub (e.g. combase.dll/rpcrt4.dll); only patch real TwinUI code.
    if (!slot || !curFn || curFn == reinterpret_cast<void*>(&HookedShowStartView) || !isAddressInTwinUi(curFn)) {
        logDiagFlagged(L"[WinLite++ Hook] Skipping ShowStartView patch (target not in twinui/twinui.pcshell)");
        launcher->Release();
        return;
    }

    ShowStartViewFn origFn = nullptr;
    std::memcpy(&origFn, &curFn, sizeof(origFn));
    g_origShowStartView.store(origFn, std::memory_order_release);
    g_launcherVtableSlot.store(slot, std::memory_order_release);

    void* replaced = nullptr;
    if (replacePointerAtomic(slot, reinterpret_cast<void*>(&HookedShowStartView), &replaced)) {
        if (replaced != curFn && replaced != reinterpret_cast<void*>(&HookedShowStartView)) {
            // Concurrent writer won; restore immediately and abort.
            replacePointerAtomic(slot, replaced, nullptr);
            g_launcherVtableSlot.store(nullptr, std::memory_order_release);
            g_origShowStartView.store(nullptr, std::memory_order_release);
            logDiagFlagged(L"[WinLite++ Hook] ShowStartView patch race detected; rolled back");
        } else {
            g_launcherHookInstalled.store(true, std::memory_order_release);
            logDiagFlagged(L"[WinLite++ Hook] Installed IImmersiveLauncher10RS::ShowStartView vtable hook");
        }
    } else {
        g_launcherVtableSlot.store(nullptr, std::memory_order_release);
        g_origShowStartView.store(nullptr, std::memory_order_release);
        logDiagFlagged(L"[WinLite++ Hook] VirtualProtect failed for ShowStartView vtable slot");
    }

    launcher->Release();
}

void removeImmersiveLauncherHook(bool waitForInflight) {
    if (!g_launcherHookInstalled.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    void** slot = g_launcherVtableSlot.exchange(nullptr, std::memory_order_acq_rel);
    ShowStartViewFn origFn = g_origShowStartView.load(std::memory_order_acquire);
    if (slot && origFn && *slot == reinterpret_cast<void*>(&HookedShowStartView)) {
        void* origPtr = nullptr;
        std::memcpy(&origPtr, &origFn, sizeof(origPtr));
        replacePointerAtomic(slot, origPtr, nullptr);
        // Never touch SRWLOCK or OutputDebugStringW under the loader lock (DllMain detach).
        if (waitForInflight) {
            logDiagFlagged(L"[WinLite++ Hook] Restored IImmersiveLauncher10RS::ShowStartView vtable slot");
        }
    }
    if (waitForInflight) {
        // Restore vtable slot and drain in-flight calls BEFORE clearing g_origShowStartView
        // so concurrent callers entering HookedShowStartView never observe orig == nullptr.
        for (int i = 0; i < 200 && g_inShowStartView.load(std::memory_order_acquire) > 0; ++i) {
            SwitchToThread();
        }
        if (g_inShowStartView.load(std::memory_order_acquire) == 0) {
            g_origShowStartView.store(nullptr, std::memory_order_release);
        }
    }
}

// ============================================================================
// Tray Region Helpers & Subclass Procedures
// ============================================================================

void applyEmptyRegion(HWND hwnd) {
    RECT rc = {};
    if (GetWindowRgnBox(hwnd, &rc) == NULLREGION) {
        return;
    }
    ensureGdiProcs();
    if (!g_createRectRgn) return;
    HRGN empty = g_createRectRgn(0, 0, 0, 0);
    if (!empty) return;
    // SetWindowRgn takes ownership of the HRGN on success (nonzero return).
    if (SetWindowRgn(hwnd, empty, TRUE) == 0 && g_deleteObject) {
        g_deleteObject(empty);
    }
}

void clearWindowRegion(HWND hwnd) {
    RECT rc = {};
    if (GetWindowRgnBox(hwnd, &rc) != ERROR) {
        SetWindowRgn(hwnd, nullptr, TRUE);
    }
}

void hideTrayWindowNow(HWND hwnd) {
    if (t_inHide) return;
    t_inHide = true;
    applyEmptyRegion(hwnd);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                 SWP_NOOWNERZORDER | SWP_HIDEWINDOW);
    t_inHide = false;
}

void removeSubclassAndDecrement(HWND hwnd, SUBCLASSPROC proc, UINT_PTR id) {
    if (RemoveWindowSubclass(hwnd, proc, id)) {
        LONG left = g_subclassCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (left < 0) {
            g_subclassCount.store(0, std::memory_order_release);
        }
    }
}

LRESULT CALLBACK ProgmanSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                     UINT_PTR uIdSubclass, DWORD_PTR /*dwRefData*/) {
    ensureRegisteredMessages();

    if (msg == g_cmdMsg) {
        if (wp == 2) {
            removeSubclassAndDecrement(hwnd, ProgmanSubclassProc, uIdSubclass);
            releaseShmIfUnused();
            return 0;
        }
        return 0;
    }

    if (msg == WM_NCDESTROY) {
        removeSubclassAndDecrement(hwnd, ProgmanSubclassProc, uIdSubclass);
        releaseShmIfUnused();
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

    // Fail-safe: never hide or alter Progman! Only detach if host exited unexpectedly.
    if (!isHostAlive()) {
        removeSubclassAndDecrement(hwnd, ProgmanSubclassProc, uIdSubclass);
        releaseShmIfUnused();
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

    if (msg == WM_SYSCOMMAND && (wp & 0xFFF0) == SC_TASKLIST && isSuppressActive()) {
        logDiagFlagged(L"[WinLite++ Hook] Suppressed sent Progman WM_SYSCOMMAND(SC_TASKLIST)");
        postWinTapToHost(kTapSourceProgmanTasklist);
        return 0;
    }

    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK TraySubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR uIdSubclass, DWORD_PTR /*dwRefData*/) {
    ensureRegisteredMessages();

    if (msg == g_cmdMsg) {
        if (wp == 1) {
            // WinLiteTaskbarCallWndProc already ran hideTrayWindowNow + installImmersiveLauncherHook
            // for this message before dispatching it here.
            return 0;
        }
        if (wp == 0) {
            clearWindowRegion(hwnd);
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            return 0;
        }
        if (wp == 2) {
            if (isPrimaryTrayWindow(hwnd)) {
                removeImmersiveLauncherHook(true);
            }
            removeSubclassAndDecrement(hwnd, TraySubclassProc, uIdSubclass);
            clearWindowRegion(hwnd);
            releaseShmIfUnused();
            if (lp != 0) {
                ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            }
            return 0;
        }
        if (wp == kCmdReadTrayIcon) {
            return 0;
        }
    }

    if (msg == WM_NCDESTROY) {
        if (isPrimaryTrayWindow(hwnd)) {
            removeImmersiveLauncherHook(true);
        }
        removeSubclassAndDecrement(hwnd, TraySubclassProc, uIdSubclass);
        releaseShmIfUnused();
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

    // Fail-safe: check host liveness once per message. If WinLite++ crashed or exited
    // without sending wp==2, immediately restore vtable hook, unsubclass, and show taskbar.
    if (!isHostAlive()) {
        if (isPrimaryTrayWindow(hwnd)) {
            removeImmersiveLauncherHook(true);
        }
        removeSubclassAndDecrement(hwnd, TraySubclassProc, uIdSubclass);
        clearWindowRegion(hwnd);
        releaseShmIfUnused();
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

    if (isSuppressActive()) {
        switch (msg) {
            case WM_WINDOWPOSCHANGING: {
                auto* pos = reinterpret_cast<WINDOWPOS*>(lp);
                if (pos) {
                    pos->flags &= ~SWP_SHOWWINDOW;
                    pos->flags |= SWP_HIDEWINDOW;
                }
                return 0;
            }
            case WM_SHOWWINDOW: {
                if (wp != FALSE) {
                    applyEmptyRegion(hwnd);
                    return 0;
                }
                break;
            }
            case WM_STYLECHANGING: {
                if (static_cast<int>(wp) == GWL_STYLE && lp) {
                    auto* ss = reinterpret_cast<STYLESTRUCT*>(lp);
                    ss->styleNew &= ~WS_VISIBLE;
                }
                break;
            }
            case WM_STYLECHANGED: {
                LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
                if (static_cast<int>(wp) == GWL_STYLE && IsWindowVisible(hwnd)) {
                    hideTrayWindowNow(hwnd);
                }
                return r;
            }
            case WM_WINDOWPOSCHANGED: {
                LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
                if (IsWindowVisible(hwnd)) {
                    hideTrayWindowNow(hwnd);
                } else {
                    applyEmptyRegion(hwnd);
                }
                return r;
            }
            case WM_SIZE:
            case WM_DISPLAYCHANGE:
            case WM_SETTINGCHANGE:
            case WM_ACTIVATE: {
                LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
                if (IsWindowVisible(hwnd)) {
                    hideTrayWindowNow(hwnd);
                } else {
                    applyEmptyRegion(hwnd);
                }
                return r;
            }
            case WM_PAINT: {
                ValidateRect(hwnd, nullptr);
                return 0;
            }
            case WM_ERASEBKGND: {
                return 1;
            }
            case WM_NCPAINT: {
                return 0;
            }
            case WM_NCHITTEST: {
                return HTNOWHERE;
            }
            case WM_MOUSEACTIVATE: {
                return MA_NOACTIVATEANDEAT;
            }
            case WM_SYSCOMMAND: {
                if ((wp & 0xFFF0) == SC_TASKLIST) {
                    applyEmptyRegion(hwnd);
                    logDiagFlagged(L"[WinLite++ Hook] Suppressed sent Tray WM_SYSCOMMAND(SC_TASKLIST)");
                    postWinTapToHost(kTapSourceTrayTasklist);
                    return 0;
                }
                break;
            }
            default:
                break;
        }
    }

    return DefSubclassProc(hwnd, msg, wp, lp);
}

} // namespace

// Layer 1 (Open-Shell / ExplorerPatcher style): intercept posted WM_SYSCOMMAND(SC_TASKLIST)
// and Alt+Tab WM_HOTKEY / SC_NEXTWINDOW / SC_PREVWINDOW in Explorer's shell/multitasking
// threads so WinLite++ handles Start & Alt+Tab even when an elevated window or Task Manager
// has focus (where Medium-IL WH_KEYBOARD_LL is blocked by UIPI).
extern "C" __declspec(dllexport) LRESULT CALLBACK WinLiteTaskbarGetMsgProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode == HC_ACTION && wp == PM_REMOVE && lp) {
        auto* msg = reinterpret_cast<MSG*>(lp);
        if (msg->message == WM_SYSCOMMAND) {
            const WPARAM cmd = msg->wParam & 0xFFF0;
            if (cmd == SC_TASKLIST) {
                if (isHostAlive() && isSuppressActive()) {
                    logDiagFlagged(L"[WinLite++ Hook] Suppressed queued WH_GETMESSAGE WM_SYSCOMMAND(SC_TASKLIST)");
                    msg->message = WM_NULL;
                    postWinTapToHost(kTapSourceGetMsgTasklist);
                }
            } else if ((cmd == SC_NEXTWINDOW || cmd == SC_PREVWINDOW) &&
                       isShellAltTabTargetWindow(msg->hwnd)) {
                if (isHostAlive() && isCustomAltTabActive()) {
                    logDiagFlagged(L"[WinLite++ Hook] Suppressed queued WH_GETMESSAGE WM_SYSCOMMAND(SC_NEXT/PREVWINDOW)");
                    msg->message = WM_NULL;
                    postAltTabToHost(cmd == SC_PREVWINDOW ? -1 : 1, false, kAltTabSourceSysCmd);
                }
            }
        } else if (msg->message == WM_HOTKEY) {
            const UINT mods = LOWORD(msg->lParam);
            const UINT vk   = HIWORD(msg->lParam);
            if (vk == VK_TAB && (mods & MOD_ALT) != 0 && (mods & MOD_WIN) == 0) {
                if (isHostAlive() && isCustomAltTabActive()) {
                    const bool shiftHeld = (mods & MOD_SHIFT) != 0;
                    const bool ctrlHeld  = (mods & MOD_CONTROL) != 0;
                    logDiagFlagged(L"[WinLite++ Hook] Suppressed queued WH_GETMESSAGE WM_HOTKEY(Alt+Tab)");
                    msg->message = WM_NULL;
                    postAltTabToHost(shiftHeld ? -1 : 1, ctrlHeld, kAltTabSourceHotKey);
                }
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wp, lp);
}

extern "C" __declspec(dllexport) LRESULT CALLBACK WinLiteTaskbarCallWndProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode >= 0 && lp) {
        ensureRegisteredMessages();
        const auto* cwp = reinterpret_cast<const CWPSTRUCT*>(lp);
        if (cwp && cwp->message == g_cmdMsg) {
            if (isTaskbarWindow(cwp->hwnd)) {
                if (cwp->wParam == 1) {
                    refreshShmIfStale();
                    hideTrayWindowNow(cwp->hwnd);
                    // Pin BEFORE installing any callback pointer into Explorer.
                    if (!ensureSelfPinned()) {
                        logDiagFlagged(L"[WinLite++ Hook] Aborting Tray subclass/vtable hook: failed to pin DLL");
                    } else {
                        DWORD_PTR existing = 0;
                        if (!GetWindowSubclass(cwp->hwnd, TraySubclassProc, kTraySubclassId, &existing)) {
                            if (SetWindowSubclass(cwp->hwnd, TraySubclassProc, kTraySubclassId, 0)) {
                                g_subclassCount.fetch_add(1, std::memory_order_acq_rel);
                            }
                        }
                        if (isPrimaryTrayWindow(cwp->hwnd)) {
                            installImmersiveLauncherHook();
                        }
                    }
                } else if (cwp->wParam == 2) {
                    if (isPrimaryTrayWindow(cwp->hwnd)) {
                        removeImmersiveLauncherHook(true);
                    }
                    removeSubclassAndDecrement(cwp->hwnd, TraySubclassProc, kTraySubclassId);
                    clearWindowRegion(cwp->hwnd);
                    releaseShmIfUnused();
                    if (cwp->lParam != 0) {
                        ShowWindow(cwp->hwnd, SW_SHOWNOACTIVATE);
                    }
                } else if (cwp->wParam == kCmdReadTrayIcon && isPrimaryTrayWindow(cwp->hwnd)) {
                    handleReadTrayIcon(cwp->lParam);
                }
            } else if (isProgmanWindow(cwp->hwnd)) {
                if (cwp->wParam == 1) {
                    refreshShmIfStale();
                    // Pin BEFORE installing ProgmanSubclassProc so abrupt host exit cannot crash Explorer.
                    if (!ensureSelfPinned()) {
                        logDiagFlagged(L"[WinLite++ Hook] Aborting Progman subclass: failed to pin DLL");
                    } else {
                        DWORD_PTR existing = 0;
                        if (!GetWindowSubclass(cwp->hwnd, ProgmanSubclassProc, kProgmanSubclassId, &existing)) {
                            if (SetWindowSubclass(cwp->hwnd, ProgmanSubclassProc, kProgmanSubclassId, 0)) {
                                g_subclassCount.fetch_add(1, std::memory_order_acq_rel);
                                logDiagFlagged(L"[WinLite++ Hook] Subclassed Progman for sent SC_TASKLIST");
                            }
                        }
                    }
                } else if (cwp->wParam == 2) {
                    removeSubclassAndDecrement(cwp->hwnd, ProgmanSubclassProc, kProgmanSubclassId);
                    releaseShmIfUnused();
                }
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wp, lp);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        g_selfModule = hModule;
        DisableThreadLibraryCalls(hModule);
        ensureRegisteredMessages();
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        // Defensive backstop only on explicit dynamic unload (lpReserved == nullptr).
        // Primary teardown happens synchronously on wp==2 before UnhookWindowsHookEx.
        if (lpReserved == nullptr) {
            removeImmersiveLauncherHook(false);
        }
        releaseShm();
    }
    return TRUE;
}

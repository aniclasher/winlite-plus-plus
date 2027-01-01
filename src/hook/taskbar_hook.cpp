#include <windows.h>
#include <commctrl.h>

#include <cstring>
#include <cwchar>

namespace {

constexpr UINT_PTR kSubclassId = 0x574C5050; // "WLPP"
constexpr wchar_t kShmName[]        = L"Local\\WinLitePP_TaskbarHook_Shm";
constexpr wchar_t kAliveEventName[] = L"Local\\WinLitePP_TaskbarHook_Alive";
constexpr wchar_t kHookCmdMsgName[] = L"WinLitePP_TaskbarHookCmd";
constexpr wchar_t kWinTapMsgName[]  = L"WinLitePP_RemoteWinTap";
constexpr wchar_t kHostMsgClass[]   = L"WinLitePPMsgWnd";

struct TaskbarHookShm {
    volatile LONG suppressTaskbar; // 1 = keep Shell_TrayWnd / Shell_SecondaryTrayWnd hidden
    volatile LONG unloadFlag;      // 1 = remove subclass and optionally restore visibility
    volatile DWORD hostPid;        // WinLite++ PID
};

UINT g_cmdMsg = 0;
UINT g_winTapMsg = 0;
HANDLE g_shmHandle = nullptr;
TaskbarHookShm* g_shm = nullptr;
HMODULE g_selfModule = nullptr;

using CreateRectRgnFn = HRGN(WINAPI*)(int, int, int, int);
using DeleteObjectFn  = BOOL(WINAPI*)(HGDIOBJ);
CreateRectRgnFn g_createRectRgn = nullptr;
DeleteObjectFn  g_deleteObject  = nullptr;
bool g_gdiResolved = false;

thread_local bool t_inHide = false;

void ensureRegisteredMessages() {
    if (g_cmdMsg == 0) {
        g_cmdMsg = RegisterWindowMessageW(kHookCmdMsgName);
    }
    if (g_winTapMsg == 0) {
        g_winTapMsg = RegisterWindowMessageW(kWinTapMsgName);
    }
}

void ensureGdiProcs() {
    if (g_gdiResolved) return;
    g_gdiResolved = true;
    HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
    if (!gdi) {
        gdi = LoadLibraryW(L"gdi32.dll");
    }
    if (gdi) {
        FARPROC pCreate = GetProcAddress(gdi, "CreateRectRgn");
        FARPROC pDelete = GetProcAddress(gdi, "DeleteObject");
        std::memcpy(&g_createRectRgn, &pCreate, sizeof(g_createRectRgn));
        std::memcpy(&g_deleteObject, &pDelete, sizeof(g_deleteObject));
    }
}

bool isTaskbarWindow(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[64] = {};
    int len = GetClassNameW(hwnd, cls, 63);
    if (len <= 0) return false;
    return wcscmp(cls, L"Shell_TrayWnd") == 0 ||
           wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

bool ensureShmMapped() {
    if (g_shm) return true;
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, kShmName);
    if (!h) return false;
    auto* p = static_cast<TaskbarHookShm*>(MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(TaskbarHookShm)));
    if (!p) {
        CloseHandle(h);
        return false;
    }
    g_shmHandle = h;
    g_shm = p;
    return true;
}

void releaseShm() {
    if (g_shm) {
        UnmapViewOfFile(g_shm);
        g_shm = nullptr;
    }
    if (g_shmHandle) {
        CloseHandle(g_shmHandle);
        g_shmHandle = nullptr;
    }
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
    if (ensureShmMapped() && g_shm && g_shm->unloadFlag == 0) {
        return isProcessAliveByPid(g_shm->hostPid);
    }
    return false;
}

bool isSuppressActive() {
    if (!ensureShmMapped() || !g_shm) return false;
    return g_shm->suppressTaskbar != 0 && g_shm->unloadFlag == 0;
}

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

LRESULT CALLBACK TraySubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR uIdSubclass, DWORD_PTR /*dwRefData*/) {
    ensureRegisteredMessages();

    if (msg == g_cmdMsg) {
        if (wp == 1) {
            hideTrayWindowNow(hwnd);
            return 0;
        }
        if (wp == 0) {
            clearWindowRegion(hwnd);
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            return 0;
        }
        if (wp == 2) {
            RemoveWindowSubclass(hwnd, TraySubclassProc, uIdSubclass);
            clearWindowRegion(hwnd);
            releaseShm();
            if (lp != 0) {
                ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            }
            return 0;
        }
    }

    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, TraySubclassProc, uIdSubclass);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

    // Fail-safe: check host liveness once per message. If WinLite++ crashed or exited
    // without sending wp==2, immediately unsubclass, clear region, and restore taskbar.
    if (!isHostAlive()) {
        RemoveWindowSubclass(hwnd, TraySubclassProc, uIdSubclass);
        clearWindowRegion(hwnd);
        releaseShm();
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
                // When an elevated app (e.g. Task Manager) has focus, WH_KEYBOARD_LL cannot
                // swallow Win / Ctrl+Esc. Intercept SC_TASKLIST directly inside Explorer so
                // the native taskbar does not pop up and forward the tap to WinLite++ Launcher.
                if ((wp & 0xFFF0) == SC_TASKLIST) {
                    applyEmptyRegion(hwnd);
                    HWND host = FindWindowW(kHostMsgClass, nullptr);
                    if (host && g_winTapMsg != 0) {
                        PostMessageW(host, g_winTapMsg, 0, 0);
                    }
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

extern "C" __declspec(dllexport) LRESULT CALLBACK WinLiteTaskbarCallWndProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode >= 0 && lp) {
        ensureRegisteredMessages();
        const auto* cwp = reinterpret_cast<const CWPSTRUCT*>(lp);
        if (cwp && cwp->message == g_cmdMsg && isTaskbarWindow(cwp->hwnd)) {
            if (cwp->wParam == 1) {
                if (SetWindowSubclass(cwp->hwnd, TraySubclassProc, kSubclassId, 0)) {
                    hideTrayWindowNow(cwp->hwnd);
                }
            } else if (cwp->wParam == 2) {
                RemoveWindowSubclass(cwp->hwnd, TraySubclassProc, kSubclassId);
                clearWindowRegion(cwp->hwnd);
                releaseShm();
                if (cwp->lParam != 0) {
                    ShowWindow(cwp->hwnd, SW_SHOWNOACTIVATE);
                }
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wp, lp);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID /*lpReserved*/) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        g_selfModule = hModule;
        DisableThreadLibraryCalls(hModule);
        ensureRegisteredMessages();
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        releaseShm();
    }
    return TRUE;
}

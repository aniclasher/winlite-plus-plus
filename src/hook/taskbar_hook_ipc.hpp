#pragma once

#include <windows.h>

namespace winlite::hook_ipc {

inline constexpr wchar_t kShmName[]        = L"Local\\WinLitePP_TaskbarHook_Shm";
inline constexpr wchar_t kAliveEventName[] = L"Local\\WinLitePP_TaskbarHook_Alive";
inline constexpr wchar_t kHookCmdMsgName[] = L"WinLitePP_TaskbarHookCmd";
inline constexpr wchar_t kWinTapMsgName[]  = L"WinLitePP_RemoteWinTap";
inline constexpr wchar_t kAltTabMsgName[]  = L"WinLitePP_RemoteAltTab";
inline constexpr wchar_t kHostMsgClass[]   = L"WinLitePPMsgWnd";

// WPARAM source tags posted with WinLitePP_RemoteWinTap (for diagnostics).
inline constexpr WPARAM kTapSourceShowStartView   = 1;
inline constexpr WPARAM kTapSourceGetMsgTasklist  = 2;
inline constexpr WPARAM kTapSourceProgmanTasklist = 3;
inline constexpr WPARAM kTapSourceTrayTasklist    = 4;

// HIWORD(LPARAM) source tags posted with WinLitePP_RemoteAltTab (for diagnostics).
inline constexpr WORD kAltTabSourceHotKey = 1;
inline constexpr WORD kAltTabSourceSysCmd = 2;

// Shared memory layout between WinLite++ host and winlite-pp-hook.dll.
// Append new fields only at the end to preserve layout compatibility.
struct TaskbarHookShm {
    volatile LONG suppressTaskbar; // 1 = keep tray hidden + intercept Win/SC_TASKLIST
    volatile LONG unloadFlag;      // 1 = remove subclasses, restore vtable, optionally restore visibility
    volatile DWORD hostPid;        // WinLite++ PID
    volatile LONG diagnosticsLog;  // 1 = emit OutputDebugStringW diagnostics
    volatile LONG customAltTab;    // 1 = intercept Alt+Tab WM_HOTKEY / SC_NEXTWINDOW in Explorer
};

} // namespace winlite::hook_ipc

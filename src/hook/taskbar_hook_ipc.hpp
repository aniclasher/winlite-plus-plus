#pragma once

#include <windows.h>

#include <cstdint>

namespace winlite::hook_ipc {

inline constexpr wchar_t kShmName[]         = L"Local\\WinLitePP_TaskbarHook_Shm";
inline constexpr wchar_t kTrayIconShmName[] = L"Local\\WinLitePP_TaskbarHook_TrayIcon";
inline constexpr wchar_t kAliveEventName[]  = L"Local\\WinLitePP_TaskbarHook_Alive";
inline constexpr wchar_t kHookCmdMsgName[]  = L"WinLitePP_TaskbarHookCmd";
inline constexpr wchar_t kWinTapMsgName[]   = L"WinLitePP_RemoteWinTap";
inline constexpr wchar_t kAltTabMsgName[]   = L"WinLitePP_RemoteAltTab";
inline constexpr wchar_t kHostMsgClass[]    = L"WinLitePPMsgWnd";

// WPARAM commands sent with WinLitePP_TaskbarHookCmd.
inline constexpr WPARAM kCmdRestoreTray  = 0;
inline constexpr WPARAM kCmdHideTray     = 1;
inline constexpr WPARAM kCmdUnloadHook   = 2;
inline constexpr WPARAM kCmdReadTrayIcon = 3;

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

inline constexpr DWORD kTrayIconShmVersion = 1;
inline constexpr int   kMaxTrayIconDim     = 64;
inline constexpr DWORD kMaxTrayIconBytes   = static_cast<DWORD>(kMaxTrayIconDim * kMaxTrayIconDim * 4);

inline constexpr LONG kTrayIconStatusPending = 0;
inline constexpr LONG kTrayIconStatusOk      = 1;
inline constexpr LONG kTrayIconStatusError   = -1;

// Dedicated versioned shared-memory buffer for extracting a single tray icon
// bitmap from Explorer's ToolbarWindow32 HIMAGELIST when TRAYDATA::hIcon has
// already been destroyed by its owning application. Kept separate from
// TaskbarHookShm so the 20-byte control SHM layout remains unchanged.
struct TrayIconShm {
    DWORD         version;                 // kTrayIconShmVersion
    DWORD         size;                    // sizeof(TrayIconShm)
    volatile LONG requestSeq;              // incremented by host per request
    volatile LONG responseSeq;             // set to requestSeq by hook upon completion
    volatile LONG status;                  // kTrayIconStatus*
    uint64_t      toolbarHwnd;             // target ToolbarWindow32 owned by Explorer
    int32_t       iBitmap;                 // TBBUTTON::iBitmap image list index
    int32_t       width;                   // returned pixel width (1..kMaxTrayIconDim)
    int32_t       height;                  // returned pixel height (1..kMaxTrayIconDim)
    uint8_t       bgra[kMaxTrayIconBytes]; // top-down 32bpp BGRA pixels
};

} // namespace winlite::hook_ipc

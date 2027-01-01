# WinLite++

A lightweight, native **C++20** desktop shell for **Windows 10/11** built with **Win32, Direct2D, DirectWrite, DirectComposition, WIC, and CoreAudio**. Runs alongside Explorer without modifying system files — sleeps at **0% CPU** when idle, animates smoothly at your monitor's refresh rate (100Hz+), and does **not** connect to the internet by default (**100% offline out of the box**).

## Download & Install

1. Download **`WinLitePP-Setup-1.2.0.exe`** (and optional `.sha256` checksum) from [GitHub Releases](https://github.com/aniclasher/winlite-plus-plus/releases/latest).
2. Double-click the setup file and follow the wizard — **no admin rights or scripts required**.

- **Default install location**: `%LOCALAPPDATA%\Programs\WinLitePP`
- **Included files**: `winlite-pp.exe`, `winlite-pp-hook.dll`, `README.md`, `Uninstall.exe`
- **Start on sign-in**: Enabled by default in setup (sets instant zero-delay startup). Toggle it **ON/OFF anytime** right inside **Control Center → Autostart** or by typing `>startup` in the Launcher.
- **Silent install**: `WinLitePP-Setup-1.2.0.exe /S` (optional custom directory: `/D=C:\Custom\Path`)
- **Uninstall**: Via Windows **Settings → Apps → WinLite++** or `Uninstall.exe` (`/S` for silent). User configuration in `%USERPROFILE%\.config\winlite-pp` is preserved by default (and never deleted in silent mode).

## Highlights

- **Signature framed geometry**: Continuous rounded screen frame border with inverted concave-corner fillets flowing into every attached drawer.
- **Material 3 Expressive dynamic theming**: Clean Dark/Light palettes plus automatic live wallpaper seed extraction (hot-reloads on wallpaper change).
- **Offline by default**: Zero telemetry, analytics, or auto-updaters — WinLite++ does **not** connect to the internet by default. Optional weather fetching is disabled out of the box and can be opted into via `shell.json`.
- **Zero-delay startup**: Loads settings and suppresses the Windows taskbar immediately at process start; frame and left bar paint on frame 1 while wallpaper extraction, Start Menu `.lnk` indexing, and media run asynchronously off the UI thread (optional weather runs only when enabled).
- **Optional Native Tiling Window Manager**: Built-in WinEvent + DWM-inset-aware tiling (`MasterStack` and `Dwindle`) with `4px` default gaps, clickable Bar toggle pill, `Win+Shift+T` hotkey, `>tile`/`>float`/`>retile`/`>move1..3` launcher commands, atomic `DeferWindowPos` commits, AppBar work-area protection, and sticky fullscreen preservation across virtual desktop switches.
- **Smooth edge auto-hide & spring animations**: Dock, top Dashboard, and bottom-edge Start Menu / Launcher all share velocity-preserving spring glide/fade animations, batched DirectComposition commits, discrete HRGN updates, and 0% idle CPU.
- **Native & minimal**: Compact static executable (`winlite-pp.exe`) plus a tiny crash-safe Explorer taskbar hook DLL (`winlite-pp-hook.dll`) — no Electron/CEF/WPF/.NET overhead, no per-frame full-screen blurs.
- **In-app Autostart toggle**: Enable or disable launch on Windows sign-in directly from Control Center (or `>startup` in Launcher) with zero UAC prompts.
- **Modules**:
  - **Left Bar** (`46px`): Launcher button, virtual desktop workspace pills (scroll to switch), tiling/floating toggle pill (left-click toggle, right-click retile), active window icon & rotated title, stacked clock, status pill (network, volume/mute, battery if present), power button.
  - **Right-Edge Dock**: Pinned + running apps grouped Windows-taskbar style (multiple window indicators, window count badge, hover/click flyout to see, switch, or close individual windows, plus PE-first icon extraction so portable apps always show their real icon).
  - **Dashboard** (top-center, auto-hide matching Dock): Greeting & date, uptime, SMTC media card with animated equalizer & click-to-seek, animated offline ambient art card (click to cycle **Celestia** aurora/planet, **ASCII** landscape/waves, and **Orbit** constellation; replaced by a cached weather card when `showWeather` is enabled), mini calendar grid, CPU/RAM/Disk (and Battery) arc gauges.
  - **Launcher** (bottom-center, auto-hides when opened via bottom edge): Fuzzy Start Menu app search (including **Windows Settings** and common settings pages via `ms-settings:`) with recency boost & match highlights, `>` built-in commands (`>dark`, `>light`, `>wall`, `>lock`, `>sleep`, `>signout`, `>restart`, `>shutdown`, `>taskbar`, `>border`, `>tile`, `>float`, `>retile`, `>move1..3`, `>elevate`, `>startup`, `>settings`, `>weather`, `>exit`), and `=` math evaluator.
  - **Control Center** (bottom-right): User/uptime header with elevation badge, 2×4 quick-toggle pills, interactive volume & brightness sliders, live **Autostart** toggle strip, and theme/wallpaper footer.
  - **Session Menu** (right-center): **Shutdown** (top), Restart, Sign Out, Sleep, Lock with two-click confirmation for destructive actions.
  - **OSD Pill** (right-center, passive): Volume/mute & brightness overlay triggered even from hardware keys.
  - **Toast Stack** (top-right, passive): Animated notification cards with draining timeout bars & dismiss button.

## Default Hotkeys

All hotkeys use kernel-dispatched `RegisterHotKey` and can be customized in `shell.json`:

| Hotkey | Action |
|---|---|
| `Alt+Space` | Toggle Launcher |
| `Alt+D` | Toggle Dashboard |
| `Alt+C` | Toggle Control Center |
| `Alt+X` | Toggle Session / Power Menu |
| `Alt+Shift+S` | Show / hide shell (pause/panic toggle) |
| `Alt+Shift+Q` | Clean exit & restore Windows taskbar |
| `Win+Shift+T` | Toggle native tiling WM (tiled / floating) |
| `Win+Shift+1/2/3` | Switch to virtual desktop 1 / 2 / 3 (even over fullscreen) |
| `Esc` | Clear search / disarm confirm / close active drawer |

**Mouse triggers**: Hover top-center edge for Dashboard, bottom-center edge for Launcher, right edge for Dock, scroll on the bar workspace pills to switch virtual desktops, scroll on the status pill / volume slider to adjust volume.

## Taskbar Suppression

When `hideTaskbar` is enabled (the default), a thread-targeted `WH_CALLWNDPROC` + `WH_GETMESSAGE` + `SetWindowSubclass` companion DLL (`winlite-pp-hook.dll`) inside `explorer.exe` intercepts taskbar show/position/style messages and `SC_TASKLIST` across `Shell_TrayWnd`, `Progman`, and `ApplicationManager_DesktopShellWindow`, and hooks Win10 RS `IImmersiveLauncher10RS::ShowStartView` to suppress the native Start menu cleanly even during fullscreen apps and when Task Manager has focus. On exit or crash, the hook automatically unsubclasses, restores the vtable slot, and restores the Windows taskbar cleanly.

## Configuration

Settings are stored in:

```text
%USERPROFILE%\.config\winlite-pp\shell.json
```

Recency data (`recency.json`) and dock pins (`dock.json`) live in the same folder (and cached weather data `weather.json` when weather is enabled). Existing `shell.json` files remain backwards-compatible; missing fields fall back to defaults (note: `hideTaskbar` defaults to `true` — set `"hideTaskbar": false` to keep the Windows taskbar visible).

> **Privacy & Offline Default**: WinLite++ does **not** connect to the internet by default (`"showWeather": false`). When weather is disabled, the dashboard shows the animated offline ambient art card instead (**Celestia**, **ASCII**, and **Orbit** modes — click to cycle). To opt in to weather, set `"showWeather": true` in `%USERPROFILE%\.config\winlite-pp\shell.json`. When `showWeather` is enabled with an empty `weatherCity`, `wttr.in` performs IP-based geolocation to determine the location, and weather data is cached locally at `%USERPROFILE%\.config\winlite-pp\weather.json`.

| Group | Options (default) |
|---|---|
| **Theme & Frame** | `darkMode` (`true`), `dynamicWallpaper` (`true`), `borderEnabled` (`true`), `borderThickness` (`8`), `borderRounding` (`22`), `drawerCornerRadius` (`22`), `surfaceAlpha` (`0.96`), `animScale` (`1.0`), `fontScale` (`1.0`), fonts (`Inter`, `Consolas`, `Segoe MDL2 Assets`) |
| **Bar & Clock** | `barWidth` (`46`), `clock24Hour` (`false`), `showClockSeconds` (`false`), `showActiveWindowTitle` (`true`), `showActiveWindowIcon` (`true`), `showWorkspaceNumbers` (`true`), `showStatusPill` (`true`), `showPowerButton` (`true`) |
| **Dock** | `dockEnabled` (`true`), `dockAutoHide` (`true`), `dockIconSize` (`38`), `dockMaxPinned` (`9`), `dockMaxRunning` (`6`), `dockShowTooltips` (`true`), `dockShowWindowCount` (`true`), `dockRevealDelayMs` (`0`), `dockHideDelayMs` (`280`), `dockEdgeTriggerWidth` (`3`) |
| **Launcher & Session** | `launcherMaxResults` (`12`), `launcherShowMath` (`true`), `launcherShowCommands` (`true`), `sessionConfirmTimeoutSec` (`3.0`) |
| **Feedback & Weather** | `osdEnabled` (`true`), `osdDurationMs` (`1600`), `toastsEnabled` (`true`), `maxToasts` (`4`), `toastDurationMs` (`3500`), `showMedia` (`true`), `showWeather` (`false`), `weatherCity` (`""`), `weatherUnit` (`"C"`), `weatherRefreshMinutes` (`30`) |
| **Behavior & Taskbar** | `hideTaskbar` (`true`), `keepTaskbarHiddenInFullscreen` (`true`), `enableTaskbarHookDll` (`true`), `autoHideFullscreen` (`true`), `fullscreenDetectionTolerancePx` (`2`), `edgeTriggers` (`true`), `edgeTriggerDelayMs` (`80`), `altTabShowAllDesktops` (`true`), `diagnosticsLog` (`false`), `hotkeys` |
| **Tiling WM** | `tilingEnabled` (`false`), `tilingGapPx` (`4`), `tilingOuterGapPx` (`4`), `tilingMasterRatio` (`0.56`), `tilingLayout` (`"master"` or `"dwindle"`), `tilingRespectMaximized` (`true`), `tilingRestoreOnDisable` (`true`), `hotkeys.toggleTiling` (`"Win+Shift+T"`) |

## CLI Flags

Communicates with the running instance via single-instance IPC:

| Flag | Description |
|---|---|
| `--open <dashboard\|launcher\|controlcenter\|session\|none>` | Open or close a drawer |
| `--theme <dark\|light>` | Switch dark/light mode |
| `--osd` | Show current volume OSD |
| `--toast <message>` | Push an info toast notification |
| `--exit` | Gracefully exit running instance & restore taskbar |
| `--shell-boot` | Start `explorer.exe` if absent and hide `Shell_TrayWnd` on creation |

## Build from Source

Requires **w64devkit** (GCC + CMake + Ninja — no Visual Studio Build Tools needed):

```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Output: `build\winlite-pp.exe` and `build\winlite-pp-hook.dll`

To package the NSIS setup executable locally, run `installer\build-installer.ps1 -Version 1.2.0`.

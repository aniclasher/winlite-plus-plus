# WinLite++

A lightweight, native **C++20** desktop shell for **Windows 10/11** built with **Win32, Direct2D, DirectWrite, DirectComposition, WIC, and CoreAudio**. Runs alongside Explorer without modifying system files — sleeps at **0% CPU** when idle, animates smoothly at your monitor's refresh rate (100Hz+), and does **not** connect to the internet by default (**100% offline out of the box**).

## Documentation

- **[User Guide](docs/guide.md)** — Modules, overlays, Launcher `>` commands & `=` math, Tiling WM, Virtual Desktops, Autostart, CLI/IPC, Explorer hook, recovery, and building from source.
- **[Keybinds Reference](docs/keybinds.md)** — All default hotkeys (`Win+*`, `Alt+Tab`, optional `Alt+*`), in-module keyboard/mouse controls, and hotkey customization syntax.
- **[Customization Guide](docs/customization.md)** — Complete `shell.json` and `dock.json` reference, themes, wallpaper dynamic palettes, example profiles, and troubleshooting.

## Download & Install

1. Download **`WinLitePP-Setup-1.2.2.exe`** (and optional `.sha256` checksum) from [GitHub Releases](https://github.com/aniclasher/winlite-plus-plus/releases/latest).
2. Double-click the setup file and follow the wizard — **no admin rights or scripts required**.

- **Default install location**: `%LOCALAPPDATA%\Programs\WinLitePP`
- **Included files**: `winlite-pp.exe`, `winlite-pp-hook.dll`, `README.md`, `Uninstall.exe`
- **Start on sign-in**: Enabled by default in setup (sets instant zero-delay startup). Toggle it **ON/OFF anytime** right inside **Control Center → Autostart** or by typing `>startup` in the Launcher.
- **Silent install**: `WinLitePP-Setup-1.2.2.exe /S` (optional custom directory: `/D=C:\Custom\Path`)
- **Uninstall**: Via Windows **Settings → Apps → WinLite++** or `Uninstall.exe` (`/S` for silent). User configuration in `%USERPROFILE%\.config\winlite-pp` is preserved by default (and never deleted in silent mode).

## Highlights

- **Signature framed geometry**: Continuous rounded screen frame border with inverted concave-corner fillets flowing into every attached drawer.
- **Material 3 Expressive dynamic theming**: Clean Dark/Light palettes plus automatic live wallpaper seed extraction (hot-reloads on wallpaper change).
- **Offline by default**: Zero telemetry, analytics, or auto-updaters. Optional weather fetching (`wttr.in`) is disabled out of the box (`"showWeather": false`).
- **Zero-delay startup**: Loads settings and suppresses the Windows taskbar immediately; frame and left bar paint on frame 1 while wallpaper extraction, Start Menu indexing, and media run asynchronously off the UI thread.
- **Optional Native Tiling Window Manager**: Built-in WinEvent + DWM-inset-aware tiling (`master` and `dwindle`) with `4px` default gaps, clickable Bar toggle pill (left-click toggle, right-click retile), `Win+Shift+T` hotkey, atomic `DeferWindowPos` commits, AppBar work-area protection, and sticky fullscreen preservation across virtual desktop switches.
- **Smooth edge auto-hide & spring animations**: Dock, top Dashboard, and bottom-edge Launcher share velocity-preserving spring glide/fade animations, batched DirectComposition commits, discrete HRGN updates, and 0% idle CPU.
- **Native & minimal**: Compact static executable (`winlite-pp.exe`) plus a crash-safe Explorer hook DLL (`winlite-pp-hook.dll`) — no Electron/CEF/WPF/.NET overhead.

## Modules & Overlays

- **Left Bar** (`46px`): Launcher button, virtual desktop workspace pills (scroll to switch), tiling/floating toggle pill, active window icon & rotated title, stacked clock, system tray chevron, status pill (notification bell, network, audio/mute, battery if present), and power button.
- **Right-Edge Dock**: Pinned + running apps grouped Windows-taskbar style with window count badges, hover/click multi-window flyout (switch, close, or open new instance), pin/unpin, and PE-first icon extraction for portable apps.
- **Dashboard** (top-center): Greeting & date, uptime pill, SMTC media card with equalizer & click-to-seek, animated offline ambient art card (**Celestia**, **ASCII**, **Orbit** — click to cycle; replaced by a cached weather card when `showWeather` is `true`), mini calendar grid, and CPU/RAM/Disk (+ Battery) ring gauges.
- **Launcher** (bottom-center): Fuzzy Start Menu `.lnk` & **Windows Settings** (`ms-settings:`) search with recency boost, match highlights, right-click app menu, `>` built-in commands (`>dark`, `>light`, `>wall`, `>lock`, `>sleep`, `>signout`, `>restart`, `>shutdown`, `>taskbar`, `>border`, `>elevate`, `>startup`, `>settings`, `>weather`, `>keys`, `>exit`), and `=` math evaluator.
- **Control Center** (bottom-right): User/uptime header with Admin badge, 2×4 quick toggles (Wi-Fi/Ethernet submenu, Bluetooth, Dark/Light Mode, DND, Keep Awake, Hide Bar, Border, Night Light), volume & DDC/CI brightness sliders, live **Autostart** toggle strip, and theme/wallpaper footer.
- **Session Menu** (right-center): **Shutdown**, Restart, Sign Out, Sleep, Lock with two-click confirmation for destructive actions.
- **Alt+Tab Switcher** (center): Desktop-filtered window grid with sticky mode (`Ctrl+Alt+Tab`), `+` create desktop button, quick close (`W`/`Delete`/middle-click), and elevated-window parity via the Explorer hook.
- **System Tray Popup** (left, above status pill): Read-only Windows notification & overflow tray grid forwarding real left/double/right clicks to native app menus.
- **Notifications Center** (top-right): Notification history, unread badge, DND toggle, Clear All, and per-card dismiss.
- **OSD Pill** (right-center, passive): Volume/mute (hardware media keys included), brightness, and tiled/floating indicator.
- **Toast Stack** (top-right, passive click-through): Animated notification cards with draining timeout bars that auto-dismiss when their timer expires.

## Default Hotkeys

Active out of the box (no conflicts with app `Alt+*` bindings — optional `Alt+*` hotkeys are off by default unless `"altHotkeys": true` is set in `shell.json`):

| Hotkey | Action |
|---|---|
| `Win` / `Win+S` | Toggle Launcher |
| `Win+Shift+D` | Toggle Dashboard |
| `Win+A` | Toggle Control Center |
| `Win+N` | Toggle Notifications Center |
| `Win+X` | Toggle Session / Power Menu |
| `Win+1`–`9` | Open or focus pinned Dock app |
| `Alt+Tab` / `Alt+Shift+Tab` | Custom Alt+Tab switcher (`Ctrl+Alt+Tab` for sticky mode) |
| `Alt+Shift+S` | Show / hide shell (pause/panic toggle) |
| `Alt+Shift+Q` | Clean exit & restore Windows taskbar |
| `Win+Shift+T` | Toggle native tiling WM (tiled / floating) |
| `Win+Shift+1` / `2` / `3` | Switch to virtual desktop 1 / 2 / 3 (even over fullscreen) |
| `Esc` | Clear search / disarm confirm / close active drawer |

See **[Keybinds Reference](docs/keybinds.md)** for optional `Alt+*` bindings (`Alt+Space`, `Alt+D`, `Alt+C`, `Alt+X`, `Alt+T`, `Alt+B`, `Alt+1..9`), mouse/scroll shortcuts, and customization syntax.

## Taskbar Suppression

When `hideTaskbar` (`true`) and `enableTaskbarHookDll` (`true`) are enabled, a thread-targeted `WH_CALLWNDPROC` + `WH_GETMESSAGE` + `SetWindowSubclass` companion DLL (`winlite-pp-hook.dll`) inside `explorer.exe` intercepts taskbar show/position/style messages, `SC_TASKLIST`, and Alt+Tab `WM_HOTKEY` across `Shell_TrayWnd`, `Shell_SecondaryTrayWnd`, `Progman`, `ApplicationManager_DesktopShellWindow`, and multitasking staging windows. On Windows 10 RS1–22H2 (`14393–19045`), it also hooks `IImmersiveLauncher10RS::ShowStartView` to suppress the native Start menu cleanly. On exit or crash, the hook automatically unsubclasses, restores the vtable slot, and restores the Windows taskbar.

## Configuration

Settings live in `%USERPROFILE%\.config\winlite-pp\shell.json` (alongside `recency.json`, `dock.json`, and `weather.json` when weather is enabled). Missing fields fall back to defaults.

> **Privacy & Offline Default**: `"showWeather"` defaults to `false`. Set `"showWeather": true` to opt in to `wttr.in` weather fetching (empty `weatherCity` uses IP-based geolocation).

Quick glance at key defaults — see **[Customization Guide](docs/customization.md)** for every option:

| Group | Key options (default) |
|---|---|
| **Theme & Frame** | `darkMode` (`true`), `dynamicWallpaper` (`true`), `borderEnabled` (`true`), `borderThickness` (`6`), `borderRounding` (`18`), `drawerCornerRadius` (`22`), `surfaceAlpha` (`0.94`), `animScale` (`1.0`), `fontScale` (`1.0`) |
| **Bar & Dock** | `barWidth` (`46`), `clock24Hour` (`false`), `showClockSeconds` (`false`), `dockEnabled` (`true`), `dockAutoHide` (`true`), `dockIconSize` (`38`), `dockMaxPinned` (`9`), `dockMaxRunning` (`6`) |
| **Launcher & Feedback** | `launcherMaxResults` (`12`), `launcherShowMath` (`true`), `launcherShowCommands` (`true`), `osdEnabled` (`true`), `osdDurationMs` (`1600`), `toastsEnabled` (`true`), `toastDurationMs` (`2200`), `maxToasts` (`4`), `showWeather` (`false`) |
| **Behavior & Tiling** | `hideTaskbar` (`true`), `enableTaskbarHookDll` (`true`), `autoHideFullscreen` (`true`), `altHotkeys` (`false`), `customAltTab` (`true`), `diagnosticsLog` (`false`), `tilingEnabled` (`false`), `tilingGapPx` (`4`), `tilingOuterGapPx` (`4`), `tilingMasterRatio` (`0.56`), `tilingLayout` (`"master"`) |

## CLI Flags

Communicates with the running instance via single-instance IPC (see [User Guide → CLI Flags](docs/guide.md#8-cli-flags--single-instance-ipc) for details):

| Flag | Description |
|---|---|
| `--open <dashboard\|launcher\|controlcenter\|controlcenter-net\|session\|alttab\|notifications\|tray\|none>` | Open a drawer or close the active drawer |
| `--dock <show\|hide>` | Force-reveal or hide the right-edge Dock |
| `--theme <dark\|light>` | Switch dark/light mode |
| `--osd` | Show current volume OSD |
| `--toast <message>` | Push an info toast notification |
| `--exit` | Gracefully exit running instance & restore taskbar |
| `--shell-boot` | Start `explorer.exe` if absent and hide native taskbar windows on creation |
| `--install-startup` / `--uninstall-startup` | Install or remove the elevated Task Scheduler logon task (prompts UAC) |

## Build from Source

Requires **w64devkit** (GCC + CMake 3.20+ + Ninja — no Visual Studio Build Tools needed):

```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Output: `build\winlite-pp.exe` and `build\winlite-pp-hook.dll`

To package the NSIS setup executable locally, run `installer\build-installer.ps1 -Version 1.2.2`.

# WinLite++ User Guide

Welcome to the complete user guide for **WinLite++** (v1.2.4), a native C++20 desktop shell for Windows 10/11 built with Win32, Direct2D, DirectWrite, DirectComposition, WIC, and CoreAudio.

- Back to [README](../README.md)
- Keyboard & mouse shortcuts: [Keybinds Reference](keybinds.md)
- `shell.json`, `dock.json`, themes & profiles: [Customization Guide](customization.md)

---

## 1. Installation, Upgrade & Uninstall

### Standard Install
1. Download `WinLitePP-Setup-1.2.4.exe` (and optional `.sha256` checksum) from the latest release.
2. Run the setup wizard. No administrator privileges are required (`RequestExecutionLevel user`).

- **Default directory**: `%LOCALAPPDATA%\Programs\WinLitePP`
- **Installed files**: `winlite-pp.exe`, `winlite-pp-hook.dll`, `README.md`, `Uninstall.exe`
- **Optional components**: Start Menu shortcut (on by default), Desktop shortcut (off by default), Launch on Windows startup (on by default).

### Silent Install
```powershell
.\WinLitePP-Setup-1.2.4.exe /S
```
To install to a custom folder:
```powershell
.\WinLitePP-Setup-1.2.4.exe /S /D=C:\Custom\Path
```
> Note: NSIS requires `/D=` to be the **last** argument and without quotes around the path.

### Upgrading
Running a newer installer over an existing installation automatically:
1. Checks whether a running `winlite-pp.exe` belongs to the target install directory (it leaves copies running from other folders untouched).
2. Sends `winlite-pp.exe --exit` and waits up to ~5 seconds for a clean shutdown and taskbar restore.
3. If `explorer.exe` still holds `winlite-pp-hook.dll` mapped lazily, renames the old DLL aside to `winlite-pp-hook.dll.<tick>.old` and marks it for deletion on reboot, then writes the new DLL cleanly.

### Uninstalling
Use Windows **Settings → Apps → WinLite++**, the Start Menu uninstall shortcut, or run:
```powershell
"$env:LOCALAPPDATA\Programs\WinLitePP\Uninstall.exe" /S
```
The uninstaller gracefully stops the running instance from that folder, removes installed files and shortcuts, removes the HKCU `Run` entry (only if it points to that installation), and cleans up any matching HKCU `Winlogon\Shell` override. User settings in `%USERPROFILE%\.config\winlite-pp\` are **preserved by default** (interactive uninstall prompts before deleting them; silent uninstall never deletes them).

---

## 2. Startup Flow & Architecture

WinLite++ starts alongside `explorer.exe` without modifying Windows system files:
1. Loads `%USERPROFILE%\.config\winlite-pp\shell.json` immediately and hides the Windows taskbar if `hideTaskbar` is `true` (default).
2. Creates the lightweight message/IPC window (`WinLitePPMsgWnd`), checks the single-instance mutex (`Local\WinLitePPShellMutex`), and paints the frame border and left bar on **frame 1**.
3. Loads pinned dock apps from `dock.json`, registers hotkeys, installs the low-level keyboard hook and event-driven fullscreen hooks, and registers the left AppBar work area (`reserveWorkArea: true`).
4. Runs heavy work asynchronously off the UI thread: wallpaper palette extraction, Start Menu `.lnk` indexing, SMTC media binding, and (only if `showWeather` is `true`) weather fetching.
5. Uses a `DwmFlush`-paced message loop that drops to **0% CPU** when idle and wakes on input, WinEvents, timers, or animations.

---

## 3. Modules & Overlays

### Left Bar (`barWidth`, default `46px`)
Always docked along the left edge (auto-hidden over fullscreen apps):
- **Brand / Launcher button** (top): Left-click toggles Launcher. Right-click opens menu (`Open Launcher`, `Open shell.json`, `Refresh Wallpaper Theme`, `Hide Windows Taskbar`, `Show Frame Border`, `Exit Shell`).
- **Workspace pills** (upper-mid): Click a dot to switch to that virtual desktop; scroll up/down to cycle desktops. Active pill expands and shows the number (configurable via `showWorkspaceNumbers`).
- **Tiling toggle pill** (below workspace pills): Shows tiled 2-pane icon when tiling is active or overlapping-squares icon when floating. **Left-click** toggles tiling/floating; **right-click** triggers an immediate retile.
- **Active window indicator** (center): Shows the foreground app icon and rotated title when vertical space allows (`showActiveWindowIcon`, `showActiveWindowTitle`).
- **Stacked clock** (lower-mid): Vertical HH/mm (and optional seconds) tabular clock (`clock24Hour`, `showClockSeconds`). Left-click toggles Dashboard; right-click opens menu (`Open Dashboard`, `Date & Time Settings`).
- **System Tray chevron**: Tiny pill above the status pill; left-click toggles the **System Tray Popup**.
- **Status pill** (lower): Groups:
  - **Notification bell** (with unread dot when > 0): Left-click toggles **Notifications Center**; right-click opens menu (`Open Notifications`, `Do Not Disturb`, `Clear All Notifications`).
  - **Network, Audio, and Battery** (battery only shown on hardware with a battery): Left-click toggles **Control Center**; right-click opens menu (`Open Control Center`, `Open System Tray`, `Night Light`, `Network Settings`, `Sound Settings`).
  - **Middle-click** the audio icon to toggle mute; **scroll** over the status pill or audio slot to adjust volume by ±5%.
- **Power button** (bottom, `showPowerButton`): Left-click toggles **Session Menu**; right-click opens quick power menu (`Open Session Menu`, `Lock`, `Sleep`, `Restart`, `Shut Down`).

When keyboard navigation is enabled (`altHotkeys: true` + `taskbarHotkeys: true`), `Alt+T` and `Alt+B` focus the bar zones for arrow/Tab/Enter navigation. See [Keybinds Reference](keybinds.md).

### Right-Edge Dock
Auto-hides by default (`dockAutoHide: true`) and reveals automatically on the empty desktop or when hovering the right edge:
- Groups pinned apps (`dock.json` order, accessible via `Win+1`–`9` when `dockWinHotkeys: true`) and running unpinned apps Windows-taskbar style, separated by a divider.
- Shows running indicators and optional window count badges (`dockShowWindowCount`).
- **Multi-window flyout**: Hovering or clicking an app with 2+ open windows opens a picker listing individual windows, a **+** button (for pinned apps) to open a new instance, click to switch, and **×** to close individual windows.
- **Pin / Unpin**: Right-click a pinned icon to unpin; right-click a running unpinned icon to pin; click the **+** button at the bottom of the dock to pin the currently active window.
- **PE-first icon extraction**: Reads icons directly from `.exe`/`.ico`/`.dll`/`.lnk` target resources before falling back to Explorer's shell cache, so portable apps always show their real icon without shortcut arrows.

### Dashboard (Top-Center)
Auto-hides with the same rules as the Dock (also toggleable via `Win+Shift+D`, clicking the clock, or hovering the top-center edge):
- **Header**: Time-based greeting, user name, full date, and system uptime pill (plus weather refresh button when `showWeather` is `true`).
- **Media Card**: Connects to Windows SMTC (`GlobalSystemMediaTransportControls`) with fallback handling. Displays title, artist/source, animated equalizer bars while playing, Prev / Play-Pause / Next buttons, and a **click-to-seek** progress bar with timestamps.
- **Ambient Art / Weather Card**:
  - When `showWeather` is `false` (**default**): displays an animated, 100% offline ambient art card. **Click the card** to cycle between three modes:
    1. **Celestia** — atmospheric gradient, twinkling stars, shooting stars, and a ringed celestial orb.
    2. **ASCII** — 6-row animated ASCII moon, stars, landscape, and rolling ocean waves.
    3. **Orbit** — delicate orbital guide rings, sweeping arcs, and a rotating central spark.
  - When `showWeather` is `true`: displays cached weather from `wttr.in` (temperature, condition, H/L, city, humidity, wind). Click the card or refresh icon to update.
- **Mini Calendar**: 6×7 month grid highlighting today's date and weekend day headers.
- **System Gauges**: Smoothly animated ring gauges for **CPU**, **RAM**, and **Disk C:** — switches to a 2×2 layout including **Battery / Charging** on laptops.

### Launcher (Bottom-Center)
Open with bare `Win`, `Win+S`, clicking the brand button, or hovering the bottom-center edge (when opened by edge hover, it auto-hides when the cursor leaves unless you start typing or open a context menu):
- **Fuzzy App Search**: Indexes Start Menu `.lnk` shortcuts (`FOLDERID_Programs` and `FOLDERID_CommonPrograms`), skipping uninstall entries and highlighting matched characters.
- **Windows Settings Search**: Built-in entries (`ms-settings:`) with keyword matching: `Settings`, `Display Settings`, `Sound Settings`, `Network Settings`, `Bluetooth Settings`, `Windows Update`, `Apps Settings`, `Personalization`.
- **Recency Boost**: Each launch increments the app's counter in `%USERPROFILE%\.config\winlite-pp\recency.json` and adds `+8` per launch to its match score.
- **Right-click Context Menu** (on app rows): `Open`, `Run as administrator`, `Pin / Unpin from Dock`, `Open file location` (Explorer `/select,`), and `Copy path`. Also press `Ctrl+P` to quickly pin the selected app.
- **Launcher Settings**: Controlled by `launcherMaxResults` (default `12`, applies when searching), `launcherShowMath`, and `launcherShowCommands`.

### Control Center (Bottom-Right)
Open with `Win+A` or clicking the status pill (Network/Audio/Battery slots):
- **Header**: User avatar, username, uptime, **Admin** badge (when running elevated), Settings button (`shell.json`), and Exit button.
- **2×4 Quick Toggles**:
  1. **Wi-Fi / Ethernet** (opens an in-drawer network submenu with Wi-Fi radio toggle, refresh, available networks list, signal bars, click-to-connect, and Network Settings link)
  2. **Bluetooth** (opens `ms-settings:bluetooth`)
  3. **Dark Mode / Light Mode**
  4. **DND** (Do Not Disturb)
  5. **Keep Awake** (`SetThreadExecutionState` display/system sleep prevention)
  6. **Hide Bar / Bar Hidden** (toggles native Windows taskbar visibility)
  7. **Border** (toggles screen frame border)
  8. **Night Light** (toggles Windows 10 blue-light filter via registry, or opens `ms-settings:nightlight` if unsupported)
- **Sliders Card**: Interactive **Volume** slider + mute button and **Brightness** slider (via DDC/CI `dxva2`; shows unavailable notice when monitor does not support DDC/CI). Both sliders support mousewheel scrolling.
- **Autostart Strip**: Live toggle to enable/disable launch on Windows sign-in (`HKCU\...\Run` with zero UAC).
- **Footer Strip**: Wallpaper palette refresh button and Dark/Light toggle pill.

### Session / Power Menu (Right-Center)
Open with `Win+X` or clicking the power button on the Bar. Top-to-bottom order:
1. **Shutdown** *(destructive — two-click confirmation)*
2. **Restart** *(destructive — two-click confirmation)*
3. **Sign Out** *(destructive — two-click confirmation)*
4. **Sleep** *(immediate)*
5. **Lock** *(immediate)*

Clicking a destructive item once arms it (`Click again`) with a draining progress bar lasting `sessionConfirmTimeoutSec` (default `3.0` seconds). Pressing `Esc` disarms it first; pressing `Esc` again closes the menu. Arrow keys and `Enter`/`Space` work too.

### Alt+Tab Switcher Overlay
Replaces the native Windows Alt+Tab switcher when `customAltTab` is `true` (default):
- Press `Alt+Tab` / `Alt+Shift+Tab` to cycle and release `Alt` to switch.
- Press `Ctrl+Alt+Tab` for **sticky mode** (stays open after releasing modifiers).
- Top strip shows **All** desktops plus individual desktop tabs (`1`–`9` or `0` for All) and a **+** button to create a new virtual desktop. Double-click or middle-click a desktop tab to switch to that desktop immediately.
- Use arrow keys, mouse wheel, click to switch, `W` / `Delete` / middle-click / **×** to close a window, and `Esc` to cancel.
- Works even when Task Manager or an elevated window has focus because `winlite-pp-hook.dll` intercepts Explorer's Alt+Tab `WM_HOTKEY` / `SC_NEXTWINDOW` / `SC_PREVWINDOW` and hands off foreground permission.

### System Tray Popup
Open via the small chevron above the status pill on the Left Bar:
- Read-only enumeration of both the main Windows notification area (`Shell_TrayWnd → TrayNotifyWnd → SysPager → ToolbarWindow32`) and the overflow popup (`NotifyIconOverflowWindow → ToolbarWindow32`).
- Uses `winlite-pp-hook.dll` shared memory (`TrayIconShm`) as a fallback to read icon bitmaps from Explorer's `HIMAGELIST` when an app has already destroyed its `TRAYDATA::hIcon`.
- **Left-click**, **double-click**, and **right-click** forward real mouse messages to the owning app so native popup menus appear at the cursor.
- Includes a refresh button and hover status bar showing the icon tooltip.

### Notifications Center (Top-Right)
Open via `Win+N` or clicking the bell icon in the Bar status pill:
- Shows notification history (newest first) with unread badge, app name, relative timestamp, accent stripe, and wrapped body text.
- Header buttons: **DND** toggle and **Clear All**.
- Hover a card to reveal its **×** dismiss button. Opening the panel automatically marks notifications as read.

### OSD Pill & Toast Stack (Passive, Click-Through)
- **OSD Pill** (right-center): Vertical pill for **Volume / Mute** (including hardware media keys when `suppressNativeVolumeOsd` is `true`) and **Brightness**; horizontal pill for **Tiled / Floating** state changes. Auto-hides after `osdDurationMs` (default `1600ms`).
- **Toast Stack** (top-right): Animated `Info`, `Success`, `Warning`, and `Error` cards with draining timeout bars (`toastDurationMs`, default `2200ms`, max `maxToasts` = `4`). Because the passive overlay window is click-through (`HTTRANSPARENT`), toasts never block mouse clicks underneath and the rendered `×` icon is visual only — cards auto-dismiss when their timeout bar drains.

---

## 4. Launcher Built-in Commands (`>`) & Math Evaluator (`=`)

### Built-in `>` Commands
Type `>` in the Launcher to browse and fuzzy-filter built-in commands:

| Command | Shown in `>` list | Action & Notes |
|---|---|---|
| `>dark` | Yes | Switch to Dark mode |
| `>light` | Yes | Switch to Light mode |
| `>wall` | Yes | Refresh dynamic wallpaper palette (dispatcher aliases: `wallpaper`, `theme`) |
| `>lock` | Yes | Lock workstation |
| `>sleep` | Yes | Put PC to sleep |
| `>signout` | Yes | Sign out of Windows and restore taskbar (alias: `logout`) |
| `>restart` | Yes | Restart computer and restore taskbar (alias: `reboot`) |
| `>shutdown` | Yes | Shut down computer and restore taskbar (alias: `poweroff`) |
| `>taskbar` | Yes | Toggle Windows taskbar visibility |
| `>border` | Yes | Toggle screen frame border |
| `>elevate` | Yes | Relaunch WinLite++ elevated as Administrator (alias: `admin`) |
| `>startup` | Yes | Toggle launch on Windows sign-in (HKCU `Run`, zero UAC). *Note: its autocomplete subtitle still reads "Install instant logon task", but running it toggles autostart ON/OFF.* |
| `>settings` | Yes | Open `shell.json` in default editor (alias: `config`) |
| `>weather` | Yes | Refresh weather data (requires `showWeather: true`) |
| `>keys` | Yes | Open interactive keyboard shortcuts cheatsheet (supports sub-filtering, e.g. `>keys dock`) |
| `>exit` | Yes | Gracefully exit WinLite++ and restore taskbar (alias: `quit`) |

> **Known gap with tiling commands**: `src/main.cpp`'s command dispatcher also handles `tile`, `float`, `retile`, `move1`, `move2`, and `move3`, **but** those entries are currently omitted from the Launcher's autocomplete list (`AppIndexService::getBuiltinCommands()`). Typing them in the Launcher will return no results and pressing `Enter` will do nothing. To toggle tiling or retile, use the **Bar tiling pill** (left-click / right-click) or `Win+Shift+T`; to switch virtual desktops, use `Win+Shift+1/2/3` or the Bar workspace pills.

### `=` Math Evaluator
Prefix any query with `=` (when `launcherShowMath` is `true`) to evaluate it live with a recursive-descent parser (no `eval`). Press `Enter` to copy the formatted result to the clipboard.

- **Operators**: `+`, `-`, `*`, `/`, `%` (floating-point modulo), `^` (right-associative power), unary `+` / `-`
- **Implicit multiplication**: `2pi`, `2(3+4)`, `3sqrt(9)`
- **Grouping & numbers**: parentheses `(...)`, decimals, scientific notation (`1.5e-3`, `2E6`)
- **Constants**: `pi` (`π`), `tau` (`2π`), `e`
- **Functions** *(trig uses radians)*: `sqrt(x)`, `sin(x)`, `cos(x)`, `tan(x)`, `abs(x)`, `ln(x)`, `log(x)` (base 10), `exp(x)`, `floor(x)`, `ceil(x)`, `round(x)`
- **Examples**: `=2^8 + sqrt(144)` → `268`, `=2pi * 5` → `31.41592654`, `=100 % 7` → `2`

---

## 5. Tiling Window Manager Workflows

WinLite++ includes an optional native WinEvent + DWM-inset-aware tiling WM (`tilingEnabled: false` by default):

- **Toggle tiled / floating**: Press `Win+Shift+T` (customizable via `hotkeys.toggleTiling`) or **left-click** the tiling pill on the Left Bar. An OSD pill briefly confirms `Tiled` or `Floating`.
- **Retile immediately**: **Right-click** the tiling pill on the Left Bar.
- **Layouts** (`tilingLayout` in `shell.json`):
  - `"master"` — **Master-Stack**: one primary pane sized by `tilingMasterRatio` (`0.56` default, `0.25–0.80`) with remaining windows stacked on the right.
  - `"dwindle"` — **Dwindle**: recursively splits the remaining space in alternating directions.
- **Gaps**: Configured with `tilingGapPx` (inner gap, default `4`) and `tilingOuterGapPx` (outer gap, default `4`).
- **Behavior**:
  - Uses atomic `DeferWindowPos` commits and adjusts for DWM invisible frame borders (`DWMWA_EXTENDED_FRAME_BOUNDS`).
  - Respects the Bar AppBar work area (`reserveWorkArea: true`) so tiled and maximized windows never slide under the Left Bar or frame border.
  - `tilingRespectMaximized` (`true`): leaves maximized windows alone.
  - `tilingRestoreOnDisable` (`true`): restores previous window rects when toggling back to floating.
  - **Sticky fullscreen preservation**: Fullscreen windows are tracked per virtual desktop and are never forcibly retiled when switching desktops.
  - Desktop switches use a `150ms` settle timer before re-evaluating layout so windows don't jump mid-animation.

See [Customization Guide](customization.md) for all tiling configuration fields.

---

## 6. Virtual Desktops

WinLite++ integrates with Windows 10 virtual desktop COM interfaces (`IVirtualDesktopManagerInternal10`, `IApplicationViewCollection10`, `IVirtualDesktopPinnedApps10`):

- **Switch desktops**:
  - Click a pill on the Left Bar, or scroll up/down over the workspace pill container.
  - Press `Win+Shift+1`, `Win+Shift+2`, or `Win+Shift+3` (intercepted in the low-level keyboard hook so it works **even over fullscreen apps**).
  - Double-click or middle-click a desktop tab in the **Alt+Tab** overlay.
- **Create a desktop**: Open the **Alt+Tab** overlay and click the **+** button at the right end of the desktop strip.
- **Sticky shell windows**: All WinLite++ windows are pinned across all virtual desktops automatically so clicking them never pulls focus back to an old desktop.
- **Per-desktop state**: Each desktop tracks its own tiling layout and fullscreen status independently.

---

## 7. Autostart Options

WinLite++ supports three ways to launch automatically:

1. **Standard User Autostart (recommended, default in installer)**
   - Uses `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` (`WinLitePP` → `"<path>\winlite-pp.exe"`) and sets `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Serialize\StartupDelayInMSec = 0` to eliminate Windows' artificial logon delay.
   - **No admin/UAC prompt required.**
   - Toggle ON/OFF anytime via **Control Center → Autostart** or `>startup` in the Launcher.

2. **Elevated Task Scheduler Startup (optional)**
   - Registers a Task Scheduler task named `WinLitePP` with `LogonTrigger` (`PT0S` delay) and `RunLevel: HighestAvailable` so WinLite++ runs elevated on sign-in for full admin-window parity.
   - Requires UAC elevation once when installing or removing:
     ```powershell
     winlite-pp.exe --install-startup
     winlite-pp.exe --uninstall-startup
     ```

3. **Shell Boot Mode (`--shell-boot`)**
   - Intended if configured as a custom `Winlogon\Shell` replacement. On launch, WinLite++ starts `explorer.exe` if `Shell_TrayWnd` does not exist yet and runs a 8-second WinEvent + 15ms timer burst to hide `Shell_TrayWnd` / `Shell_SecondaryTrayWnd` the instant they are created.
   - The uninstaller automatically removes `HKCU\Software\Microsoft\Windows NT\CurrentVersion\Winlogon\Shell` if it points to that installation's `winlite-pp.exe`.

---

## 8. CLI Flags & Single-Instance IPC

WinLite++ enforces a single running instance via `Local\WinLitePPShellMutex`. When you run `winlite-pp.exe` with arguments while another instance is already open, those arguments are forwarded over `WM_COPYDATA` to `WinLitePPMsgWnd` and executed immediately.

### Boot & Startup Flags (processed before IPC)
| Flag | Description |
|---|---|
| `--shell-boot` | Start `explorer.exe` if absent and hide native taskbar windows as they appear (ignored when forwarded to a running instance). |
| `--install-startup` | Create the elevated `WinLitePP` Task Scheduler logon task (prompts UAC if needed) and exit. |
| `--uninstall-startup` | Delete the `WinLitePP` Task Scheduler task (prompts UAC if needed) and exit. |

### Runtime IPC Flags
| Flag | Values / Argument | Description |
|---|---|---|
| `--open` | `dashboard`, `launcher`, `controlcenter`, `controlcenter-net`, `session`, `alttab`, `notifications`, `tray`, `none` | Open the specified drawer (`controlcenter-net` opens directly to the Network submenu), or `none` to close the active drawer/dashboard. |
| `--dock` | `show`, `hide` | Force-reveal or hide the right-edge Dock. |
| `--theme` | `dark`, `light` | Switch Dark or Light theme. |
| `--osd` | *(none)* | Display the current volume OSD pill. |
| `--toast` | `<message>` | Push an info toast titled `"System"` with the given message. |
| `--exit` | *(none)* | Gracefully exit the running instance, unregister AppBar, unhook Explorer, and restore the Windows taskbar. |

### Examples
```powershell
winlite-pp.exe --open controlcenter-net
winlite-pp.exe --theme light
winlite-pp.exe --toast "Backup complete"
winlite-pp.exe --dock show
winlite-pp.exe --exit
```

---

## 9. Explorer Hook & Taskbar Suppression

When `hideTaskbar` (`true`) and `enableTaskbarHookDll` (`true`) are enabled, WinLite++ installs a lightweight companion DLL (`winlite-pp-hook.dll`) strictly into matching `explorer.exe` UI threads:

- **Thread-targeted hooks**:
  - `WH_CALLWNDPROC` + `SetWindowSubclass` on `Shell_TrayWnd`, `Shell_SecondaryTrayWnd`, and `Progman`.
  - `WH_GETMESSAGE` on those windows plus `ApplicationManager_DesktopShellWindow` and multitasking/staging windows (`ForegroundStaging`, `MultitaskingViewFrame`, `TaskSwitcherWnd`, `TaskSwitcherOverlayWnd`).
- **Taskbar hiding**: Blocks `SWP_SHOWWINDOW`, clears `WS_VISIBLE` during style changes, applies an empty window region (`CreateRectRgn(0,0,0,0)`), swallows `WM_PAINT`/`WM_NCHITTEST`, and intercepts `SC_TASKLIST`.
- **Win10 Start menu vtable hook**: On Windows 10 RS1–22H2 (builds `14393–19045`), hooks `IImmersiveLauncher10RS::ShowStartView` (slot 3, verified to point inside `twinui.pcshell.dll` / `twinui.dll`) to suppress the native Start menu cleanly and open the WinLite++ Launcher instead. On Windows 11 (22000+), this vtable hook is skipped automatically.
- **Elevated / Task Manager parity**: Explorer forwards intercepted `Win` taps (`WinLitePP_RemoteWinTap`) and `Alt+Tab` (`WinLitePP_RemoteAltTab`) to WinLite++ after calling `AllowSetForegroundWindow(hostPid)`, allowing Launcher and Alt+Tab to open even when an elevated window has focus.
- **Crash safety**:
  - The DLL pins itself inside `explorer.exe` before installing subclass or vtable pointers so an unexpected exit never leaves dangling callbacks.
  - Shared memory (`Local\WinLitePP_TaskbarHook_Shm`) and a kernel alive event (`Local\WinLitePP_TaskbarHook_Alive`) let the hook detect immediately if WinLite++ dies or is force-killed — it then restores the vtable slot, unsubclasses itself, clears the empty region, and shows the Windows taskbar again.
  - `WinLite++` also registers `atexit`, console control, unhandled exception, `WM_QUERYENDSESSION`, and `WM_ENDSESSION` handlers to restore the AppBar and taskbar.

---

## 10. Privacy & Offline Default

- WinLite++ includes **zero telemetry, analytics, or auto-updaters**.
- It makes **no network connections by default** (`"showWeather": false`).
- When you opt in to weather (`"showWeather": true` in `shell.json`), it queries `https://wttr.in` over WinHTTP. Leaving `weatherCity` empty lets `wttr.in` infer your location from IP. Fetched data is cached locally at `%USERPROFILE%\.config\winlite-pp\weather.json`. Setting `weatherRefreshMinutes` below `30` triggers earlier refreshes from the main timer; values from `30` to `240` effectively refresh every `30` minutes due to the weather service's internal 30-minute loop and cache TTL.

---

## 11. Recovery & Troubleshooting

| Situation | How to Fix |
|---|---|
| Want to temporarily see your desktop without WinLite++ | Press **`Alt+Shift+S`** to hide/show the shell (also unregisters the AppBar while hidden). |
| Need to exit cleanly right now | Press **`Alt+Shift+Q`**, click the Exit button in Control Center header, or run `winlite-pp.exe --exit`. |
| Windows taskbar didn't come back after a hard kill | Launch `winlite-pp.exe` and exit cleanly with `Alt+Shift+Q` — or open Task Manager (`Ctrl+Shift+Esc`), find **Windows Explorer**, and click **Restart**. |
| Prefer to keep the Windows taskbar visible | Set `"hideTaskbar": false` in `%USERPROFILE%\.config\winlite-pp\shell.json` (or toggle it in **Control Center → Bar Hidden** / `>taskbar`). |
| Suspect an incompatibility with the Explorer hook DLL | Set `"enableTaskbarHookDll": false` in `shell.json` and restart WinLite++. Basic `ShowWindow` hiding still works if `hideTaskbar` is `true`. |
| Need low-level hook / taskbar diagnostics | Set `"diagnosticsLog": true` in `shell.json`. WinLite++ and `winlite-pp-hook.dll` emit timestamped diagnostics via `OutputDebugStringW` (not a log file on disk) — capture them with Sysinternals **DebugView**. |
| Remove elevated startup task or Winlogon override | Run `winlite-pp.exe --uninstall-startup` (Task Scheduler), toggle **Control Center → Autostart** off (HKCU `Run`), or delete `HKCU\Software\Microsoft\Windows NT\CurrentVersion\Winlogon\Shell` if previously set manually. |
| Reset all settings to defaults | Exit WinLite++ and delete `%USERPROFILE%\.config\winlite-pp\shell.json`. Defaults are recreated automatically on next launch. |

---

## 12. Building from Source

### Prerequisites
- **w64devkit** (GCC with C++20 support, CMake 3.20+, Ninja, `windres`) — no Visual Studio Build Tools required.
- **NSIS** (`makensis`) — only needed if building the setup installer.

### Build Binaries
```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```
Outputs:
- `build\winlite-pp.exe` — main desktop shell executable (statically linked against libgcc/libstdc++)
- `build\winlite-pp-hook.dll` — companion Explorer taskbar hook DLL

### Optional UIAccess Build Flag
```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DWINLITE_UIACCESS=ON
```
Embeds `src/app.uiaccess.manifest` (`uiAccess="true"`). Only use this if you Authenticode-sign the executable and install it into a trusted directory such as `Program Files`.

### Build the NSIS Installer
```powershell
pwsh -File installer/build-installer.ps1 -Version 1.2.4
```
Optional switches:
- `-SkipBuild` — package the already-built `build\winlite-pp.exe` and `build\winlite-pp-hook.dll`
- `-BuildDir <path>` — custom CMake build directory (default: `build`)
- `-OutDir <path>` — custom output directory (default: `dist`)

Outputs `dist\WinLitePP-Setup-1.2.4.exe` and `dist\WinLitePP-Setup-1.2.4.exe.sha256`.

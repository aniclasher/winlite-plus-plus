# WinLite++ Customization Guide

This guide documents every configuration file, `shell.json` option, theme token, geometry rule, animation setting, and `dock.json` schema in WinLite++, verified directly against the current C++ source code.

For day-to-day usage, CLI flags, and built-in Launcher commands, see [guide.md](guide.md). For hotkey syntax, every modifier/key alias, and in-module shortcuts, see [keybinds.md](keybinds.md). For project overview and installation, see [README.md](../README.md).

---

## 1. Configuration Files & Locations

All user files live in:

```text
%USERPROFILE%\.config\winlite-pp\
```

| File | Purpose | Created / Updated |
|---|---|---|
| `shell.json` | Main shell configuration (70 top-level options + `hotkeys` object with 7 bindings = **77 settings**). | Auto-created with defaults on first launch if missing. Updated when toggling certain runtime options (theme, border, taskbar, tiling). |
| `dock.json` | Ordered JSON array of pinned apps shown in the right-edge Dock (and targeted by `Win+1..9`). | Seeded with detected default apps (Explorer, Browser, Terminal, Notepad, Settings) when missing or empty; updated when pinning/unpinning via UI. |
| `recency.json` | Flat JSON object mapping lowercase launcher app keys to integer launch counts (`{ "key": count }`) for recency boosting. | Created and updated automatically when launching apps from the Launcher. |
| `weather.json` | Local cache of the last `wttr.in` weather response (trimmed to minimal weather fields — omits raw IP/request/lat/lon metadata). File modified time tracks the 30-minute TTL. | Created **only** when `"showWeather": true`. Not created in the default offline configuration. |

### Diagnostics Output (No Log File)

WinLite++ does **not** write a `.log` file to disk. When `"diagnosticsLog": true`, diagnostic lines are emitted via Win32 `OutputDebugStringW` (including via the `diagnosticsLog` field in shared memory `Local\WinLitePP_TaskbarHook_Shm`) with three distinct prefixes:
- `[HH:MM:SS.mmm] [WinLite++ Power] ` — from `PowerService` (`src/platform/power.cpp`)
- `[WinLite++ Hook] ` — from `winlite-pp-hook.dll` (`src/hook/taskbar_hook.cpp`, no timestamp)
- `[WinLite++] ` — from the main shell message handler (`src/main.cpp`, no timestamp)

View them using **Sysinternals DebugView** or an attached debugger.

---

## 2. Loading, Defaults, Clamping & Reloading

### How `shell.json` Is Loaded
- **Earliest load**: `loadConfig()` runs immediately at startup before graphics initialization, font loading, Dock loading, or app indexing so taskbar suppression and layout settings apply from frame 1.
- **File size limit**: Files larger than **1 MB** (`1,048,576` bytes) are ignored.
- **Encoding**: UTF-8 (a leading UTF-8 BOM is stripped automatically).
- **Comments**: The `shell.json` parser tolerates `//` single-line comments, **but** whenever WinLite++ writes `shell.json` back (for example, toggling dark mode, border, taskbar, or tiling), it re-serializes **strict JSON with no comments**, discarding any comments you added. Trailing commas are **not** accepted.
- **Backwards compatibility & missing keys**: Existing `shell.json` files continue working across upgrades. Any omitted key keeps its compiled default.
- **Type safety**: If a key has the wrong JSON type (for example, `"barWidth": "46"` instead of a number), that key falls back to its default without failing the rest of the file.
- **Clamping & normalization**: Numeric values outside their supported bounds are silently clamped on load. String enums (`weatherUnit`, `tilingLayout`) are normalized to canonical values (see reference tables below).
- **Invalid JSON fallback**: If `shell.json` fails to parse or the root value is not a JSON object, `loadConfig()` returns `false` and WinLite++ keeps all default settings. It does **not** overwrite your broken file automatically.

### Applying & Reloading Changes
There is **no automatic file watcher** on `shell.json`. Although an internal `ReloadConfig` action exists in `src/main.cpp`, it is not currently bound to a hotkey, Launcher command, UI button, or CLI flag.

To apply manual edits to `shell.json`:
1. Save `shell.json`.
2. Quit WinLite++ cleanly using **`Alt+Shift+Q`** or:
   ```powershell
   winlite-pp.exe --exit
   ```
3. Relaunch `winlite-pp.exe`.

> **Runtime changes that auto-save**: Toggling Dark/Light mode (`>dark` / `>light` / Control Center), refreshing wallpaper theme (`>wall`), toggling the Windows taskbar (`>taskbar` / Control Center), toggling the screen border (`>border` / Control Center), and toggling or cycling the tiling WM (`Win+Shift+T`, bar pill, `>tile` / `>float`) immediately write the full current `ShellConfig` back to `shell.json`.
>
> **Automatic wallpaper & system theme reload**: Changing your Windows wallpaper (`WM_SETTINGCHANGE` with `SPI_SETDESKWALLPAPER`) or Windows color set (`ImmersiveColorSet` / `WindowsThemeElement`) automatically re-extracts the palette and smoothly crossfades colors while running.

### Editing Quickly from the UI
- Run **`>settings`** (or **`>config`**) in the Launcher, click the settings gear in Control Center, or right-click the Bar brand icon → Settings to open `shell.json` in your default JSON/text editor (creates it first if missing).

---

## 3. Complete `shell.json` Reference

Every single key in `shell.json` is listed below with its **exact JSON key name**, type, compiled default value, clamping/accepted values, and runtime behavior.

### Theme, Colors & Fonts

| Key | Type | Default | Bounds / Values | Description |
|---|---|---|---|---|
| `darkMode` | `bool` | `true` | `true` / `false` | Uses the dark Material 3 palette when `true`, or the light palette when `false`. |
| `dynamicWallpaper` | `bool` | `true` | `true` / `false` | Extracts a dominant vibrant seed hue and saturation from your current Windows wallpaper using WIC to generate the tonal palette. When `false`, or when extraction fails on neutral/grayscale wallpapers, WinLite++ uses the built-in default palette. |
| `fallbackSeedHue` | `float` | `230.0` | *Unclamped* (degrees) | Stored as `state.seedHue` when `dynamicWallpaper` is `false` or wallpaper decoding fails. **Note**: in current source (`src/core/theme.cpp`), the fallback path returns the fixed `defaultDarkPalette()` / `defaultLightPalette()` slate-violet tokens rather than regenerating colors from `fallbackSeedHue`. |
| `surfaceAlpha` | `float` | `0.94` | `0.50` – `1.00` | Opacity of the primary `surface` color token (drawers, bar, dock, and panels). Higher values look more opaque; `1.0` disables transparency. |
| `fontSans` | `string` | `"Inter"` | Any installed font family | Primary UI sans-serif font. Falls back in order: `fontSans` → `Inter` → `Segoe UI Variable Text` → `Segoe UI`. |
| `fontMono` | `string` | `"Consolas"` | Any installed font family | Monospace font (timers, ASCII ambient mode, numeric readouts). Falls back in order: `fontMono` → `Cascadia Mono` → `JetBrains Mono` → `Consolas`. |
| `fontIcon` | `string` | `"Segoe MDL2 Assets"` | Any installed icon font | Icon glyph font. Falls back in order: `fontIcon` → `Segoe MDL2 Assets` → `Segoe Fluent Icons`. |
| `fontScale` | `float` | `1.0` | `0.75` – `1.50` | Global text size multiplier applied across shell typography. |
| `drawerCornerRadius` | `float` | `22.0` | `0.0` – `36.0` (px) | Corner radius used on open drawers (Dashboard, Launcher, Control Center, Session, Notifications, Tray). |

### Frame Geometry & Animations

| Key | Type | Default | Bounds / Values | Description |
|---|---|---|---|---|
| `borderEnabled` | `bool` | `true` | `true` / `false` | Draws the continuous rounded outer frame border around the monitor edge. |
| `borderThickness` | `float` | `6.0` | `0.0` – `24.0` (px) | Thickness of the outer screen frame border (automatically treated as `0` while hidden for fullscreen apps). |
| `borderRounding` | `float` | `18.0` | `0.0` – `40.0` (px) | Radius of the inner desktop cutout corners and the signature concave-corner fillets flowing from the frame into attached drawers. |
| `animScale` | `float` | `1.0` | `0.0` – `3.0` | Duration multiplier for Material 3 Expressive curves and palette crossfades. Set to `0.0` for instant snaps (minimal animation); values `> 1.0` slow animations down. |

> **Base animation curve durations** (before multiplying by `animScale`, from `src/core/anim.cpp`): `ExpressiveFastSpatial` `350ms`, `ExpressiveDefaultSpatial` `500ms`, `ExpressiveSlowSpatial` `650ms`, `ExpressiveFastEffects` `150ms`, `ExpressiveDefaultEffects` `200ms`, `ExpressiveSlowEffects` `300ms` (used by palette crossfades), `Linear` `150ms`.

### Bar, Workspaces & Clock

| Key | Type | Default | Bounds / Values | Description |
|---|---|---|---|---|
| `barWidth` | `float` | `46.0` | `34.0` – `72.0` (px) | Width of the left vertical bar. Note: `config.cpp` clamps to `34.0–72.0`, while `geom::barRect()` and AppBar reservation enforce a minimum effective width of **`36.0px`**. |
| `clock24Hour` | `bool` | `false` | `true` / `false` | Displays the stacked bar clock in 24-hour format (`true`) or 12-hour format (`false`). |
| `showClockSeconds` | `bool` | `false` | `true` / `false` | Shows seconds in the left bar clock. |
| `showActiveWindowTitle` | `bool` | `true` | `true` / `false` | Displays the rotated active window title along the left bar. |
| `showActiveWindowIcon` | `bool` | `true` | `true` / `false` | Displays the active window's icon above its title on the left bar. |
| `showWorkspaceNumbers` | `bool` | `true` | `true` / `false` | Renders numeric labels (`1`, `2`, …) inside workspace pills on the left bar. |
| `maxWorkspaces` | `int` | `5` | `2` – `10` | Minimum displayed count / cap on workspace indicator pills shown on the left bar (internally `bar.cpp` also caps at `kMaxWsDots = 12`). |
| `showStatusPill` | `bool` | `true` | `true` / `false` | Shows the stacked status pill (network, volume/mute, battery if present) near the bottom of the bar. |
| `showPowerButton` | `bool` | `true` | `true` / `false` | Shows the bottom power/session menu button on the left bar. |

### Dock

| Key | Type | Default | Bounds / Values | Description |
|---|---|---|---|---|
| `dockEnabled` | `bool` | `true` | `true` / `false` | Enables the right-edge pinned + running apps Dock. |
| `dockAutoHide` | `bool` | `true` | `true` / `false` | Auto-hides the Dock when a window is focused; reveals it on right-edge hover or when on the empty desktop. Set `false` to keep the Dock visible continuously (except in fullscreen or while a drawer is open). |
| `dockWinHotkeys` | `bool` | `true` | `true` / `false` | Enables `Win+1..9` via the low-level keyboard hook to launch or focus pinned Dock apps in `dock.json` order. |
| `dockIconSize` | `float` | `38.0` | `28.0` – `56.0` (px) | Slot/icon size for Dock items. Dock panel width scales automatically (`dockIconSize + 20px`), and pitch is `dockIconSize + 8px`. |
| `dockMaxPinned` | `int` | `9` | `1` – `15` | Maximum number of pinned items from `dock.json` displayed in the Dock. |
| `dockMaxRunning` | `int` | `6` | `0` – `12` | Maximum number of grouped unpinned running apps shown below the divider. Set `0` to show only pinned apps. Total visible slots are also bounded by monitor height. |
| `dockShowTooltips` | `bool` | `true` | `true` / `false` | Displays hover tooltips with app names beside Dock icons. |
| `dockShowWindowCount` | `bool` | `true` | `true` / `false` | Displays the badge count on apps that have multiple open windows. |
| `dockRevealDelayMs` | `int` | `0` | `0` – `1000` (ms) | Hover dwell delay before an auto-hidden Dock slides in from the right edge. |
| `dockHideDelayMs` | `int` | `280` | `0` – `3000` (ms) | Grace delay before the Dock slides back out after the cursor leaves. |
| `dockEdgeTriggerWidth` | `float` | `3.0` | `1.0` – `16.0` (px) | Width of the right-edge hover strip that triggers Dock reveal. |

### Launcher & Session

| Key | Type | Default | Bounds / Values | Description |
|---|---|---|---|---|
| `launcherMaxResults` | `int` | `12` | `4` – `32` | Maximum search results shown when filtering with a non-empty query. Browsing with an empty query or bare `>` is not truncated by this limit. |
| `launcherShowMath` | `bool` | `true` | `true` / `false` | Enables inline `=` math evaluation results in the Launcher. |
| `launcherShowCommands` | `bool` | `true` | `true` / `false` | Enables built-in `>` commands (including `>keys`) in the Launcher. |
| `sessionConfirmTimeoutSec` | `float` | `3.0` | `1.0` – `10.0` (s) | Seconds before a two-click confirmation on destructive Session Menu actions automatically disarms. |

### OSD, Toasts & Media

| Key | Type | Default | Bounds / Values | Description |
|---|---|---|---|---|
| `osdEnabled` | `bool` | `true` | `true` / `false` | Shows the right-center passive OSD pill for volume, mute, brightness, and tiling toggles. |
| `osdDurationMs` | `int` | `1600` | `400` – `6000` (ms) | How long the OSD pill stays visible before fading out. |
| `suppressNativeVolumeOsd` | `bool` | `true` | `true` / `false` | Intercepts hardware `VK_VOLUME_UP`, `VK_VOLUME_DOWN`, and `VK_VOLUME_MUTE` keys in the low-level keyboard hook so WinLite++ displays its own OSD instead of Windows' native volume flyout. |
| `toastsEnabled` | `bool` | `true` | `true` / `false` | Enables animated top-right toast notifications. |
| `maxToasts` | `int` | `4` | `1` – `10` | Maximum simultaneous toast cards displayed in the stack. |
| `toastDurationMs` | `int` | `2200` | `800` – `15000` (ms) | Default auto-dismiss duration for toast notifications. |
| `showMedia` | `bool` | `true` | `true` / `false` | Shows the SMTC media player card (title, artist, controls, animated equalizer, click-to-seek) inside the Dashboard. |

### Weather & Privacy / Offline Default

> **Offline by default**: WinLite++ does **not** make any network requests out of the box (`"showWeather": false`). When disabled, the Dashboard shows the animated offline **ambient art card** instead. Leaving `weatherCity` empty when `showWeather` is `true` allows `wttr.in` to infer your city from your public IP address.

| Key | Type | Default | Bounds / Values | Description |
|---|---|---|---|---|
| `showWeather` | `bool` | `false` | `true` / `false` | Opt-in toggle for fetching live weather from `https://wttr.in/?format=j1` and replacing the Dashboard's ambient art card with the weather card. |
| `weatherCity` | `string` | `""` | City name or empty | Location query passed URL-encoded to `wttr.in/<city>?format=j1`. Empty string uses IP-based geolocation on `wttr.in`. |
| `weatherUnit` | `string` | `"C"` | `"C"` or `"F"` | Temperature unit. Normalized on load/save: any string starting with `F`/`f` becomes `"F"`; everything else becomes `"C"`. |
| `weatherRefreshMinutes` | `int` | `30` | `5` – `240` (min) | Configured weather refresh interval. **Implementation note**: `WeatherService`'s cache TTL and background worker loop are hardcoded to `30` minutes (`src/platform/media.cpp`), while `src/main.cpp` explicitly triggers `refreshNow()` early when `weatherRefreshMinutes < 30`. In practice, values `5–29` refresh faster than 30 min; values `30–240` still refresh every **30 minutes**. |

### Taskbar, Explorer Hook & Fullscreen

| Key | Type | Default | Bounds / Values | Description |
|---|---|---|---|---|
| `hideTaskbar` | `bool` | `true` | `true` / `false` | Suppresses the Windows taskbar (`Shell_TrayWnd` / `Shell_SecondaryTrayWnd`) while WinLite++ is running and automatically restores it on clean exit, crash, or shutdown. Set `false` to keep the native Windows taskbar visible. |
| `enableTaskbarHookDll` | `bool` | `true` | `true` / `false` | Enables injecting `winlite-pp-hook.dll` into `explorer.exe` to intercept taskbar show/position messages, `SC_TASKLIST`, Start menu (`IImmersiveLauncher10RS::ShowStartView`), Explorer-owned `Alt+Tab`, and fallback tray icon bitmap extraction. Set `false` to avoid DLL injection (taskbar hiding falls back to Win32 API calls only). |
| `reserveWorkArea` | `bool` | `true` | `true` / `false` | Registers an `ABE_LEFT` Windows AppBar for the left bar (and an `ABE_RIGHT` AppBar when the dock is pinned with `dockAutoHide: false`) so maximized windows respect them instead of sliding underneath. Temporarily suspended during fullscreen. |
| `suppressWinShellKeys` | `bool` | `true` | `true` / `false` | Intercepts bare `Win` tap (opens Launcher) and `Win+A` / `Win+N` / `Win+X` / `Win+S` / `Win+Shift+D` so they route to WinLite++ drawers instead of Windows native shells. Leaves `Win+Shift+S` (Snipping Tool) and bare `Win+D` (Show Desktop) native. |
| `autoHideFullscreen` | `bool` | `true` | `true` / `false` | Automatically hides the shell, suspends AppBar reservation, and yields `Win`-key interception back to Windows when a fullscreen game or video player is active on the shell's monitor. Custom `Alt+Tab` stays active when `customAltTab` is `true`. |
| `keepTaskbarHiddenInFullscreen` | `bool` | `true` | `true` / `false` | Continues suppressing the native Windows taskbar even while WinLite++ itself is hidden for a fullscreen app (prevents taskbar flicker over games/videos). |
| `fullscreenDetectionTolerancePx` | `int` | `2` | `0` – `16` (px) | Pixel tolerance when deciding whether a window's visible bounds cover the full monitor rectangle (shared between fullscreen auto-hide and the tiling WM). |

### Edge Triggers & Alt+Tab

| Key | Type | Default | Bounds / Values | Description |
|---|---|---|---|---|
| `edgeTriggers` | `bool` | `true` | `true` / `false` | Gates hovering the **bottom-center** screen edge to auto-reveal the Launcher. Right-edge Dock and top-edge Dashboard hover triggers are independent of `edgeTriggers` (they follow `dockAutoHide`, `dockRevealDelayMs`, and `dockHideDelayMs`). |
| `edgeTriggerHeight` | `float` | `6.0` | `2.0` – `20.0` (px) | Vertical thickness of the bottom-center Launcher hover trigger strip (`2.0–20.0px`). For the top-edge Dashboard trigger, WinLite++ uses `clamp(max(dockEdgeTriggerWidth, edgeTriggerHeight), 2.0, 16.0)`. |
| `edgeTriggerDelayMs` | `int` | `80` | `0` – `1000` (ms) | Hover dwell delay before an edge trigger opens the Dashboard or Launcher. |
| `customAltTab` | `bool` | `true` | `true` / `false` | Replaces the native `Alt+Tab` switcher with WinLite++'s virtual-desktop-aware switcher (also registers `Ctrl+Alt+Tab` sticky mode). |
| `altTabShowAllDesktops` | `bool` | `true` | `true` / `false` | Initial scope for the `Alt+Tab` overlay: `true` shows windows across all virtual desktops; `false` shows only the current desktop. |

### Tiling Window Manager

WinLite++ includes an optional native tiling WM (`src/platform/wm.cpp`) using WinEvent hooks, DWM invisible-border inset compensation, `WM_GETMINMAXINFO` clamping, and atomic `DeferWindowPos` commits. It automatically skips shell hosts, tool windows, non-resizable windows (`!WS_THICKFRAME`), hung apps, and fullscreen windows (preserving sticky fullscreen across virtual desktop switches).

| Key | Type | Default | Bounds / Values | Description |
|---|---|---|---|---|
| `tilingEnabled` | `bool` | `false` | `true` / `false` | Enables automatic window tiling on launch. Safe opt-in default (`false`). Toggle anytime via `Win+Shift+T`, the bar pill, or `>tile` / `>float`. |
| `tilingGapPx` | `int` | `4` | `0` – `48` (px) | Inner gap between adjacent tiled windows. |
| `tilingOuterGapPx` | `int` | `4` | `0` – `64` (px) | Outer margin between tiled windows and the monitor's usable work area (after AppBar/frame reservation). |
| `tilingMasterRatio` | `float` | `0.56` | `0.25` – `0.80` | Fraction of usable width/height allocated to the master pane (in `master` layout) or the first split (in `dwindle` layout). |
| `tilingLayout` | `string` | `"master"` | `"master"` or `"dwindle"` | `"master"` places one master pane on the left and stacks remaining windows vertically on the right; `"dwindle"` recursively alternates splits along the longer dimension. Normalized case-insensitively on load/save (any value other than `"dwindle"` becomes `"master"`). |
| `tilingRespectMaximized` | `bool` | `true` | `true` / `false` | Leaves intentionally maximized windows untouched instead of forcing them back into tile slots. |
| `tilingRestoreOnDisable` | `bool` | `true` | `true` / `false` | Restores saved window placements when tiling is turned off. |

### Hotkeys & Diagnostics

See [keybinds.md](keybinds.md) for the complete hotkey parser syntax (every accepted modifier alias and key name), `Win` key interception caveats, and troubleshooting.

| Key | Type | Default | Bounds / Values | Description |
|---|---|---|---|---|
| `altHotkeys` | `bool` | `false` | `true` / `false` | Registers the `Alt+*` drawer hotkeys (`hotkeys.launcher`, `hotkeys.dashboard`, `hotkeys.controlCenter`, `hotkeys.session`) via `RegisterHotKey`. **Off by default** so editors/apps keep all `Alt+*` shortcuts. |
| `taskbarHotkeys` | `bool` | `true` | `true` / `false` | Active only when `altHotkeys` is `true`. Additionally registers `Alt+T` (focus bar), `Alt+B` (focus tray), `Alt+A` (Control Center), `Alt+S` (Launcher), and `Alt+1..9` (switch virtual desktop). |
| `diagnosticsLog` | `bool` | `false` | `true` / `false` | Emits diagnostic trace messages to `OutputDebugStringW` from both `winlite-pp.exe` and `winlite-pp-hook.dll`. |

**Nested `hotkeys` object** (7 keys):

| JSON Key | Type | Default | Always Registered? | Description |
|---|---|---|---|---|
| `hotkeys.launcher` | `string` | `"Alt+Space"` | Only when `altHotkeys: true` | Toggle Launcher. |
| `hotkeys.dashboard` | `string` | `"Alt+D"` | Only when `altHotkeys: true` | Toggle Dashboard. |
| `hotkeys.controlCenter` | `string` | `"Alt+C"` | Only when `altHotkeys: true` | Toggle Control Center. |
| `hotkeys.session` | `string` | `"Alt+X"` | Only when `altHotkeys: true` | Toggle Session / Power Menu. |
| `hotkeys.toggleShell` | `string` | `"Alt+Shift+S"` | **Always** | Hide/show the entire shell (pause/panic toggle). |
| `hotkeys.exitShell` | `string` | `"Alt+Shift+Q"` | **Always** | Cleanly exit WinLite++ and restore the Windows taskbar. |
| `hotkeys.toggleTiling` | `string` | `"Win+Shift+T"` | **Always** | Toggle native tiling WM. Intercepted via low-level keyboard hook when `Win` is included (works over fullscreen), or `RegisterHotKey` otherwise. |

---

## 4. Ready-to-Copy `shell.json` Profiles

Remember: `shell.json` only needs the keys you want to override (missing keys automatically use defaults), and comments are omitted here so the snippets remain valid even if WinLite++ re-saves the file.

### Minimal / Compact (Subtle Border, Tight Bar, Low Clutter)

```json
{
  "borderThickness": 4,
  "borderRounding": 14,
  "drawerCornerRadius": 16,
  "barWidth": 40,
  "surfaceAlpha": 0.96,
  "showActiveWindowTitle": false,
  "showWorkspaceNumbers": false,
  "dockIconSize": 32,
  "dockMaxRunning": 4,
  "dockShowTooltips": false,
  "toastsEnabled": true,
  "maxToasts": 2,
  "toastDurationMs": 1800
}
```

### Tiling-First Power User (`dwindle`, `Alt+*` Hotkeys Enabled, Always-On Dock Off)

```json
{
  "tilingEnabled": true,
  "tilingLayout": "dwindle",
  "tilingGapPx": 6,
  "tilingOuterGapPx": 6,
  "tilingMasterRatio": 0.55,
  "tilingRespectMaximized": false,
  "tilingRestoreOnDisable": true,
  "altHotkeys": true,
  "taskbarHotkeys": true,
  "clock24Hour": true,
  "showClockSeconds": false,
  "maxWorkspaces": 6,
  "launcherMaxResults": 16,
  "dockEnabled": false,
  "edgeTriggers": false,
  "animScale": 0.65,
  "hotkeys": {
    "launcher": "Alt+Space",
    "dashboard": "Alt+D",
    "controlCenter": "Alt+C",
    "session": "Alt+X",
    "toggleShell": "Alt+Shift+S",
    "exitShell": "Alt+Shift+Q",
    "toggleTiling": "Win+Shift+T"
  }
}
```

### Light Mode + Custom Weather (Opt-In Online)

```json
{
  "darkMode": false,
  "dynamicWallpaper": true,
  "surfaceAlpha": 0.92,
  "fontSans": "Segoe UI Variable Text",
  "fontScale": 1.05,
  "showWeather": true,
  "weatherCity": "Tokyo",
  "weatherUnit": "C",
  "weatherRefreshMinutes": 30,
  "showMedia": true,
  "clock24Hour": true
}
```

### Low-Animation / Keep Windows Taskbar Visible

```json
{
  "hideTaskbar": false,
  "enableTaskbarHookDll": false,
  "suppressWinShellKeys": false,
  "customAltTab": false,
  "dockWinHotkeys": false,
  "animScale": 0.0,
  "borderEnabled": false,
  "reserveWorkArea": true,
  "dockAutoHide": true,
  "osdEnabled": true,
  "suppressNativeVolumeOsd": false
}
```

---

## 5. Customizing Pinned Dock Apps (`dock.json`)

Path: `%USERPROFILE%\.config\winlite-pp\dock.json`

### Schema
`dock.json` is a JSON array of objects. Each entry supports exactly three string fields:

| Field | Required | Description |
|---|---|---|
| `name` | No | Display label shown in tooltips and multi-window flyouts. If omitted or empty, defaults to the executable filename without extension. |
| `path` | Yes | Full path to an `.exe`, `.lnk` shortcut, executable on `PATH`, or `ms-settings:` URI. Entries with an empty `path` are ignored. |
| `args` | No | Optional command-line arguments passed when launching the app. |

> **Parser caveat**: Unlike `shell.json`, `dock.json` uses a minimal parser (`src/platform/apps.cpp`) that **does not** tolerate `//` comments or non-string field values (unknown keys are ignored only if their value is a JSON string). Always keep `dock.json` strict JSON with string values only.

### Example `dock.json`

```json
[
  {
    "name": "Explorer",
    "path": "C:\\Windows\\explorer.exe",
    "args": ""
  },
  {
    "name": "Terminal",
    "path": "C:\\Users\\You\\AppData\\Local\\Microsoft\\WindowsApps\\wt.exe",
    "args": ""
  },
  {
    "name": "Code",
    "path": "C:\\Users\\You\\AppData\\Local\\Programs\\Microsoft VS Code\\Code.exe",
    "args": ""
  },
  {
    "name": "Notepad",
    "path": "C:\\Windows\\System32\\notepad.exe",
    "args": ""
  },
  {
    "name": "Settings",
    "path": "ms-settings:",
    "args": ""
  }
]
```

### Editing via UI vs Manually
- **Via UI**: Pin the active window with the pin button at the bottom of the Dock, or right-click a running/pinned Dock slot to pin/unpin. Changes are saved immediately to `dock.json`.
- **Manually**: Edit `dock.json` to reorder entries (order also determines **`Win+1..9`** assignments), rename tooltips, add custom `args`, or point to portable `.exe` files / `.lnk` shortcuts. Restart WinLite++ to reload manual edits to `dock.json`.
- **Resetting defaults**: Delete `dock.json` (or make it `[]`) and restart WinLite++. WinLite++ will re-seed Explorer, Browser (first found of Brave/Chrome/Edge/Firefox), Terminal (first found of `wt.exe`/`pwsh.exe`/`powershell.exe`), Notepad, and Settings.

---

## 6. Themes, Fonts, Dynamic Wallpaper & Ambient Art

### Built-In Default Palettes (Material 3 Expressive)
Used when `dynamicWallpaper` is `false` or when the wallpaper cannot be decoded / is mostly neutral grayscale:

| Token | Dark Default | Light Default |
|---|---|---|
| `surface` | `#121318` (alpha = `surfaceAlpha`) | `#FAF8FF` (alpha = `surfaceAlpha`) |
| `surfaceContainerLowest` | `#0D0E13` | `#FFFFFF` |
| `surfaceContainerLow` | `#1A1B21` | `#F4F2FA` |
| `surfaceContainer` | `#1E1F25` | `#EEECF4` |
| `surfaceContainerHigh` | `#282930` | `#E8E6EE` |
| `surfaceContainerHighest` | `#33343B` | `#E2E1E9` |
| `primary` | `#B8C4FF` | `#4E5B92` |
| `onPrimary` | `#202C61` | `#FFFFFF` |
| `primaryContainer` | `#374479` | `#DCE1FF` |
| `onPrimaryContainer` | `#DCE1FF` | `#07164B` |
| `secondary` | `#C3C5DD` | `#5A5D72` |
| `tertiary` | `#E4BAD9` | `#75546F` |
| `error` | `#FFB4AB` | `#BA1A1A` |
| `onSurface` | `#E3E1E9` | `#1A1B21` |
| `onSurfaceVariant` | `#C6C5D0` | `#45464F` |
| `outlineVariant` | `#45464F` | `#C6C5D0` |

Custom per-token hex overrides are not currently supported in `shell.json`; colors come from either the built-in default palettes above or dynamic wallpaper extraction.

### Dynamic Wallpaper Seed Extraction
- **Source priority**: WinLite++ prefers `%APPDATA%\Microsoft\Windows\Themes\TranscodedWallpaper` (so slideshows and theme packs reflect what is actually rendered), falling back to `SPI_GETDESKWALLPAPER`.
- **Sampling algorithm**: Decodes via WIC, scales down to `64×64`, groups non-neutral pixels (`value >= 0.10`, `saturation >= 0.12`, `alpha >= 0.50`) into 36 ten-degree hue buckets weighted by `saturation^1.3 × value`, smooths adjacent buckets, and computes a circular weighted mean hue and saturation.
- **Fallback**: If the image cannot be decoded or the winning smoothed score is `< 4.0` (monochrome/grayscale wallpaper), WinLite++ falls back to the built-in default Dark/Light palette.
- **Palette derivation**: Uses subtle tinted surface chroma (`6%–16%`), an analogous secondary hue (`+12°`), an expressive tertiary hue (`+62°`), and a luminance contrast guard on `onPrimary`.
- **Live updates**: Changes to the wallpaper or Windows theme trigger asynchronous re-extraction and a smooth `ExpressiveSlowEffects` (`300ms × animScale`) crossfade. You can also run **`>wall`** in the Launcher to force a re-extract.

### Custom Fonts
Font lookup runs through DirectWrite using exact family names (`src/core/draw_surface.cpp`):
- **`fontSans`**: `cfg.fontSans` → `Inter` → `Segoe UI Variable Text` → `Segoe UI`
- **`fontMono`**: `cfg.fontMono` → `Cascadia Mono` → `JetBrains Mono` → `Consolas`
- **`fontIcon`**: `cfg.fontIcon` → `Segoe MDL2 Assets` → `Segoe Fluent Icons`

If a configured font name is misspelled or not installed, DirectWrite silently selects the next installed fallback.

### Dashboard Offline Ambient Art Modes
When `"showWeather": false` (the default), the Dashboard displays an animated offline canvas in place of the weather card. **Left-click the card** to cycle through the 3 modes:
1. **Celestia** — aurora atmosphere with a tilted ringed celestial orb and orbiting moon.
2. **ASCII** — animated 6-row monospace landscape with twinkling stars, drifting crescent moon, and rolling ocean waves.
3. **Orbit** — delicate rotating orbital guide rings, arc sweeps, and a central 4-point celestial spark.

Note: The selected ambient mode is kept in memory only (it resets to **Celestia** on restart; there is no `shell.json` key for the initial mode).

---

## 7. Troubleshooting

### Invalid JSON or edits ignored
- Make sure there are **no trailing commas** and all keys/strings use double quotes (`"`).
- Remember that `shell.json` must be under **1 MB** and its root must be `{ ... }`.
- Validate your file quickly in PowerShell:
  ```powershell
  Get-Content "$env:USERPROFILE\.config\winlite-pp\shell.json" -Raw | ConvertFrom-Json | Out-Null
  ```
- Remember that editing `shell.json` while WinLite++ is running does **not** hot-reload; quit with `Alt+Shift+Q` (or `winlite-pp.exe --exit`) and relaunch.
- Note that UI toggles re-save `shell.json` using WinLite++'s current in-memory settings. If you edited `shell.json` and then clicked a toggle before restarting, your manual edits would be overwritten.

### Clamped / unexpected values
- If a number looks different after WinLite++ re-saves `shell.json`, it was clamped into its valid range (check Section 3).
- `barWidth` values of `34–35` are accepted and saved, but layout and AppBar reservation enforce a minimum effective width of `36px`.
- `weatherRefreshMinutes` values above `30` still refresh every `30` minutes due to the worker loop's 30-minute wait interval.

### Taskbar or Explorer hook issues
- Set `"diagnosticsLog": true` in `shell.json`, restart WinLite++, and watch **DebugView** for `[WinLite++ Power]` messages.
- To run without injecting `winlite-pp-hook.dll` into `explorer.exe`, set `"enableTaskbarHookDll": false`.
- To keep the native Windows taskbar visible alongside WinLite++, set `"hideTaskbar": false`.

### Restoring default settings
1. Quit WinLite++ cleanly (`Alt+Shift+Q` or `winlite-pp.exe --exit`).
2. Delete or rename `%USERPROFILE%\.config\winlite-pp\shell.json` (and optionally `dock.json`, `recency.json`, or `weather.json`).
3. Relaunch `winlite-pp.exe` — fresh default `shell.json` and `dock.json` files will be created automatically.

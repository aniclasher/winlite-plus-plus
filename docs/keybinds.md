# WinLite++ Keybinds & Controls

This reference documents every global hotkey, keyboard hook shortcut, edge trigger, in-module keyboard/mouse control, hotkey parser rule, and troubleshooting step in WinLite++. Every binding and behavior listed here is verified directly against the WinLite++ source code.

> **Related Docs:** [User Guide](guide.md) · [Customization Reference](customization.md) · [README](../README.md)

---

## 1. Quick Reference: Global Hotkeys

WinLite++ uses two input mechanisms:
- **Kernel-dispatched `RegisterHotKey`:** Works globally over fullscreen apps and elevated/administrator windows (such as Task Manager), even when WinLite++ runs at normal (Medium) integrity.
- **Low-level keyboard hook (`WH_KEYBOARD_LL`) + optional Explorer hook (`winlite-pp-hook.dll`):** Used for `Win` key interception, custom `Alt+Tab`, hardware volume keys, `Win+Shift+1/2/3`, and `toggleTiling` when bound with `Win`.

### Configurable Hotkeys (`shell.json` → `"hotkeys"`)

| Action | Default | `shell.json` Key | Active by Default? | Over Fullscreen? | Over Elevated/Admin Windows? |
| --- | --- | --- | --- | --- | --- |
| **Hide / show shell** | `Alt+Shift+S` | `hotkeys.toggleShell` | Yes (always) | Yes | Yes |
| **Exit shell & restore taskbar** | `Alt+Shift+Q` | `hotkeys.exitShell` | Yes (always) | Yes | Yes |
| **Toggle tiling WM** | `Win+Shift+T` | `hotkeys.toggleTiling` | Yes (always) | Yes | Only if WinLite++ runs elevated (or rebind without `Win`) |
| **Toggle Launcher** | `Alt+Space` | `hotkeys.launcher` | No (`altHotkeys: false`) | No | Yes (when enabled) |
| **Toggle Dashboard** | `Alt+D` | `hotkeys.dashboard` | No (`altHotkeys: false`) | No | Yes (when enabled) |
| **Toggle Control Center** | `Alt+C` | `hotkeys.controlCenter` | No (`altHotkeys: false`) | No | Yes (when enabled) |
| **Toggle Session menu** | `Alt+X` | `hotkeys.session` | No (`altHotkeys: false`) | No | Yes (when enabled) |

> **Why are `Alt+*` hotkeys off by default?**
> `altHotkeys` defaults to `false` in `shell.json` so editors and IDEs keep all `Alt+*` shortcuts free. Set `"altHotkeys": true` to enable the four `Alt+*` drawer bindings plus the extra taskbar-style `Alt+*` bindings below.

### Fixed `RegisterHotKey` Bindings

| Shortcut | Action | Required Config | Over Fullscreen? | Over Elevated/Admin Windows? |
| --- | --- | --- | --- | --- |
| `Ctrl+Alt+Tab` | Open **sticky** Alt+Tab switcher (stays open after releasing `Alt`) | `customAltTab: true` (default) | No | Yes |
| `Alt+S` | Toggle Launcher | `altHotkeys: true` + `taskbarHotkeys: true` | No | Yes |
| `Alt+A` | Toggle Control Center | `altHotkeys: true` + `taskbarHotkeys: true` | No | Yes |
| `Alt+T` | Focus Left Bar (top zone: Brand) | `altHotkeys: true` + `taskbarHotkeys: true` | No | Yes |
| `Alt+B` | Focus Left Bar (Status / Control Center pill) | `altHotkeys: true` + `taskbarHotkeys: true` | No | Yes |
| `Alt+1` – `Alt+9` | Switch to virtual desktop 1–9 (only if desktop exists) | `altHotkeys: true` + `taskbarHotkeys: true` | No | Yes |

### Fixed Hook-Intercepted Shortcuts (`WH_KEYBOARD_LL` & Explorer Hook)

| Shortcut | Action | Required Config | Over Fullscreen? | Over Elevated/Admin Windows? |
| --- | --- | --- | --- | --- |
| `Win` (bare tap) | Toggle Launcher | `hideTaskbar: true` or `suppressWinShellKeys: true` | No | Yes via Explorer hook (`winlite-pp-hook.dll`) or when elevated |
| `Win+S` | Toggle Launcher *(keeps `Win+Shift+S` Snipping Tool native)* | `suppressWinShellKeys: true` (default) | No | Only when elevated |
| `Win+A` | Toggle Control Center | `suppressWinShellKeys: true` (default) | No | Only when elevated |
| `Win+N` | Toggle Notifications | `suppressWinShellKeys: true` (default) | No | Only when elevated |
| `Win+X` | Toggle Session / Power menu | `suppressWinShellKeys: true` (default) | No | Only when elevated |
| `Win+Shift+D` | Toggle Dashboard *(keeps bare `Win+D` Show Desktop native)* | `suppressWinShellKeys: true` (default) | No | Only when elevated |
| `Win+1` – `Win+9` | Launch or focus pinned Dock app slot 1–9 | `dockWinHotkeys: true` (default) | No | Only when elevated |
| `Win+Shift+1` – `Win+Shift+3` | Switch to virtual desktop 1, 2, or 3 | Always enabled | Yes | Only when elevated |
| `Alt+Tab` / `Alt+Shift+Tab` | Custom desktop-linked window switcher (forward / backward) | `customAltTab: true` (default) | No | Yes via Explorer hook (`winlite-pp-hook.dll`) or when elevated |
| `Esc` *(while Alt+Tab open)* | Cancel Alt+Tab switcher without switching windows | `customAltTab: true` (default) | — | Same as Alt+Tab |
| `Volume Up` / `Volume Down` / `Mute` | Adjust volume by **±2%** or toggle mute using WinLite++ OSD | `suppressNativeVolumeOsd: true` (default) | Volume changes; OSD hides in fullscreen | Only when elevated |

> **Preserved Windows Shortcuts:** `Win+D` (Show Desktop), `Win+Shift+S` (Snipping Tool), `Win+Arrow` (native Snap), and `Win+Tab` (Task View) are intentionally left untouched for Windows.

### Screen-Edge Mouse Triggers

| Screen Edge | Opens | Config Options | Auto-Hide Behavior |
| --- | --- | --- | --- |
| **Bottom edge** *(center, `min(420, width × 26%)` px wide)* | Launcher | `edgeTriggers` (`true`), `edgeTriggerHeight` (`6` px), `edgeTriggerDelayMs` (`80` ms) | Auto-hides after `dockHideDelayMs` (`280` ms) when cursor leaves, unless you start typing or open a context menu |
| **Right edge** *(14%–86% of screen height)* | Dock | `dockEnabled` (`true`), `dockAutoHide` (`true`), `dockEdgeTriggerWidth` (`3` px), `dockRevealDelayMs` (`0` ms), `dockHideDelayMs` (`280` ms) | Independent of `edgeTriggers`; also reveals on empty desktop |
| **Top edge** *(across Dashboard width)* | Dashboard | Uses `dockAutoHide`, `dockRevealDelayMs`, `dockHideDelayMs`, and `max(dockEdgeTriggerWidth, edgeTriggerHeight)` clamped to `2–16` px | Independent of `edgeTriggers`; also reveals on empty desktop unless manually dismissed |

---

## 2. How to Use Every Keybind

### Launcher (`Win` tap, `Win+S`, or `Alt+Space` / `Alt+S`)
1. Tap `Win` or press `Win+S` (or hover the bottom edge).
2. Type to fuzzy-search Start Menu apps and built-in Windows Settings pages (`ms-settings:`).
   - Type `>` to list and run built-in commands (e.g., `>dark`, `>light`, `>wall`, `>taskbar`, `>border`, `>keys`).
   - Type `>keys` to open the built-in shortcut cheatsheet, or `>keys <filter>` to filter it.
   - Type `=` followed by a math expression (e.g., `=2^8 + sqrt(144)`). Press `Enter` to copy the result to the clipboard.
3. Press `Enter` to launch/run the highlighted item, or `Ctrl+P` to pin an app to the Dock.
4. Press `Esc` once to clear a non-empty query, or again to close the Launcher.

### Dashboard (`Win+Shift+D`, or `Alt+D`)
1. Press `Win+Shift+D` or click the clock on the Left Bar.
2. View greeting, uptime, media controls, calendar, system gauges, and either weather (`showWeather: true`) or animated ambient art (`showWeather: false`).
3. Click the ambient art card to cycle through all 3 modes (`Celestia`, `ASCII`, `Orbit`).
4. Toggle `Win+Shift+D` again (or press `Esc` if focused) to dismiss.

### Control Center (`Win+A`, or `Alt+C` / `Alt+A`)
1. Press `Win+A` or click the Network/Audio/Battery area of the Left Bar Status pill.
2. Click any of the 2×4 quick toggle tiles (Wi-Fi/Ethernet, Bluetooth, Dark/Light Mode, DND, Keep Awake, Hide Bar, Border, Night Light).
3. Drag or scroll over the Volume (and Brightness, if supported) sliders.
4. Press `Esc` to back out of the Network submenu, or again to close Control Center.

### Session / Power Menu (`Win+X`, or `Alt+X`)
1. Press `Win+X` or click the Power button at the bottom of the Left Bar.
2. Use `↑` / `↓` to select **Shutdown**, **Restart**, **Sign Out**, **Sleep**, or **Lock**.
3. Press `Enter` or `Space` (or left-click):
   - **Sleep** and **Lock** run immediately.
   - **Shutdown**, **Restart**, and **Sign Out** are protected by **two-click confirmation** — the button turns red, reads `Click again`, and drains over `sessionConfirmTimeoutSec` (default `3.0` s). Click or press `Enter`/`Space` a second time to execute. WinLite++ restores the Windows taskbar automatically before signing out, restarting, or shutting down.

### Custom Alt+Tab Switcher (`Alt+Tab` / `Alt+Shift+Tab` / `Ctrl+Alt+Tab`)
1. **Quick switch:** Hold `Alt` and tap `Tab` (or `Shift+Tab` for previous). Release `Alt` to switch immediately to the selected window.
2. **Sticky mode:** Press `Ctrl+Alt+Tab` to keep the switcher open without holding `Alt`. Navigate with `Tab`, `Shift+Tab`, or arrow keys, then press `Enter` or `Space` to switch.
3. **Filter by virtual desktop:** While open, press `0` (or `Numpad 0`) for **All** desktops, or `1`–`9` (or `Numpad 1`–`9`) to filter to a specific desktop. If the selected desktop has no windows and is not your current desktop, pressing `Enter` switches to that desktop.
4. **Close a window:** Highlight a card and press `W` or `Delete` (or middle-click / click its top-left `×`).
5. **Cancel:** Press `Esc` to close the switcher without changing focus.

> **Over Elevated Windows / Task Manager:** WinLite++'s Explorer hook (`winlite-pp-hook.dll`) intercepts `Alt+Tab`'s `WM_HOTKEY` and `SC_NEXTWINDOW` / `SC_PREVWINDOW` inside `explorer.exe` and calls `AllowSetForegroundWindow` for WinLite++. This lets the custom switcher appear even when Task Manager or an admin app has focus.

### Hide / Show Shell (`Alt+Shift+S`)
- Press `Alt+Shift+S` at any time to immediately hide all WinLite++ overlays and release reserved work area (`AppBar`).
- Press `Alt+Shift+S` again to bring the shell back. This binding is always active, including over fullscreen apps.

### Clean Exit (`Alt+Shift+Q`)
- Press `Alt+Shift+Q` to cleanly terminate WinLite++, unregister the `AppBar`, unhook `WH_KEYBOARD_LL` and Explorer hooks, and restore the Windows taskbar.
- You can also exit from the Control Center header power button, the Left Bar Brand right-click menu (`Exit Shell`), or the Launcher command `>exit`.

### Tiling Window Manager Toggle (`Win+Shift+T`)
- Press `Win+Shift+T` (or click the layout icon pill directly below the workspace dots on the Left Bar) to toggle auto-tiling on/off.
- An OSD pill displays **Tiled** or **Floating**, and the new state is saved to `shell.json` (`tilingEnabled`).
- When bound with `Win` (the default), this hotkey is handled in `WH_KEYBOARD_LL` and works even while the shell is hidden for a fullscreen app.

### Virtual Desktop Switching (`Win+Shift+1/2/3` & `Alt+1..9`)
- Press `Win+Shift+1`, `Win+Shift+2`, or `Win+Shift+3` to jump to virtual desktops 1, 2, or 3 (works even while hidden for fullscreen apps). Only desktops 1–3 are bound via `Win+Shift+1..3`.
- If you enable `altHotkeys: true` (with `taskbarHotkeys: true`), `Alt+1` through `Alt+9` switch to virtual desktops 1–9.
- Switching to a desktop index that does not exist shows a warning toast instead of creating one. Create new desktops using the `+` button in the Alt+Tab switcher.

### Escape Behavior Summary
- **Alt+Tab open:** Cancels switcher without switching focus (intercepted globally in `WH_KEYBOARD_LL`).
- **Launcher:** Closes open context menu → else clears non-empty search query → else closes Launcher.
- **Control Center:** Exits Network submenu → else closes Control Center.
- **Session Menu:** Disarms pending two-click confirmation → else closes Session Menu.
- **Left Bar keyboard focus:** Releases keyboard focus ring back to previous window.
- **Tray Popup / Notifications / Dashboard (when focused):** Closes the overlay.

---

## 3. In-Module Keyboard & Mouse Controls

### Launcher
| Input | Action |
| --- | --- |
| Type text | Fuzzy-search apps & Windows Settings (up to 120 characters) |
| `>` prefix | Search & run built-in commands (`>keys` opens shortcut cheatsheet; `>keys <text>` filters it) |
| `=` prefix | Evaluate math (`+ - * / % ^ ( )`, implicit multiply like `2pi` / `2(3+4)`, `pi`, `tau`, `e`, `sqrt`, `sin`, `cos`, `tan`, `abs`, `ln`, `log`, `exp`, `floor`, `ceil`, `round`) |
| `↑` / `↓` | Select previous / next result (wraps around) |
| `Page Up` / `Page Down` | Jump by one page (6 rows) |
| `Home` / `End` | Jump to first / last result (when query is empty, or with `Ctrl+Home` / `Ctrl+End` anytime) |
| `Enter` | Launch app, run command, copy math result, or jump to drawer from `>keys` |
| `Ctrl+P` | Pin selected app to the Dock *(pin only; does not unpin)* |
| `Backspace` / `Ctrl+Backspace` | Delete last character / delete previous word |
| `Esc` | Close context menu → clear query → close Launcher |
| Mouse hover / wheel | Hover selects row; wheel scrolls 1.5 rows per notch |
| Left-click row / `×` button | Activate row / clear search query |
| Right-click app row | Open context menu: **Open**, **Run as administrator**, **Pin/Unpin from Dock**, **Open file location**, **Copy path** (`↑`/`↓`, `Enter`/`Space`, `Esc` also work inside the menu) |

### Alt+Tab Switcher
| Input | Action |
| --- | --- |
| `Tab` / `Shift+Tab` | Select next / previous window (wraps around) |
| `←` / `→` / `↑` / `↓` | Move selection across the card grid (wraps around) |
| `Enter` / `Space` / release `Alt` | Switch to selected window (or to the filtered desktop if empty) |
| `0` / `Numpad 0` | Show windows from **All** desktops |
| `1`–`9` / `Numpad 1`–`9` | Filter to Desktop 1–9 (when that desktop exists) |
| `W` / `Delete` | Close selected window |
| `Esc` | Cancel without switching |
| Left-click card / `×` | Switch to window / close window |
| Middle-click card | Close window |
| Left-click desktop tab | Filter grid to that desktop (or **All**) |
| Double-click (≤ 380 ms) or middle-click desktop tab | Switch Windows to that virtual desktop and close switcher |
| Left-click `+` button | Create a new Windows virtual desktop |
| Mouse wheel | Cycles selection when ≤ 3 rows; scrolls grid (64 px/notch) when > 3 rows |

### Left Bar
| Zone | Left-Click | Right-Click | Middle-Click | Scroll Wheel |
| --- | --- | --- | --- | --- |
| **Brand icon** | Toggle Launcher | Menu: Launcher, `shell.json`, Refresh Wallpaper Theme, Hide Taskbar, Show Frame Border, Exit Shell | — | — |
| **Workspace dots** | Switch to clicked workspace | — | — | Cycle previous (up) / next (down) |
| **Tiling pill** | Toggle tiling WM on/off | Force retile (`RetileNow`) | — | — |
| **Clock** | Toggle Dashboard | Menu: Open Dashboard, Date & Time Settings | — | — |
| **Tray chevron** | Toggle System Tray popup | — | — | — |
| **Bell (in Status pill)** | Toggle Notifications | Menu: Open Notifications, Do Not Disturb, Clear All Notifications | — | Adjust volume **±5%** |
| **Network / Audio / Battery (in Status pill)** | Toggle Control Center | Menu: Control Center, System Tray, Night Light, Network Settings, Sound Settings | Mute/unmute *(Audio slot)* | Adjust volume **±5%** |
| **Power button** | Toggle Session menu | Menu: Session Menu, Lock, Sleep, Restart, Shut Down | — | — |

**Left Bar Keyboard Focus Mode** *(requires `altHotkeys: true` and `taskbarHotkeys: true`)*:
- `Alt+T` focuses zone `0` (Brand); `Alt+B` focuses zone `4` (Status / Control Center pill).
- Zones: `0` Brand, `1` Workspaces, `2` Clock, `3` Bell, `4` Status Pill, `5` Power.
- `Tab` / `↓` next zone · `Shift+Tab` / `↑` previous zone · `←` / `→` cycle workspaces when on zone `1` (otherwise prev/next zone) · `Enter` / `Space` activate (cycles workspace forward on zone `1`) · `Esc` exit focus mode.

### Dock & Multi-Window Flyout
| Input | Action |
| --- | --- |
| Left-click slot (0–1 windows) | Launch app, or focus/cycle its window |
| Hover or left-click slot (≥ 2 windows) | Open multi-window picker flyout |
| Right-click pinned slot | Unpin from Dock |
| Right-click unpinned running slot | Pin to Dock (up to `dockMaxPinned`, max 15) |
| Left-click `+` button at bottom | Pin the currently active foreground window |
| Flyout: left-click window row / `×` | Switch to window / close window |
| Flyout: left-click header `+` *(pinned apps)* | Launch a new instance |

### Dashboard
| Input | Action |
| --- | --- |
| Left-click refresh button or Weather card *(`showWeather: true`)* | Refresh weather forecast |
| Left-click ambient art card *(`showWeather: false`)* | Cycle art modes: **Celestia (1/3)** → **ASCII (2/3)** → **Orbit (3/3)** |
| Left-click Prev / Play-Pause / Next | Media transport controls |
| Left-click media progress bar | Seek to clicked timestamp *(when duration > 0.5 s)* |
| `Esc` *(when focused)* | Close Dashboard |

### Control Center
| Input | Action |
| --- | --- |
| Left-click header gear / power | Open `shell.json` / cleanly exit WinLite++ |
| Left-click 2×4 quick toggles | Wi-Fi/Ethernet (opens Network submenu), Bluetooth (Windows Settings), Dark/Light Mode, DND, Keep Awake, Hide Bar, Border, Night Light |
| Click / drag Volume or Brightness slider | Set level immediately |
| Click Volume mute icon | Toggle mute |
| Mouse wheel over Volume or Brightness row | Adjust level by **±4%** |
| Left-click Autostart strip | Toggle launch on sign-in |
| Left-click refresh icon / theme toggle pill | Re-extract wallpaper colors / toggle Dark/Light Mode |
| Network submenu controls | Back arrow, Refresh scan, Wi-Fi radio toggle, click Wi-Fi row to connect, scroll list, Windows Network Settings link |
| `Esc` | Back out of Network submenu, or close Control Center |

### Session Menu
| Input | Action |
| --- | --- |
| Order | **Shutdown**, **Restart**, **Sign Out**, **Sleep**, **Lock** |
| `↑` / `↓` | Move focus (moving away cancels any armed confirmation) |
| `Enter` / `Space` / Left-click | Execute **Sleep** / **Lock** immediately; arm then execute **Shutdown** / **Restart** / **Sign Out** within `sessionConfirmTimeoutSec` (`1.0–10.0` s, default `3.0` s) |
| `Esc` | Disarm confirmation first, or close Session Menu |

### Tray Popup
| Input | Action |
| --- | --- |
| Left-click header refresh | Rescan system tray icons |
| Left-click icon | Send left-click to owning app |
| Double-click icon (≤ 380 ms) or middle-click | Send double-click to owning app |
| Right-click icon | Open owning app's native context menu |
| Mouse wheel | Scroll grid (44 px/notch when overflowing) |
| `Esc` | Close Tray Popup |

### Notifications & Toasts
| Overlay | Controls |
| --- | --- |
| **Notifications drawer** | Left-click `DND` pill (toggle Do Not Disturb), `Clear All`, or per-card `×` on hover; scroll wheel (48 px/notch); `Esc` to close. Stores up to 40 newest items. |
| **Toasts** | Passive click-through overlay (`WS_EX_TRANSPARENT` / `HTTRANSPARENT` on the passive window), so the rendered `×` icon is visual only — toasts auto-dismiss after `toastDurationMs` (default `2200` ms) and are capped by `maxToasts` (default `4`). |

---

## 4. How to Customize Keybinds

Edit the `"hotkeys"` object inside:
```text
%USERPROFILE%\.config\winlite-pp\shell.json
```

See [Customization Reference](customization.md) for the full `shell.json` schema.

### Exact Hotkey Parser Syntax (`src/core/config.cpp`)
- **Delimiter:** `+` separates tokens.
- **Whitespace & Case:** All whitespace is stripped and characters are uppercased before parsing — `"ctrl + shift + t"`, `"Ctrl+Shift+T"`, and `"CTRL+SHIFT+T"` are identical.
- **Auto-applied flag:** `MOD_NOREPEAT` is automatically added to every parsed binding so holding a key does not spam repeats.
- **Modifiers & keys:** Combine zero or more modifiers with one key token. If multiple key tokens appear, the last one wins.

#### Accepted Modifier Names
| Canonical | Accepted Aliases | Win32 Flag |
| --- | --- | --- |
| `Alt` | `ALT` | `MOD_ALT` |
| `Ctrl` | `CTRL`, `CONTROL` | `MOD_CONTROL` |
| `Shift` | `SHIFT` | `MOD_SHIFT` |
| `Win` | `WIN`, `SUPER`, `META` | `MOD_WIN` |

#### Accepted Key Names
| Category | Accepted Tokens |
| --- | --- |
| **Named keys** | `SPACE`, `TAB`, `ENTER` / `RETURN`, `ESC` / `ESCAPE` |
| **Letters** | Single ASCII letter `A`–`Z` |
| **Digits** | Single ASCII digit `0`–`9` |
| **Function keys** | `F1`–`F12` *(out-of-range values like `F0` or `F13`–`F24` are silently ignored and leave the key unset, failing only if no valid key token is present)* |

> **Not supported by the parser:** Arrow keys, `Delete`/`Insert`/`Home`/`End`/`PageUp`/`PageDown`, punctuation/OEM keys, numpad keys, media keys, `F13`–`F24`, or standalone modifier-only bindings. Empty tokens between delimiters (like `Alt++D`) fail parsing immediately; a trailing `+` (like `Alt+D+`) stops the loop and still succeeds if a valid key was already parsed.

### Example `"hotkeys"` Configuration
```json
{
  "altHotkeys": true,
  "taskbarHotkeys": true,
  "hotkeys": {
    "launcher": "Ctrl+Space",
    "dashboard": "Super+Shift+D",
    "controlCenter": "Alt+C",
    "session": "Alt+X",
    "toggleShell": "Ctrl+Alt+H",
    "exitShell": "Ctrl+Alt+Q",
    "toggleTiling": "Ctrl+Shift+F10"
  }
}
```

### Disabling a Hotkey
- Setting `launcher`, `dashboard`, `controlCenter`, `session`, `toggleShell`, or `exitShell` to `""` (empty string) or an invalid string causes `parseHotkey()` to return `false`, so WinLite++ skips `RegisterHotKey` — effectively disabling that binding.
- **Exception — `toggleTiling`:** If `toggleTiling` is empty or invalid, WinLite++ **falls back to `Win+Shift+T`** instead of disabling it.
- To disable the optional `Alt+*` group altogether, set `"altHotkeys": false`.
- To disable the fixed `Alt+T`, `Alt+B`, `Alt+A`, `Alt+S`, and `Alt+1..9` bindings while keeping your custom `hotkeys.*` bindings, set `"altHotkeys": true` and `"taskbarHotkeys": false`.

### Applying Changes (Restart Required)
WinLite++ reads `shell.json` and calls `registerAllHotkeys()` at startup (and on internal `ReloadConfig` actions), and **does not watch `shell.json` for live edits**. After changing `"hotkeys"`, `"altHotkeys"`, `"taskbarHotkeys"`, `"dockWinHotkeys"`, `"customAltTab"`, or `"suppressWinShellKeys"`, exit (`Alt+Shift+Q`) and relaunch `winlite-pp.exe`.

---

## 5. Troubleshooting Keybinds

### Windows or Another App Already Owns the Hotkey
WinLite++ does **not** log failed `RegisterHotKey` calls — if another application (or Windows itself) already registered a combo like `Alt+Space` or `Ctrl+Space`, the binding fails silently.
- Check for conflicts with PowerToys Run, Everything, VS Code, browser shortcuts, or GPU overlays.
- Rebind the conflicting key in `shell.json` (for example, change `hotkeys.launcher` from `"Alt+Space"` to `"Ctrl+Alt+Space"` or `"Alt+F2"`).
- Remember that `launcher`, `dashboard`, `controlCenter`, and `session` require `"altHotkeys": true` to register at all.

### `Win` Key Shortcuts & Fullscreen Caveats
- **Hook safety bypass:** If WinLite++'s UI thread stalls for more than `1500` ms, `LowLevelKeyboardProc` automatically bypasses interception so keyboard input never freezes.
- **Fullscreen games & videos:** While hidden for a fullscreen app (`autoHideFullscreen: true`), `WH_KEYBOARD_LL` stops intercepting `Alt+Tab`, bare `Win`, `Win+S/A/N/X`, `Win+Shift+D`, and `Win+1..9` so games keep native controls. `Alt+Shift+S`, `Alt+Shift+Q`, `Win+Shift+T` (tiling toggle), and `Win+Shift+1/2/3` remain active.
- **Elevated windows block Medium-IL hooks:** Without elevation, Windows UIPI prevents `WH_KEYBOARD_LL` from seeing keypresses while an administrator window or Task Manager is focused. `RegisterHotKey` bindings still work, or you can run WinLite++ elevated (via the scheduled logon task; see [User Guide](guide.md)).

### `Alt+Tab` or `Win` Key Over Task Manager / Elevated Windows
- Keep `"enableTaskbarHookDll": true` and make sure `winlite-pp-hook.dll` sits alongside `winlite-pp.exe`.
- On **Windows 10 (builds 14393–19045)**, the Explorer hook uses both `WH_GETMESSAGE` (`SC_TASKLIST`, `WM_HOTKEY` for `Alt+Tab`, `SC_NEXTWINDOW` / `SC_PREVWINDOW`) and a COM vtable patch on `IImmersiveLauncher10RS::ShowStartView`.
- On **Windows 11 (build 22000+)**, the `ShowStartView` vtable patch is intentionally skipped because Windows 11 uses a different Start hotkey path (`ShellRegisterHotKey`), while message-hook interception remains active.
- If `Alt+Tab` falls back to Windows' native switcher, ensure `"customAltTab": true` and you are not in fullscreen mode.

### Checking Diagnostics Logs
Set `"diagnosticsLog": true` in `shell.json` and restart WinLite++. WinLite++ writes live trace messages to the Windows debugger stream via **`OutputDebugStringW`** (there is no log file on disk). View them with **Sysinternals DebugView** (capture Win32) or a debugger attached to `winlite-pp.exe` / `explorer.exe`.

Look for prefixes:
- `[WinLite++] WinLitePP_RemoteWinTap received ...`
- `[WinLite++] WinLitePP_RemoteAltTab received ...`
- `[WinLite++ Power] Explorer hook active ...` / `Hook DLL missing` / `SetWindowsHookExW(...) failed`
- `[WinLite++ Hook] Suppressed queued WH_GETMESSAGE WM_HOTKEY(Alt+Tab)`
- `[WinLite++ Hook] Suppressed IImmersiveLauncher10RS::ShowStartView`

*(Note: `diagnosticsLog` traces Explorer hook, `Win` tap, and `Alt+Tab` handoff events; it does not emit messages for `RegisterHotKey` conflicts.)*

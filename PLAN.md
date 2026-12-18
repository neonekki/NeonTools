# Build prompt: a modern Start and search menu on top of Open-Shell

This folder holds this plan, `mockup-final.html` (design source), `preview.html` (4 static screens to open in a browser: home, search, Windows dark, light settings) and `src/` (Open-Shell source at commit `729c368`, 2026-11-07; its git history sits outside this repo in `C:\Projects\PicoStart-openshell.git`).
Ask for Opus 5.5 to start at phase 0.

## Your job

Fork https://github.com/Open-Shell/Open-Shell-Menu (MIT, C++) and replace its menu with a new one.
Keep Open-Shell's hook into `explorer.exe` and its hotkeys. Write a new native front end.
The result is a lightweight Start and search menu for Windows 11 that looks native and is better than stock.
The app is called PicoStart. It is for public release, so it must work on any Windows 11 x64 PC, with no runtime to install.

## Decisions already made

| Topic | Decision |
|---|---|
| UI tech | Plain Win32 and C++20, drawn with the Windows Composition visual layer (`Windows.UI.Composition`), Direct2D and DirectWrite. No XAML, no Windows App SDK, no .NET. |
| Process | One resident process, `PicoStart.exe`. It hides on close and never exits on a timer. |
| Code base | Fork Open-Shell. Keep the hook, redirect the menu open call to the new UI. |
| Repository | Local clone in `src/` for now. GitHub repository later, when the user asks. |
| Audience | Public release on GitHub and winget. English strings first, kept in one string table for later translation. |
| Platform | Windows 11 only, x64, bottom taskbar, left or centered taskbar alignment, multiple monitors with mixed scaling. |
| Opening | Win key and Start button. Shift+Win still opens the stock Windows menu. |
| Default theme | OLED black `#000000`, with transparency on. |
| Other themes | Windows default dark gray, light. |
| Accent | Normal Windows blue by default, user changeable. |
| Search in v1 | Apps, Windows settings, files, calculator, run commands, web search. |
| Extras in v1 | Drag to reorder pins, pin folders. |
| Not in v1 | Importing Windows pins. Anything not listed here. |
| Testing | No automated resource or performance measurement. Budgets below are estimates. The user tests everything by hand at the end. |

### Why this stack (decided 2026-12-18, replaces WinUI 3 and the 30 s idle exit)

- WinUI 3 needs the Windows App SDK runtime on every PC, or a self-contained build of about 60 MB.
- A WinUI 3 process probably uses 60 to 120 MB open and 0.6 to 1.5 s to cold start. The 30 s idle exit only hid that cost.
- The Composition visual layer ships inside Windows 11. A Win32 process using it probably uses 15 to 40 MB open.
- That process is small enough to stay resident. Every open is warm, so the idle timeout, the "warm on hover" idea and the "free memory after" setting are deleted.
- On hide, the process keeps its visual tree and calls `SetProcessWorkingSetSizeEx(-1, -1)`. Its RAM drops to a few MB, and pages fault back in from RAM on the next open.
- Springs and easing curves run as Composition animations on the compositor thread, as the motion table asks.
- Cost: no ready-made controls. The menu draws about 10 control types itself (tile, card, row, button, chip, toggle, text box, scroll list, popup menu, color swatches).
- The search text box uses a hidden real Win32 `EDIT` control as its input engine. It gives IME, clipboard, undo and selection for free. The menu draws its text and caret.
- Accessibility needs one UI Automation fragment provider class over the menu's element tree (name, role, bounds, invoke, selection, focus).

## What I like and dislike

Do:
- The layout and organization of the concept: Pinned, Recent, search bar, then user, settings cog and 5 power buttons.
- Large rounded corners and springy motion.
- Real Windows 11 look: Segoe UI Variable, Segoe Fluent Icons, each app's own shell icon, controls drawn to WinUI 3 sizes and states.
- Options to change colors.

Do not:
- No light or glow that follows the mouse.
- No accent line that curves around the search bar. The line is straight, along the bottom only.
- No subtitle on apps. "Installed • App" is bloat. Only files, settings and special rows get a subtitle.
- No search bar merged into a big bottom card.
- No widgets, ads, news or suggestions.

## Design reference

`mockup-final.html` is the design. It is a canvas template, so a plain browser does not run it.
Read it as source: it holds the exact sizes, colors, radii, motion curves, icon codes and behavior.
The live version is "Final · Mix" at https://claude.ai/artifact/QhktD7QzzK4qZ6VFAS7zeo (private to me).
Where the mockup and this file disagree, this file wins.

Glyph icons in the mockup stand in for app icons. The real menu shows each app's own icon.
The "N / neon" account chip stands for the signed-in user's name and picture.

### Sizes (at 100% scaling)

| Element | Size | Corner radius |
|---|---|---|
| Panel | 620 × 560, 18 padding, sits above the taskbar | 34 |
| Pinned tile | 6 per row, 86 high, 30 icon, 12 label | 24 |
| Recent card | 2 per row, 54 high | 20 |
| Search result row | 54 high, 56 pitch, 6 rows | 20 |
| Search bar | 46 high, 2 px accent line with 14 inset at the bottom | 14 |
| Footer buttons | 40 × 40 | round |
| Popup menu | 230 wide, 34 high rows | 22 outer, 16 rows |
| Settings card | 56 minimum height | 20 |

The panel sits above the Start button's monitor. It is centered with a centered taskbar and left-aligned with a left taskbar.

### Themes

| Token | OLED black | Windows dark | Light |
|---|---|---|---|
| Panel | `#000000` at 72% | `#2c2c2c` at 84% | `#f3f3f3` at 84% |
| Card | `#111111` | `#383838` | `#ffffff` |
| Text | `#ffffff` | `#ffffff` | `#1b1b1b` |
| Secondary text | `#b6b6b6` | `#c8c8c8` | `#575757` |
| Accent | `#60cdff` | `#60cdff` | `#0067c0` |
| Border | white 11% | white 11% | black 9% |

- Buttons, cards and the search bar are see-through layers with no outline: white 5.5% on dark themes, white 50% on light. They are solid only with transparency off.
- The Start button has no box of its own. It sits flush on the taskbar and only tints on hover.
- Transparency applies to all three themes, OLED black included. The toggle off gives solid colors.
- Windows "Transparency effects" off, or battery saver, also gives solid colors.
- Light theme darkens app glyph colors and any custom accent until contrast is at least 4.5:1.
- A custom menu color is a fourth option. It is darkened so white text stays readable.
- Windows high contrast mode overrides all of this.

### Motion

| Event | Motion |
|---|---|
| Open | Slide up 64 px and fade, 400 ms, `cubic-bezier(.1,.9,.2,1)` |
| Pinned tiles | Spring in, 420 ms, 16 ms stagger |
| Tile hover | Lift 5 px, scale 1.16, soft shadow in the icon color, `cubic-bezier(.2,1.6,.4,1)` |
| Selection pill | Slides between rows, 280 ms, `cubic-bezier(.2,1.35,.35,1)` |
| Page change | Slide 40 px sideways, 200 ms |

Turn motion off when the menu's Animations toggle or Windows "Animation effects" is off.
Run animations as Composition animations, never on a UI thread timer.

## Screens and behavior

1. Home: Pinned grid (2 rows of 6), "All apps" button, Recent (4 items), search bar, footer.
2. All apps: A to Z with letter column, 2 columns, scrolls. Back button.
3. Search: typing anywhere in the menu starts it. Chips All, Apps, Files, Settings. Selected row has an accent pill, "More" and "Open" buttons.
4. Settings (opened by the cog, inside the menu):
   - Personalization: accent color, theme, transparency, animations.
   - Layout: show Recent, search bar at bottom or top, 5 power buttons or 1.
   - Search: files on or off, Windows settings on or off.
   - Link to Windows Settings.
5. Right-click on an app: Open, Run as administrator, Open file location, Pin or Unpin.
6. Pin folders: drop one tile on the center of another to make a folder. Drop between tiles to reorder. A folder opens as a popup, can be renamed, and disappears when 1 app is left. The mockup shows only a finished folder and reordering, so design the rest in the same style.

Keyboard: arrows move in grids and lists, Enter opens, Escape steps back (popup, query, page, menu).
Every control has a UI Automation name and a visible focus ring.
Clicking outside, pressing Win again or losing focus closes the menu.

## Search

| Source | How |
|---|---|
| Apps | Enumerate `shell:AppsFolder` (covers Win32 and Store apps). Keep the list in memory, refresh on change. |
| Windows settings | Bundled table of names and `ms-settings:` URIs. |
| Files | Windows Search over OLE DB on `SystemIndex` when the service runs. Build queries with `ISearchQueryHelper`. Never paste user text into SQL. Target users disable the Windows Search service (WSearch) to save RAM, so without it the menu walks Desktop, Documents, Downloads, Pictures, Videos and Music per query (400 ms cap, nothing kept in memory). |
| Calculator | Own parser for `+ - * / ( )`. No script engine, no eval. Enter copies the result. |
| Run | Commands, paths and URLs go to `ShellExecuteExW`, only when the user presses Enter. |
| Web | Last row. Opens the default browser with a URL-encoded query. The menu makes no network calls itself. |

Order: calculator or run row, then matches (name starts with the query first, then apps before files and settings), then web. At most 6 rows.
File results arrive asynchronously on a worker thread and must never block typing. Cancel old queries.

## Architecture

```
explorer.exe
  StartMenuDLL.dll (Open-Shell hook)  -- "toggle" message -->  PicoStart.exe (Win32 + Composition, C++20)
                                                               resident, injects the hook at sign-in, hosts the menu
```

`PicoStart.exe` takes over the loader job of Open-Shell's `StartMenu.exe`, so 1 process stays resident in place of 2.
This is safe: the DLL pins itself in `explorer.exe`, so it survives the injecting process exiting or crashing.

Hook path, read from source at commit `729c368` on 2026-12-18 (`StartMenuDLL.cpp` unless named):
- Injection: `StartMenu.cpp:101` sets `SetWindowsHookEx(WH_GETMESSAGE, HookInject, ...)` on the taskbar thread.
- Inside explorer, init (about line 3080) installs 3 hooks: `HookProgManThread` on the Progman thread, `HookDesktopThread` and, on Windows 11, `HookDesktopThreadMouse` on the taskbar thread.
- `:3120` calls `LoadLibrary(L"StartMenuDLL.dll")` to pin the DLL, then posts `WM_CLEAR` so the exe removes its injection hook.
- Win key: `:3097` patches twinui.dll's import of `ShellRegisterHotKey` (user32 ordinal 2671) to refuse Win and Ctrl+Esc.
- Without those shell hotkeys, Windows sends `WM_SYSCOMMAND SC_TASKLIST` to Progman. `HookProgManThread` (`:3527`) eats it.
- It then posts the registered message `OpenShellMenu.StartMenuMsg` with `MSG_TOGGLE` to the taskbar. `HookDesktopThread` (`:3690`) calls `ToggleStartMenu`.
- Start button (Windows 11): Open-Shell puts its own button window over the XAML one. `HookDesktopThreadMouse` (`:3633`) steals clicks near the button.
- The pointer-up in the taskbar subclass (`:1830`) calls `ToggleStartMenu(taskbarId, false)`.
- Shift+Win: `:1181` registers `MOD_SHIFT|MOD_WIN` on the taskbar window, and that path opens the stock menu.
- Stock menu: `PostMessage(g_ProgWin, WM_SYSCOMMAND, SC_TASKLIST, 'WSMM')` (`:1839`). This is the fallback call.
- Redirect point: `ToggleStartMenu(int taskbarId, bool bKeyboard)` at `:586`. Both paths above reach it.
- One path skips it: the "CascadeAll" programs button at `:1526` calls `CMenuContainer::ToggleStartMenu` directly. PicoStart does not use that button.
- Program search keeps an in-memory list. File search queries Windows Search, or walks the user folders when that service is disabled. PicoStart never needs WSearch or StartMenuExperienceHost.
- Not yet run: the built `StartMenu.exe` has not been injected into explorer on this PC.

Rules for the hook side:
- Keep the change inside `explorer.exe` tiny: decide, send one message or start one process, return. No blocking calls.
- Call `AllowSetForegroundWindow` for the UI process before asking it to show, or the window will not get focus.
- If the UI window is missing or does not answer within about 200 ms, open the stock Windows menu, then start `PicoStart.exe` again in the background. The user is never left without a Start menu.

UI process:
- Hides on close and stays resident. No timers or polling while hidden: it blocks in `GetMessage`.
- Trims its working set after each hide.
- Watches for app installs and setting changes with shell change notifications, never by polling.
- Stores settings, pins and folders in `%LOCALAPPDATA%\PicoStart\settings.json`, with a schema version and atomic writes. A damaged file is kept as a backup and replaced with defaults.
- Power actions use the normal Windows APIs and respect group policy. Restart and shut down behave like the stock menu.
- Per-monitor DPI aware (v2). Recreates its Direct3D device after a device loss (driver update, GPU reset).

## Biggest risk: prove it first

A 34 px rounded, translucent, anti-aliased panel with live blur behind it.
The Windows 11 system backdrop (`DWMWA_SYSTEMBACKDROP_TYPE`) rounds windows at about 8 px and fills the whole window rectangle.
Proposed method, all documented Windows 11 APIs:
1. A borderless topmost window with `WS_EX_NOREDIRECTIONBITMAP` and `DWMWA_WINDOW_CORNER_PREFERENCE = DWMWCP_DONOTROUND`.
2. `DWMWA_USE_HOSTBACKDROPBRUSH = TRUE`, then `Compositor.CreateHostBackdropBrush()` for the blur behind the window.
3. A 72% black tint layered over it, clipped by a `CompositionGeometricClip` on a 34 px `CompositionRoundedRectangleGeometry`. The geometric clip is anti-aliased.
4. A window region 1 px larger than the clip, so clicks in the transparent corners pass through.

Result on 2026-12-18: the method works. `spike/spike.cpp` (134 lines) shows one panel per monitor on all 3 monitors: 1920×1080, 2560×1440 at 125%, and a 1080×1920 portrait.
Corners are anti-aliased at 34 px, the wallpaper shows through blurred, and the 125% panel is 775 × 700 px.
The open motion runs as a Composition animation. Build: `spike/build.cmd`. It exits on Esc or after 30 s.
Not checked: behavior with Windows "Transparency effects" off, battery saver, and a GPU driver reset.

## Performance budgets (estimates, not measured)

| Measure | Estimate |
|---|---|
| Private memory, menu closed | about 10 to 20 MB, working set a few MB after trim |
| CPU while closed | 0%, no polling or timers |
| Memory while open | about 30 to 60 MB |
| Open | under 100 ms, every time |
| App search results after a keystroke | under 50 ms |

The user checks these by hand at the end. Do not write measurement tooling.

## Phases

| Phase | Work | Done when |
|---|---|---|
| 0 | Done 2026-12-18. Build Open-Shell unchanged. Read the hook code and document the Win key and Start button paths. Do the window spike. | Build runs, hook path is documented, spike screenshots are shown to the user. |
| 1 | Done 2026-12-18. `PicoStart.exe` opened by a test hotkey only. Home, All apps, app launching, themes. | Usable beside the stock menu. |
| 2 | Done 2026-12-18. Search: all 6 sources, keyboard control. | Each source returns rows. |
| 3 | Done 2026-12-18. Settings page, pins, reorder, folders, saved state. | State survives a restart. |
| 4 | Code done 2026-12-18, not yet run inside explorer. Hook Win key and Start button. Fallback path. | Killing `PicoStart.exe` still leaves a working Start menu. |
| 5 | In progress 2026-12-18: contrast themes, screen reader names and the installer are built. Motion polish, accessibility, multi-monitor, per-user installer, winget manifest. | Ready for the user's manual test pass. |

Tray icon (2026-12-18): PicoStart shows a tray icon with Enabled, Settings and Exit. Left click opens the menu.
- Enabled on: one admin prompt runs `PicoStart.exe -stock off`. That adds an Image File Execution Options `Debugger` value (`PicoStart.blocked`) for StartMenuExperienceHost.exe and SearchHost.exe and stops the running copies. Then PicoStart hooks explorer.
- Enabled off: one admin prompt runs `-stock on`, which removes only the values PicoStart set. Then PicoStart posts Open-Shell's own `MSG_EXIT`, and the DLL unhooks and unloads from explorer without a restart.
- The setting is saved as `enabled` in settings.json. The Run key starts plain `PicoStart.exe`, which hooks only when Enabled is on. The installer starts it with `-enable`. Uninstall unhooks and restores the hosts.
- When Windows' own Start menu files are missing (this PC has no StartMenuExperienceHost folder), turning Enabled off warns that Start will do nothing.
- Checked: the icon and its menu appear. Enabled on ran once: admin prompt, IFEO block and hook worked, then PicoStart crashed (0xC0000005). Cause: PicoStart loaded StartMenuDLL.dll with its DllMain and freed it on WM_CLEAR. Fix: `LoadLibraryExW(DONT_RESOLVE_DLL_REFERENCES)`; the first hook now leaves PicoStart running. Not run yet: Enabled off with the stock menu returning.
- Icon: `res/PicoStart.ico` (white mark) and `res/PicoStartDark.ico` (black mark) are cut from the user's design. The tray picks by `SystemUsesLightTheme`. The exe icon is the white mark, which is faint in light-mode Explorer.
- Checked 2026-12-18: the Win key opens PicoStart with keyboard focus, a second press returns focus. `MSG_EXIT` unhooks and explorer survives.
- Explorer cost of the DLL, measured: about 2 to 3 MB private and 9 to 13 threads (370 MB explorer). `InitManagers` stays.
- Open-Shell's own Start button defaults to off on Windows 10 and 11 (`SettingsUI.cpp`), so the stock button stays.
- Distribution: a private installer .exe for now. No winget, no code signing yet.
Phase 5 progress (2026-12-18, user away, nothing installed):
- Contrast themes: Windows high contrast replaces the menu colors with the system colors (window, text, highlight) and turns the blur off. Not tried with high contrast on.
- Screen readers: an MSAA object (`Access` in `main.cpp`) names every control: pins, folders, recent files, buttons, chips, settings rows and swatches, popup items, All apps rows and search results.
- Toggles and swatches report their checked state. Keyboard focus moves raise `EVENT_OBJECT_FOCUS`.
- Checked with a test program: 169 children with the right names and roles. Not tried with Narrator.
- Installer: `PicoStart.exe -install` copies PicoStart.exe and StartMenuDLL.dll to `%LOCALAPPDATA%\Programs\PicoStart`, adds the HKCU Run key (`-hook`), lists the app in Settings > Apps and starts it.
- `-uninstall` asks to keep settings, removes both keys, offers to restart Explorer (the only way to unload the DLL) and deletes the folder after it exits.
- The DLL needs only system DLLs (checked with dumpbin). Neither command has been run.
- Not built yet: winget manifest (needs a GitHub release URL and hash), code signing, motion polish.

Phase 4 result: code written and built. Nothing was injected into explorer.exe, because the user was away.
- `StartMenuDLL.cpp` `ToggleStartMenu` now sends the registered message `PicoStart.Toggle` to the `PicoStart.Menu` window. wParam 1 means keyboard, lParam is the taskbar window, used to pick the monitor.
- The DLL calls `AllowSetForegroundWindow` first and waits at most 200 ms (`SendMessageTimeout`).
- No PicoStart window: the DLL starts `PicoStart.exe -hooked -show` from its own folder, and the menu opens when loaded.
- PicoStart hung: the DLL posts the stock `SC_TASKLIST`. On PCs with StartMenuExperienceHost disabled, nothing opens then.
- `PicoStart.exe -hook` injects the DLL into the taskbar thread, as `StartMenu.exe` did, after checking the process is explorer.exe. It answers the DLL's `WM_CLEAR` through a hidden `OpenShellMenu.CStartHookWindow` window, and injects again on `TaskbarCreated`.
- A toggle within 300 ms of the menu closing on focus loss is ignored, so clicking Start while the menu is open closes it.
- Tested: the toggle message sent from a script opens and closes the menu on the taskbar's monitor.
- To run it: `PicoStart.exe -quit`, then `PicoStart.exe -hook`. Explorer keeps the DLL until it restarts, and `taskkill /f /im explorer.exe` then `start explorer` removes it.
- Open questions for the first real run:
  - Open-Shell's own Start button image may replace the Windows 11 button. `EnableStartButton` defaults to 1, and the click interception depends on it.
  - The DLL still loads Open-Shell's skin, item and search managers in explorer, which costs memory there.
  - Focus may not reach the menu when the DLL opens it.
- Memory, measured once while closed: hardware Direct3D gives 6.9 MB private working set (Task Manager's figure), 12.8 MB working set, 71 MB committed and 69 threads.
- WARP gives 14.8 MB private working set, 46 MB committed and 31 threads. Hardware stays, because Task Manager shows the private working set.

Phase 3 result: `prefs.cpp` saves `%LOCALAPPDATA%\PicoStart\settings.json` with nlohmann/json, already in `src/Src/packages`. Writes go to a temp file first, then replace the old one.
- Seen on screen: settings page and its scrolling, light theme, search bar on top, single power button, right-click menus, Shift+F10 menu, pin folders and drag to reorder.
- Folders: drop on a tile's center to make one, right-click to Rename (typed in the search box), Ungroup, or remove an app. A folder of 1 becomes a plain pin.
- Search box: Ctrl+A, Ctrl+Backspace, click to place the caret, drag or Shift+click to select, double-click selects all.
- Limits: 12 pins. First-run pins are matched by English app name. Custom colors use the Windows color dialog.
- Not checked: "Open file location" and "Run as administrator" on a desktop app, the custom color dialog, Ctrl+Backspace.

Phase 2 result: `search.cpp` (about 400 lines) adds calculator, run, apps, about 60 settings pages, files and web rows.
- Self-check: `PicoStart.exe -selftest` returns the failure count, 0 of 21 now.
- Seen on screen: calculator, settings match by extra words ("wifi"), app ranking, file rows from the folder walk with WSearch disabled, chips, Tab, arrow keys, focus ring.
- Keys while searching: Up/Down select, Enter runs, Tab cycles chips, Esc clears. Calculator Enter copies the result.
- Web row opens Bing, as Windows does. Changing the engine is not built.
- Not checked: IME typing, the index path with WSearch running, Run row commands, centered taskbar.

Phase 1 result: source in `src/Src/PicoStart` (main, gfx, shell; about 1,000 lines), built by its `build.cmd` into `src/build/bin/Release64/PicoStart.exe` (257 KB).
- Test keys: Ctrl+Alt+Z opens and closes, Ctrl+T cycles themes, Ctrl+G toggles transparency. `PicoStart.exe -quit` stops it. Ctrl+Alt+Space was taken by the Claude desktop app.
- Seen once, not measured: 7.6 MB working set and 70 MB private memory while closed. The 70 MB is committed memory from the NVIDIA driver, not RAM in use; see the phase 4 measurement.
- Shortcuts until later phases: pins are matched by English app name, the cog opens Windows Settings, the menu opens on the cursor's monitor.
- Recent hides when Windows "Show recently opened items" is off.
- Not built yet: the drop shadow and accent halo from the mockup, the press-down scale, and dragging the scrollbar.

Stop after phase 0 and show the spike. After that, report at the end of each phase and continue unless a decision is needed.

## Release

- Per-user install to `%LOCALAPPDATA%\Programs\PicoStart`, started from the `HKCU` Run key. No admin rights needed.
- Uninstall removes the hook, the Run key and the program folder, and offers to keep `settings.json`.
- Unsigned code injected into `explorer.exe` will likely trigger SmartScreen and some antivirus tools. A code signing certificate is needed before public release. The user decides on cost later.
- Test on Windows 11 23H2, 24H2 and 25H2 before release. Explorer changes between versions can break the Start button hook.

## Rules

- The user waived VM and restore point testing on 2026-12-18. Hook tests run on the dev PC. Shift+Win keeps the stock menu reachable.
- Do not install it as the user's default menu before phase 4, and ask first.
- Keep the MIT license and copyright notices.
- No automated test suites. The calculator parser and search ranking each get a small assert-based self-check, because a wrong result there is silent.
- Use as little code and as few dependencies as the job needs.
- Say what you have not verified.

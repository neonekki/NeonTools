# Build prompt: a modern Start and search menu for Windows 11

This folder holds this plan, `mockup-final.html` (design source), `preview.html` (4 static screens to open in a browser: home, search, Windows dark, light settings) and `src/Src/PicoStart` (the source: PicoStart.exe and its explorer hook, PicoHook.dll).
Ask for Opus 5.5 to start at phase 0.

## Your job

Hook `explorer.exe` for the Win key and the Start button with a small DLL, and write a native front end.
The result is a lightweight Start and search menu for Windows 11 that looks native and is better than stock.
The app is called PicoStart. It is for public release, so it must work on any Windows 11 x64 PC, with no runtime to install.

## Decisions already made

| Topic | Decision |
|---|---|
| UI tech | Plain Win32 and C++20, drawn with the Windows Composition visual layer (`Windows.UI.Composition`), Direct2D and DirectWrite. No XAML, no Windows App SDK, no .NET. |
| Process | One resident process, `PicoStart.exe`. It hides on close and never exits on a timer. |
| Code base | Own code only: PicoStart.exe and a small hook DLL, PicoHook.dll, built with build.cmd. |
| Repository | Local clone in `src/` for now. GitHub repository later, when the user asks. |
| Audience | Public release on GitHub and winget. English strings first, kept in one string table for later translation. |
| Platform | Windows 11 only, x64, bottom taskbar, left or centered taskbar alignment, multiple monitors with mixed scaling. |
| Opening | Win key, Ctrl+Esc and Start button. |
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
- No subtitle on apps. "Installed â€¢ App" is bloat. Only files, settings and special rows get a subtitle.
- No search bar merged into a big bottom card.
- No widgets, ads, news or suggestions.

## Design reference

`mockup-final.html` is the design. It is a canvas template, so a plain browser does not run it.
Read it as source: it holds the exact sizes, colors, radii, motion curves, icon codes and behavior.
The live version is "Final Â· Mix" at https://claude.ai/artifact/QhktD7QzzK4qZ6VFAS7zeo (private to me).
Where the mockup and this file disagree, this file wins.

Glyph icons in the mockup stand in for app icons. The real menu shows each app's own icon.
The "N / neon" account chip stands for the signed-in user's name and picture.

### Sizes (at 100% scaling)

| Element | Size | Corner radius |
|---|---|---|
| Panel | 620 Ã— 560, 18 padding, sits above the taskbar | 34 |
| Pinned tile | 6 per row, 86 high, 30 icon, 12 label | 24 |
| Recent card | 2 per row, 54 high | 20 |
| Search result row | 54 high, 56 pitch, 6 rows | 20 |
| Search bar | 46 high, 2 px accent line with 14 inset at the bottom | 14 |
| Footer buttons | 40 Ã— 40 | round |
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
  PicoHook.dll  -- "PicoStart.Toggle" message -->  PicoStart.exe (Win32 + Composition, C++20)
                                                 resident, injects the hook at sign-in, hosts the menu
```

The DLL pins itself in `explorer.exe`, so it survives the injecting process exiting or crashing.

Hook path (`picohook.cpp`):
- Injection: `PicoStart.exe` sets `SetWindowsHookEx(WH_GETMESSAGE, HookInject, ...)` on the taskbar thread. The first call pins the DLL, sets the hooks below and posts `WM_CLEAR` to `PicoStart.HookWindow`, so PicoStart removes its injection hook.
- Win key: twinui.dll's import of `ShellRegisterHotKey` (user32 ordinal 2671) is patched to refuse Win and Ctrl+Esc, and the keys already registered are dropped on twinui's thread.
- Without those shell hotkeys, Windows sends `WM_SYSCOMMAND SC_TASKLIST` to Progman. A WH_GETMESSAGE hook on Progman's thread eats it and posts the toggle.
- Start button: a WH_MOUSE hook on the taskbar thread eats left clicks on the taskbar's `Start` window and posts the toggle on release. Clicks let through started the blocked stock menu ("Critical error") and stole focus, closing PicoStart (fixed in 0.3.1).
- Exit: `PicoStart.Unhook` posted to Progman removes the hooks and the patch, and the DLL unloads 1 s later.
- Program search keeps an in-memory list. File search queries Windows Search, or walks the user folders when that service is disabled. PicoStart never needs WSearch or StartMenuExperienceHost.

Rules for the hook side:
- Keep the change inside `explorer.exe` tiny: decide, send one message or start one process, return. No blocking calls.
- Call `AllowSetForegroundWindow` for the UI process before asking it to show, or the window will not get focus.
- If the UI window is missing, start `PicoStart.exe -hooked -show`; it opens once loaded. A hung PicoStart gets the message late: Enabled blocks the stock menu's host, so there is no stock fallback.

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

Result on 2026-12-18: the method works. `spike/spike.cpp` (134 lines) shows one panel per monitor on all 3 monitors: 1920Ã—1080, 2560Ã—1440 at 125%, and a 1080Ã—1920 portrait.
Corners are anti-aliased at 34 px, the wallpaper shows through blurred, and the 125% panel is 775 Ã— 700 px.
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
| 0 | Done 2026-12-18. Document the Win key and Start button paths. Do the window spike. | Build runs, hook path is documented, spike screenshots are shown to the user. |
| 1 | Done 2026-12-18. `PicoStart.exe` opened by a test hotkey only. Home, All apps, app launching, themes. | Usable beside the stock menu. |
| 2 | Done 2026-12-18. Search: all 6 sources, keyboard control. | Each source returns rows. |
| 3 | Done 2026-12-18. Settings page, pins, reorder, folders, saved state. | State survives a restart. |
| 4 | Done 2026-12-18: runs inside explorer. Win key, Win key spam and relaunch of a missing PicoStart checked; a Start button click not yet. Hook Win key and Start button. Fallback path. | Killing `PicoStart.exe` still leaves a working Start menu. |
| 5 | In progress 2026-12-18: contrast themes, screen reader names, installer, tray switch, icon and motion polish are built. Left: installer .exe packaging (private, no winget, no signing for now), multi-monitor, Narrator and contrast checked on screen, Enabled off on a PC with the stock Start files. | Ready for the user's manual test pass. |

Tray icon (2026-12-18): PicoStart shows a tray icon with Enabled, Settings and Exit. Left click opens the menu.
- Enabled on: one admin prompt runs `PicoStart.exe -stock off`. That adds an Image File Execution Options `Debugger` value (`PicoStart.blocked`) for StartMenuExperienceHost.exe and SearchHost.exe and stops the running copies. Then PicoStart hooks explorer.
- Enabled off: one admin prompt runs `-stock on`, which removes only the values PicoStart set. Then PicoStart posts `PicoStart.Unhook`, and the DLL unhooks and unloads from explorer without a restart.
- The setting is saved as `enabled` in settings.json. The Run key starts plain `PicoStart.exe`, which hooks only when Enabled is on. The installer starts it with `-enable`. Uninstall unhooks and restores the hosts.
- When Windows' own Start menu files are missing (this PC has no StartMenuExperienceHost folder), turning Enabled off warns that Start will do nothing.
- Checked: the icon and its menu appear. Enabled on ran once: admin prompt, IFEO block and hook worked, then PicoStart crashed (0xC0000005). Cause: PicoStart loaded the hook DLL with its DllMain and freed it on WM_CLEAR. Fix: `LoadLibraryExW(DONT_RESOLVE_DLL_REFERENCES)`; the first hook now leaves PicoStart running. Not run yet: Enabled off with the stock menu returning.
- Icon: `res/PicoStart.ico` (white mark) and `res/PicoStartDark.ico` (black mark) are cut from the user's design. The tray picks by `SystemUsesLightTheme`. The exe icon is the white mark, which is faint in light-mode Explorer.
- Checked 2026-12-18: the Win key opens PicoStart with keyboard focus, a second press returns focus. The unhook message unloads the DLL and explorer survives.
- Distribution: a private installer .exe for now. No winget, no code signing yet.
Phase 5 progress (2026-12-18, user away, nothing installed):
- Contrast themes: Windows high contrast replaces the menu colors with the system colors (window, text, highlight) and turns the blur off. Not tried with high contrast on.
- Screen readers: an MSAA object (`Access` in `main.cpp`) names every control: pins, folders, recent files, buttons, chips, settings rows and swatches, popup items, All apps rows and search results.
- Toggles and swatches report their checked state. Keyboard focus moves raise `EVENT_OBJECT_FOCUS`.
- Checked with a test program: 169 children with the right names and roles. Not tried with Narrator.
- Installer: `PicoStart.exe -install` copies PicoStart.exe and PicoHook.dll to `%LOCALAPPDATA%\Programs\PicoStart`, adds the HKCU Run key (`-hook`), lists the app in Settings > Apps and starts it.
- `-uninstall` asks to keep settings, removes both keys, offers to restart Explorer (the only way to unload the DLL) and deletes the folder after it exits.
- The DLL needs only system DLLs (checked with dumpbin). Neither command has been run.
- Not built yet: winget manifest (needs a GitHub release URL and hash), code signing, motion polish.

Phase 4 result: code written and built. Nothing was injected into explorer.exe, because the user was away.
- The DLL sends the registered message `PicoStart.Toggle` to the `PicoStart.Menu` window. lParam is the taskbar window, used to pick the monitor.
- The DLL calls `AllowSetForegroundWindow` first and posts the message; explorer never waits.
- No PicoStart window: the DLL starts `PicoStart.exe -hooked -show` from its own folder, and the menu opens when loaded.
- PicoStart hung: the DLL posts the stock `SC_TASKLIST`. On PCs with StartMenuExperienceHost disabled, nothing opens then.
- `PicoStart.exe -hook` injects the DLL into the taskbar thread after checking the process is explorer.exe. It answers the DLL's `WM_CLEAR` through a hidden `PicoStart.HookWindow` window, and injects again on `TaskbarCreated`.
- A toggle within 300 ms of the menu closing on focus loss is ignored, so clicking Start while the menu is open closes it.
- Tested: the toggle message sent from a script opens and closes the menu on the taskbar's monitor.
- To run it: `PicoStart.exe -quit`, then `PicoStart.exe -hook`. Explorer keeps the DLL until it restarts, and `taskkill /f /im explorer.exe` then `start explorer` removes it.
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

- The user waived VM and restore point testing on 2026-12-18. Hook tests run on the dev PC. The tray's Enabled off brings the stock menu back.
- Do not install it as the user's default menu before phase 4, and ask first.
- Keep the MIT license and copyright notices.
- No automated test suites. The calculator parser and search ranking each get a small assert-based self-check, because a wrong result there is silent.
- Use as little code and as few dependencies as the job needs.
- Say what you have not verified.

Snappiness pass (2026-12-18):
- Win key spam: the 300 ms reopen guard now applies only to a Start button click after focus loss. A log showed all 9 of 9 presses acting.
- Closing slides 24 px down and fades in 120 ms; a reopen mid close continues from where the panel is. Opening: 320 ms slide from 48 px, 160 ms fade.
- App reload and working set trim run 5 s after the last close, so spam never waits on them.
- Hover keeps the glow and the background and drops the icon lift. The search box has a 1 px border in place of the accent underline.
- Icons load at 48 px (was 32) for sharper downscaling. The host backdrop gets an extra Gaussian blur (sigma 18, quality mode, hard edges). Grain was tried and removed at the user's request.
- Memory, Task Manager figure: 7.3 MB idle, 36.4 MB with the menu open (budget 50 MB open).

- More motion: the hover highlight fades in, then slides 140 ms between items; popups fade out in 110 ms; starting or clearing a search raises the new page 14 px over 260 ms.

Look and Recent pass (2026-12-18):
- Recent lists apps opened from PicoStart (newest first, 8 kept in settings.json as `used`) merged with Windows' recent files. Debloated PCs turn Windows' tracking off, which left Recent empty.
- Settings search: 30 more entries, including Mouse properties (`main.cpl`, pointer speed and acceleration) and 14 classic Control Panel pages.
- Start button pressed look: a click-through layered window, 40 x 40, radius 4, white 5.9% with a 10% top row (measured from a native active taskbar button), centered on the Start button's UI Automation child "Icon". Light taskbar values are a guess.
- OLED black: pure black, pure white text, layers and rims tinted 0xdde8ff. Accent default is the Start logo's blue 0x3dc4ff (old 0x60cdff migrates). The search bar bottom has a fading 1.5 px accent line over a soft glow. Avatar ring and All apps tint removed.
- Instant open: no working set trims, EcoQoS opted out, above normal priority. Idle private working set is about 46 MB as a result.
- Open question: one synthetic Win press showed open, close at 2.5 ms and reopen at 515 ms. Not reproduced with real presses yet.

Smoke and motion pass (2026-12-18):
- Default theme is now Smoke: neutral #1a1a1a at 62% over the host backdrop, extra Gaussian blur sigma 24, white text, no blue tint. The search bar keeps only the thin accent line; the radial glow is gone.
- Idle RAM: 30 s after the hidden rebuild, SetProcessWorkingSetSizeEx(-1,-1) trims the working set (measured 4 MB idle after a trim). The first open after that soft-faults pages back from RAM.
- Open: rises 40 px, grows from 96% at the bottom edge, overshoots 2 px, 420 ms. Close shrinks to 98%. Page switches glide 32 px over 300 ms.
- All apps scrolls by easing toward a target on timer 9 (30% per tick); Settings scroll animates its offset over 220 ms.

Themes, backdrops and ranking pass (2026-12-18):
- Themes: Black (default, #000 at 60%), Gray (#1a1a1a at 50%), Light, Custom (10% of the picked color over neutral gray; default custom is gray).
- Backdrop setting (cycles): Acrylic (host backdrop, extra blur sigma 10), Mica (TryCreateBlurredWallpaperBackdropBrush, tint 80%), Mica Alt (same, tint 55%), Solid. Old "transparency": false maps to Solid.
- No glows: pinned icon hover glow and its gfx Glow() helper are deleted. The search box has a flat accent bottom edge clipped to its corners.
- App list drops web links (http/https parsing names and .url files); steam:// games stay.
- Search ranks apps opened from PicoStart first, then a built-in list of popular apps (search.cpp kPopular), then the rest. A popular app matched on a later word ranks with name-start matches.
- Start highlight centers on the button (matches the native hover box, about 5 px left of the logo). While the cursor is over it, a 50 ms timer hides ours so the native hover does not double it.
- Idle trim 10 s after the hidden rebuild (about 15 s after close). Measured: working set 104 MB at startup, 0.2 to 3.8 MB after the trim.

Search, power and memory pass (2026-12-18):
- Search matches only at the start of the name or a word ("s" no longer finds Discord). Name-start matches rank first, then used and popular apps within each class.
- All mixes kinds: up to 3 apps, 1 setting, 2 files, then the best of the rest. Rows show a type (Application, Video, Image, Folder...) in place of a path; right click keeps "Open file location".
- Results show an Enter keycap on the selected row and a hint row: arrows Select, Enter Open, Tab Filter, Shift+F10 More options.
- Fixed: on a 125% monitor the panel drew shifted up and left. The open-animation pivot was multiplied by the DPI scale; DPI scale now lives on a root visual.
- D2D draws on WARP first: 99 to 62 MB private and 65 to 30 threads at idle. Composition blur and animation still run on the GPU in DWM.
- Power buttons: Lock, Sign out, Sleep, Hibernate (new, off by default), Restart, Shut down each toggle in Settings; none on shows the single power menu button.

Motion and Start highlight pass (2026-12-18):
- Animation style setting: Calm (420 ms soft deceleration from 48 px and 98%, pins rise 10 px in a 14 ms stagger) or Bouncy (natural-motion springs, damping .6, period 42 ms, from 64 px and 93%; pins keep the overshoot spring).
- The results hint row is gone; the selected row keeps an Enter keycap drawn with the return-key glyph.
- Start highlight copies an active app button (measured): 40 x 40 centered on the logo, fill 15/255, 1 px rim 21/255, top edge 32/255, no accent bar.
- A PowerShell Get-Content/Set-Content round trip garbled the two "×" comments in main.cpp; repaired. Edit sources with Python or the Edit tool, never Set-Content.


Start highlight fix (2026-12-18):
- The logo's UIA element ("Icon", AnimatedVisualPlayer, 21,1044 24 x 24 here) is only in the raw view, so FindFirst never found it and the box fell back to the button center, 5 px left of the logo. The raw-view walker finds it now.
- The box stays shown under the cursor. The 50 ms hover check hid it after a mouse click, which looked like a flash.
- Start logo press: the DLL eats the Start click (WM_LBUTTONDOWN to WM_NULL), so the native squish never plays. On each open the overlay captures the 40 x 40 button (BitBlt, which skips layered windows), covers it with the taskbar color, and draws the logo scaled 100% to 84% in 100 ms, then back with a 1% overshoot by 320 ms. After that the overlay goes back to the translucent box. It does not run with animations off.

Motion and scrolling pass (2026-12-18):
- Open: the window reaches down to the taskbar and the whole panel slides up from the taskbar edge (Calm 330 ms expo-out, Bouncy 440 ms with about 3% overshoot). Close slides it back down in 180 ms. The window region covers the gap only while the panel moves.
- All apps and search results are full-height surfaces in clipped containers. Scrolling animates the Offset (260 ms), so the compositor draws it at the display refresh rate. Timer 9 and the per-tick list repaint are gone.
- Search returns up to 60 rows (All: 3 apps, 1 setting, 2 files lead, then the rest by rank). File search returns up to 40. Arrow keys scroll the selected row into view.
- The Start press squish draws on DwmFlush frames, with the 64 Hz timer as fallback.

Focus, edge and idle pass (2026-12-18):
- On open the search box looks unfocused. When the slide lands (or on the first key) the accent underline grows from the center in 240 ms, then the caret blinks.
- Panel rim: 1 px at 100%, 2 px at 125% and up, alpha x1.35.
- Idle trim keeps about 24 MB: a hard working-set maximum drops the least recently used pages, then the cap lifts. Measured: idle 23.9 MB, a reopen pages in 3.3 MB and 1,160 faults.
- The reload 5 s after close runs at lowest thread priority and skips Build() when apps and recent files are unchanged. Measured idle: 0 ms CPU over 60 s, working set flat.
- `PicoStart.exe -toggle` opens or closes the running menu, like the tray icon.

Classic layout and menu size (2026-12-18):
- Settings > Layout > Layout style: Modern (the pinned grid above) or Classic. Saved as `layout` (0 or 1).
- Settings > Layout > Menu size: 80, 90, 100, 110 or 125% of the Windows scale, saved as `menuSize`. It multiplies the DPI scale, so every size, hit area and text scales together and stays sharp.
- Modern: the search bar is on top by default. Settings schema 2 moves version 1 files to the top once.
- Classic is 480 x 560 with Modern's padding, 34 px corners, headers, cards and power buttons (same toggles). It opens on All apps, as Windows 7 and StartAllBack do, and shows no pins or Recent. "Pin to Start" is hidden there; pins stay saved for Modern.
- Left column (274 wide): All apps, one column. Right column: the user's picture and name on top, then a Places card (Documents, Downloads, Pictures, Music, Videos, This PC, Windows Settings, Run). It fades out while search or settings use the full width.
- Footer: the search bar fills the row up to the cog, so fewer power buttons give it more room. Placeholder "Search programs and files" (just "Search" under 230 wide). Above 240 wide it has an accent Open button while searching, after Windows' new search panel; narrower bars keep the Enter keycap on the selected row instead.
- Testing note: never drive the menu with arrow keys and Enter in automated tests. An arrow press one row too far reaches the power buttons; a test on 2026-12-18 shut the PC down that way.

Hook, Classic and memory pass (2026-12-19):
- The old 2.8 MB hook DLL, which loaded a whole second menu, skin and search engine into explorer, is replaced by `PicoHook.dll` (picohook.cpp, about 170 lines, 110 KB, user32 and kernel32 only), built by build.cmd and CI. It blocks twinui's Win and Ctrl+Esc shell hotkeys, eats SC_TASKLIST on Progman's thread, and watches Start button clicks with a WH_MOUSE hook without eating them, so Windows plays the button's own hover and press. PicoStart's captured-logo squish is gone; the translucent open box stays.
- Explorer never waits: it posts `PicoStart.Toggle` (wParam bit 0 keyboard, bit 1 the menu was open at the press), or starts `PicoStart.exe -hooked -show`. The 300 ms reopen guard is gone. `PicoStart.Unhook` posted to Progman unloads the DLL 1 s later; Anyone upgrading from 0.2 restarts Explorer once (or signs out), which drops the old hook.
- Checked on this PC: Win key and Start click open and close, unhook unloads the DLL, explorer kept running. Not checked: secondary taskbars, touch, a centered taskbar, right-click Win+X.
- Settings: Backdrop, Animation style, Menu size, Layout style and Search bar position are dropdowns (popup under the button, current choice checked). Toggles stay switches.
- Power buttons default to all off (one power menu button) in both layouts; saved choices are kept.
- Classic opens on a Windows 7 style list: pins, then most used programs (UserAssist run counts plus apps opened from PicoStart, hidden by "Show recent items" off), then All programs. All programs is the merged Start Menu\Programs folders (user and all users), shortcuts before folders, Store apps among the top-level items; folders open in place and close again on the next open. Pin to Start works in Classic.
- Idle memory: Trim() caps the private working set at 16 MB (repeated hard caps, since one also evicts shared pages), then sets that as the soft minimum so Windows keeps the open path resident. Every 5 minutes while closed it trims again if it grew 4 MB past the floor. Measured: 16.0 to 17.0 MB idle over 4 cycles (was 19.5 to 32.8).
- Search: typing a power command (shutdown, restart or reboot, lock, sleep, hibernate, sign out or log off) puts that action first, so Enter runs it, above the run row for shutdown.exe or logoff.exe. A partial word ("sign") lists it after the apps, so Enter still opens an app such as Signal. Group policy and hibernation off hide those rows. Self-checked; seen on screen without pressing Enter.

Start button, compact view, motion and Windows colors (2026-12-19):
- Start button: PicoHook no longer eats clicks. The click reaches Windows' own XAML button, so its native hover, press and release play. The button then posts `WM_USER + 0x133` (wParam 1) to Progman to open the stock menu; the Progman hook eats that and toggles PicoStart. A WH_MOUSE hook only notes which taskbar was pressed and whether PicoStart was open. The fake pressed-look window (UI Automation lookup, layered glow) is deleted.
- Checked once with a synthetic click on build 26300: native press played, PicoStart opened, the stock path did not run. Not checked: secondary taskbars, touch, keyboard focus on the Start button, other Windows builds.
- IImmersiveLauncher (SID {6F86E01C-...}) is not served on build 26300 (QueryService returns E_NOTIMPL), so there is no launcher vtable to hook.
- Compact view toggle (`compact`): smaller padding, gaps, search bar, footer, tiles, cards, list rows and popup rows, and a smaller panel.
- Animations dropdown (`motion`, replaces the Animations switch and style): Instant, Calm, Bouncy, Pop (spring zoom), Cascade (tiles pop in one by one), Jelly (stretch and wobble). Springy styles also overshoot on hover, pages and popups. Every style has press feedback (the highlight and tiles sink, then pop back). The window has 32 DIPs of extra room around the panel so overshoot is not cut off.
- Colors: a first "Windows" swatch in Theme (theme 4: follows dark or light Windows mode) and in Accent color (`windowsAccent`: Windows' accent, AccentLight2 on dark and AccentDark1 on light).
- Testing rule: never send WM_CLOSE to explorer's "Critical Error" Shell_Dialog. Closing it signs out or restarts the PC (it did on 2026-12-19).

Installer, launcher hook and logs (0.4.1, 2026-12-19):
- 0.4.0 broke on a friend's build 26200 (0.3.1 works there). Likely cause: 26200 opens Start through the immersive launcher, not `WM_USER + 0x133`, so the click reached the blocked stock host. Unconfirmed until his log comes back.
- PicoHook now also patches the launcher's ShowStartView (IImmersiveLauncher, slot 3, SID {6F86E01C-C649-4D61-BE23-F1322DDECA9D}) when explorer serves it, only if the vtable is in a twinui module; Leave() restores it. A 300 ms guard stops one click toggling twice. It also logs the first 200 unknown WM_USER messages Progman gets.
- Installer: unhooks, closes then kills any other PicoStart.exe, logs whether explorer still holds the DLL, copies (renaming a locked file to *.old, deleted at the next start), blocks the stock host without stopping it (`-stock defer`, one admin prompt, skipped when already blocked), turns Enabled on for a first install only, then asks to restart. It no longer starts PicoStart: that happens at sign-in.
- Log: %LOCALAPPDATA%\PicoStart\picostart.log, from both PicoStart.exe ("app") and PicoHook.dll in explorer ("hook"); crashes log the module offset.
- Not checked: the launcher patch on any real 26100/26200 machine, a full install and restart.
Start button click on 25H2 (0.4.2, 2026-12-20):
- Issue #5: on build 26200 (25H2) a Start button click opened the stock menu; the Win key worked. Neither kStartClick nor the launcher patch caught the click there.
- PicoHook reads the build (RtlGetVersion). Before 26300 it eats left clicks on each taskbar's Start button again, as 0.3.1 did, and toggles PicoStart on release. 26300 keeps the native press animation path.
- Not checked: any run of 0.4.2. Built only.

Start clicks, focus and search rows (0.4.3, 2026-12-20):
- PicoHook eats left clicks on the Start button on every build. Build 26300 no longer lets them through, so the button plays no click animation. Hover stays.
- PicoStart marks an open menu with the window property `PicoStart.Open`. IsWindowVisible stayed true through the close animation and swallowed clicks.
- Show() takes the foreground with a zero SendInput fallback and checks it after 250 ms. Closing by key or Start button returns focus to the previous window.
- Alt+F4 closes the menu instead of exiting PicoStart.
- Search rows: the Open icon and the Classic search bar Open button are gone. The Enter keycap sits at the far right.

Full list, install default and search line (0.4.4, 2026-12-20):
- Classic first page: most used apps, a line, then every other app A to Z, scrolling above All programs. It reuses the scrolling hots of the settings page.
- Every install sets Enabled on. An old "off" setting survived the 0.4.2 install on 2026-12-20. PicoStart also blocks the stock hosts at start when Enabled and unblocked.
- Settings toggle "Search bar line" (`searchLine`) hides the accent underline.
- The right column card runs to the bottom of the content, level with All programs, with its 8 rows spread evenly.


Speed pass (0.5.0, 2026-12-20):
- Animation styles are Instant, Snappy and Springy (settings schema 3 maps the old 6). The panel rises 12 px and fades: 140 ms or 220 ms in, 90 ms out. The caret and accent line show at once.
- All apps, search and Settings are painted on first visit. Opening Settings, and a Windows settings broadcast that changes no color, no longer rebuild the menu. A rebuild after a launch or a theme change runs while closed.
- Search paints one surface per row, only down to the bottom of the view. File rows stay while the next search runs, old icon loading stops for a newer query, and file icons are cached by type. No file name index is kept.
- Control Panel tasks are read once. A reload that finds nothing new keeps the old lists: All apps rows pointed into freed memory before.
- 0.5.1 idle memory (user, 2026-12-20: under 10 MB when not in use, back there fast): the trim runs 1 s after closing and after each reload, to an 8 MB floor. It first drops the All apps, search and Settings pages and frees D2D and DXGI caches. A check every minute trims again. The 3 minute delay in 0.5.0 showed 66 MB in the background. Measured with the new build, not installed, Classic layout: 9.1 MB private working set idle, 8.0 to 9.6 MB after closing, commit 85 to 49 MB, opening 14 ms then 3 ms. Not measured after a search or after All programs.
- Measured, 2 runs each against 0.4.4, not installed: private working set after loading 63 to 74 MB before, 39 to 40 MB after. After visiting every page 69 to 77 MB before, 63 to 64 MB after.
- Decided by the user: no search-first home like Vain's.
- Not checked: the animations by eye, Classic layout, the trimmed idle figure, the hook with this build.

## Settings and Cascade (0.6.0, 2026-12-20)

- Settings groups: Layout, Appearance, Search, Power. Each layout lists only its own rows: Classic has "Most used apps first", Modern has "Search bar position" and "Show recent items". The six power toggles are one row of round buttons.
- "Most used apps first" off (`mostUsed`): Classic's first page lists every app A to Z. All programs still opens the folder tree.
- Cascade is back as the fourth animation style. It was removed in 0.5.0 and the user asked for it again.

## Web search (0.6.1)

- The web result uses the default browser's own engine: "? query" for Chromium browsers, -search for Firefox ones. No browser exe (Store browser): a Google address.

## Classic lists swapped (0.6.2)

- First page: the Start menu folder tree. "Show recent apps" adds the most used apps above it; off by default since settings version 4.
- "All apps" (was "All programs") is the flat A to Z list.

## Classic pins (0.7.0)

- The first page starts with the pins (same list as Modern), a line, recent apps if on, a line, then the folders. Right-click an app in All apps or search to pin it. Pins cannot be dragged in Classic.

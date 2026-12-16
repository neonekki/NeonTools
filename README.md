# TaskbarLite

A small Windows 11 utility for the taskbar: make it **fully see-through** (or give it a colour
and opacity), remove the **1px separator line** along its top edge, and style the background of
the window that pops up when you hover a taskbar button - including solid black or any other
colour you like.

Windows 11 has no setting for any of this. The taskbar is drawn by XAML and paints its own opaque
background plus a border, so TaskbarLite styles both layers it is painted on. It does that either
in **lite mode** - apply once and exit, with nothing left running - or in **full mode**, where a
small notification-area app re-applies the look after Explorer restarts. No service and no
scheduled task either way.

Formerly **ClearTaskbar**. The old name and settings are picked up automatically.

## What it does

- **Taskbar background:** fully clear, or a solid colour at any opacity - on every monitor.
- **Top separator line:** removed (both the XAML stroke and the 1px window border), or kept, as
  you prefer.
- **Hover preview window:** clear, Windows' own grey, or a custom colour with its own opacity.
  `000000` at 100% gives a solid black popup; lower opacity keeps it tinted and see-through.
- **Right-click menus:** the taskbar's menu (Task Manager, Taskbar settings), the Start
  button's Win+X menu and each app's menu (Close window, End task), in Windows' own look or a custom colour and opacity. Menu text keeps the
  Windows theme colour.
- **Two run modes:** lite applies once and exits (no tray icon, nothing resident); full keeps one
  small notification-area icon so the look survives Explorer restarts automatically.

## First run: the setup window

Run `TaskbarLite.exe` (or `TaskbarLiteSetup.exe`) the first time and a modern dark WinUI 3 window
appears, with a live preview of the taskbar and a hover popup at the top:

- **Taskbar background** - fully clear or a colour, with a swatch/colour picker and an opacity
  slider. The separator line can be removed independently.
- **Hover preview background** - clear, Windows default, or a custom colour with its own opacity.
- **Right-click menus** - Windows default or a custom colour with its own opacity.
- **Start TaskbarLite with Windows** - reflects the real login entry, so unchecking it removes it.

- **Run mode** - lite (apply once, exit) or full (stay in the notification area and restore the
  look after Explorer restarts).

Press **Apply** and the look is applied immediately. Double-clicking either `TaskbarLite.exe` or
`TaskbarLiteSetup.exe` opens this window every time; `TaskbarLite.exe --apply` applies the saved
look without it, for scripts.

## Run modes

| | Lite mode (default) | Full mode |
| --- | --- | --- |
| What runs | `TaskbarLite.exe` for a moment at login | a small notification-area app that stays |
| Explorer restart | the look is lost - press Apply again or sign out and back in | the look is re-applied automatically |
| Extra process | none | one hidden window, driven by Windows messages |
| Tray icon | none | yes - left click opens setup, right click has apply / mode / exit |

Both modes leave the styling itself to the event-driven TAP inside `explorer.exe` (see below), so
there is no timer, no polling and no IPC in either one. Full mode also re-injects the TAP after
Explorer restarts, which is the only reason it needs to stay alive.

Switch at any time with the **Run mode** card in the setup window, the tray menu, or
`TaskbarLite.exe --mode lite` / `--mode full`.

## How it works

The taskbar is a normal Win32 window (`Shell_TrayWnd`, plus `Shell_SecondaryTrayWnd` per extra
monitor) whose client area is a XAML island. Styling it therefore takes two steps.

### 1. Window level (`TaskbarLite.exe`)

For every taskbar window:

- `SetWindowCompositionAttribute` with `ACCENT_ENABLE_TRANSPARENTGRADIENT` and a fully
  transparent colour, so the window itself is per-pixel transparent instead of painting an
  opaque backdrop behind the XAML.
- `DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, DWMWA_COLOR_NONE)` when the separator line is
  set to be removed - that 1px DWM border is what is left of it once the XAML stroke is gone.

### 2. XAML level (`TaskbarLiteTap.dll`, inside `explorer.exe`)

The taskbar's visual tree on current builds is:

```
Taskbar.TaskbarFrame
└─ Grid#RootGrid                  (missing on newer 26300 updates)
   └─ Taskbar.TaskbarBackground#BackgroundControl
      └─ Grid
         ├─ Rectangle#BackgroundFill     <- the background
         └─ Rectangle#BackgroundStroke   <- the top separator line
```

`TaskbarLiteTap.dll` attaches to **XAML diagnostics** (the same interface Visual Studio's Live
Visual Tree uses), subscribes to visual-tree changes, then:

- `BackgroundFill`: at 0% opacity the fill is hidden (fully clear); above that it gets a solid
  `SolidColorBrush` in the chosen colour with that opacity as its alpha.
- `BackgroundStroke`: hidden when the separator should go, left alone when it should stay.
- `BackgroundControl`: hidden only in fully-clear mode, so nothing is painted behind the fill.

Elements are re-sent as `Add` mutations whenever the shell rebuilds the taskbar, so the styles are
re-applied instead of relying on a timer.

### 3. The hover preview window

That popup reuses the same element names one level deeper:

```
Taskbar.FlyoutFrame
└─ Canvas#HoverFlyoutCanvas
   └─ Grid#HoverFlyoutGrid
      ├─ Border#HoverFlyoutBackgroundShadowReceiver
      └─ Border#HoverFlyoutBackground       <- this is the layer TaskbarLite paints
         └─ Taskbar.TaskbarBackground#HoverFlyoutBackgroundControl
            └─ Grid
               └─ Rectangle#BackgroundFill  <- an AcrylicBrush the shell applies
```

The visible grey comes from the **AcrylicBrush on `Rectangle#BackgroundFill`**, and the shell
re-applies that brush after the element is added - which is why writing to the fill itself never
stuck. The writable layer is the `Border#HoverFlyoutBackground` around it: the shell never sets
that border's background, so TaskbarLite hides the acrylic fill and paints the border instead.

| Style | What happens |
| --- | --- |
| Clear | fill hidden, border tint cleared |
| Windows default | fill restored, border tint cleared |
| Custom colour | fill hidden, border painted with the chosen colour and opacity |

The TAP tells taskbar and preview elements apart by walking the parent chain for a
`BackgroundControl` + `RootGrid` pair. The chain comes from the `ParentChildRelation` the
diagnostics API reports with every element, because `FrameworkElement.Parent` is null for elements
created inside templates. Those links live in a fixed-size open-addressing table (4096 slots,
bounded probe), and the walk plus the registry read only happen for the handful of `Background*`
elements rather than for every element in the tree.

Settings are re-read whenever a preview appears, so a change shows up on the next hover.

### 4. The right-click menus

Both the taskbar's menu and the Start button's menu (Win+X) are XAML `MenuFlyout`s inside
explorer on current builds:

```
MenuFlyoutPresenter
└─ Border                                   <- this is the layer TaskbarLite paints
   └─ ScrollViewer#MenuFlyoutPresenterScrollViewer
      └─ MenuFlyoutItem ...
```

Setting `MenuFlyoutPresenter.Background` has no visible effect, so the TAP paints the `Border`
that is the parent of `MenuFlyoutPresenterScrollViewer`. Menus are rebuilt on every open and the
settings are re-read each time, so a change shows up on the next right-click.

An app's menu (jump list) lives in `ShellExperienceHost.exe`, an AppContainer process. The DLL
and the settings key get read access for "ALL APPLICATION PACKAGES" so it can load there. The TAP
colours `Border#JumpListRestyledAcrylic`, `Border#JumpListAcrylic` and `Border#SystemItemsAcrylic`.

### Why the DLL is loaded from the inside

`InitializeXamlDiagnosticsEx` (exported by `Windows.UI.Xaml.dll`) fails with `0x80070490`
(`ERROR_NOT_FOUND`) when it is called by an external process targeting explorer. The sequence
used here:

1. `TaskbarLite.exe` installs a `WH_CALLWNDPROC` hook into explorer's taskbar thread, which
   makes Windows load `TaskbarLiteTap.dll` into `explorer.exe`.
2. A sent message (`WM_NULL`) fires the hook on that thread - the thread that owns the taskbar's
   XAML objects.
3. From inside, the DLL calls
   `InitializeXamlDiagnosticsEx(L"VisualDiagConnection<n>", GetCurrentProcessId(), L"", <dll>, CLSID, nullptr)`,
   retrying connection names while it returns `ERROR_NOT_FOUND`.
4. Explorer creates the TAP object, `SetSite` receives `IXamlDiagnostics`, the visual tree is
   advised, and the elements above are styled - all on the UI thread, which XAML requires.

Once attached, the DLL stays pinned in explorer for the rest of that explorer session; the host
exits immediately after.

### Overhead

After startup the only resident code in lite mode is `TaskbarLiteTap.dll` inside `explorer.exe`:
an event-driven visual-tree callback with no timers, no polling, no IPC, and no separate process
or service. `TaskbarLite.exe` itself lives for a second or two per login.

Full mode adds one process: `TaskbarLite.exe --background`, a hidden window with a
notification-area icon. It does nothing on a timer - it waits for the shell's `TaskbarCreated`
broadcast, re-applies the look when it arrives, and sleeps the rest of the time.

## Files

| File | Purpose |
| --- | --- |
| `TaskbarLite.cpp` | Host: setup menu, window-level transparency, hook-based loading of the DLL, login entry, lite/full run modes, logging |
| `TaskbarLiteTap.cpp` | `TaskbarLiteTap.dll`: the XAML diagnostics TAP that styles the taskbar and the hover preview |
| `Setup/` | WinUI 3 setup app (`TaskbarLiteSetup.exe`): the primary setup window |
| `Enable startup.bat` / `Disable startup.bat` | Add or remove the login entry without the menu |
| `build.bat` | Builds the host and the TAP with MSVC |
| `pack.ps1` | Builds everything and stages the release zip in `dist\` |
| `.gitignore` | Keeps build output out of the repo |

## Command line

```
TaskbarLite.exe                          open the setup window (same as TaskbarLiteSetup.exe)
TaskbarLite.exe --apply                  apply the saved look without opening setup
TaskbarLite.exe --setup                  show the setup menu
TaskbarLite.exe --mode lite              apply once and exit (default)
TaskbarLite.exe --mode full              stay in the notification area
TaskbarLite.exe --background             the resident full-mode app (what the login entry runs)
TaskbarLite.exe --stop-background        stop the resident app
TaskbarLite.exe --taskbar clear          taskbar fully see-through
TaskbarLite.exe --taskbar 202020         taskbar in a solid colour
TaskbarLite.exe --opacity 60             opacity of that colour, 0-100
TaskbarLite.exe --separator off          remove the top separator line (default)
TaskbarLite.exe --separator on           keep the top separator line
TaskbarLite.exe --preview clear          hover preview see-through
TaskbarLite.exe --preview default        hover preview left at Windows' grey
TaskbarLite.exe --preview 000000         hover preview solid black
TaskbarLite.exe --preview 1E1E2E         hover preview in another colour
TaskbarLite.exe --preview-opacity 80     opacity of that preview colour, 0-100
TaskbarLite.exe --menu default           right-click menus left at Windows' look
TaskbarLite.exe --menu 202020            right-click menus in a colour
TaskbarLite.exe --menu-opacity 90        opacity of those menus, 0-100
TaskbarLite.exe --install                apply and confirm (used by "Enable startup.bat")
TaskbarLite.exe --uninstall              remove the login entry
TaskbarLite.exe --startup                the lite-mode login entry: apply, never ask
```

Settings live in `HKCU\Software\TaskbarLite` (`TaskbarColor`, `TaskbarOpacity`,
`RemoveSeparator`, `PreviewMode`, `PreviewColor`, `PreviewOpacity`, `MenuMode`, `MenuColor`,
`MenuOpacity`, `BackgroundMode`). On first
run, values are read from the old `HKCU\Software\ClearTaskbar` key and rewritten under the new
name. The login entry is a plain per-user value in
`HKCU\Software\Microsoft\Windows\CurrentVersion\Run` - no admin rights, no service, no
scheduled task. It runs `TaskbarLite.exe --startup` in lite mode or `TaskbarLite.exe --background`
in full mode. The entry is rewritten automatically if the folder moves or the mode changes, and
the old `ClearTaskbar` login value is removed when the new one is written.

A short log is written to `%TEMP%\TaskbarLite.log` on every run.

## Download

Grab the zip from the [latest release](https://github.com/neonekki/TaskbarLite/releases/latest)
and extract the whole archive into a folder of its own - keep every file together. The setup app
needs its companion `.xbf`, `.pri` and helper `.dll` files next to it, and the engine needs
`TaskbarLiteTap.dll` beside `TaskbarLite.exe`. `TaskbarLiteSetup.exe` is the primary setup
window (run it directly, or run `TaskbarLite.exe` / `TaskbarLite.exe --setup` to open it).

Nothing has to be installed first: the zip carries the VC++ runtime and the Windows App SDK
runtime files the setup window uses, so it also starts on a clean Windows 11 with neither the
redistributable nor the Windows App Runtime present. And if the setup window still refuses to
start, `TaskbarLite.exe` says so and opens the built-in setup dialog instead - the settings are
the same either way.

## Build

The setup window is a WinUI 3 app built with MSBuild (Visual Studio with the "Windows application
development" workload + "C++ WinUI app development tools"):

```bat
msbuild Setup\TaskbarLiteSetup.vcxproj -restore -p:Configuration=Release -p:Platform=x64
```

The engine and its TAP are built with MSVC from a developer prompt, or just run `build.bat`:

```bat
rc /nologo /fo TaskbarLite.res TaskbarLite.rc
cl /nologo /O1 /MT /GS- /EHsc /LD TaskbarLiteTap.cpp /Fe:TaskbarLiteTap.dll /link /NODEFAULTLIB:MSVCRT user32.lib advapi32.lib RuntimeObject.lib WindowsApp.lib
cl /nologo /O1 /MT /GS- /EHsc TaskbarLite.cpp TaskbarLite.res /Fe:TaskbarLite.exe /link /SUBSYSTEM:WINDOWS user32.lib dwmapi.lib advapi32.lib comdlg32.lib uxtheme.lib gdi32.lib shell32.lib
del *.obj *.lib *.exp *.res
```

To produce the release archive (both builds, the runtime files and the zip):

```powershell
powershell -ExecutionPolicy Bypass -File pack.ps1 -Version 1.3.0
```

It writes `dist\TaskbarLite-<version>\` and `dist\TaskbarLite-<version>.zip`.

Prebuilt binaries are provided on the releases page, which is the recommended way to get them.

## Requirements and caveats

- Windows 11 **x64**, 22H2 or newer. Developed and tested on build 26300 (26H2).
- **Explorer restarts reset the look in lite mode.** Open setup and press Apply, run
  `TaskbarLite.exe --apply`, or log out and back in.
  Full mode restores it automatically.
- **Other taskbar tools fight over the same layers.** Several XAML diagnostics consumers can be
  attached at once, but whichever one writes `BackgroundFill` / `HoverFlyoutBackground` last
  wins, so TranslucentTB, Windhawk taskbar mods and similar may undo the look.
- The element names above are internal to Windows and are not a stable public API; a future
  build may need them adjusted.
- The binaries are **unsigned**, so SmartScreen may warn about an unknown publisher on first run
  (`More info` -> `Run anyway`).
- No separate runtime install is needed - the zip bundles the VC++ runtime and the Windows App SDK
  runtime. If the WinUI setup window still cannot start, the host falls back to its built-in
  settings dialog and notes why in `%TEMP%\TaskbarLite.log`.

## License

GPLv3 - see [LICENSE](LICENSE).

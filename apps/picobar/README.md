# PicoBar

The Pico taskbar app: taskbar color and opacity, the 1px separator line along its top edge,
the hover-preview background and the right-click menus. It grew out of TaskbarLite, whose public
GPLv3 repo stays as it was; this copy is part of Pico and is under
Pico's license, PolyForm Noncommercial 1.0.0.

Picod runs `TaskbarLite.exe --apply --picod` when PicoBar is turned on, at login and after
Explorer restarts. It reads `%APPDATA%\PicoBar\settings.ini`, applies the look and exits.
The Pico Hub edits that file (`settings.schema.json` lists every key). Older TaskbarLite
settings in `HKCU\Software\TaskbarLite` move into the file once and stay in the registry.

## Files

| File | What it is |
| --- | --- |
| `TaskbarLite.cpp` | `TaskbarLite.exe`: window-level transparency, injects the TAP, exits |
| `TaskbarLiteTap.cpp` | `TaskbarLiteTap.dll`: styles the XAML inside explorer and ShellExperienceHost |
| `settings_ini.h` | INI keys, the old registry names, the file template |
| `settings.schema.json` | Every setting, for the Hub's page |
| `tests/settings_test.cpp` | Settings mapping and the AppContainer read check |
| `build.bat` | Builds both (the root `build.cmd` calls it) |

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

The only resident code is `TaskbarLiteTap.dll` inside `explorer.exe`: an event-driven visual-tree
callback with no timers, no polling, no IPC and no process of its own. `TaskbarLite.exe` lives
for a second or two per apply. Picod re-runs it when the shell broadcasts `TaskbarCreated`.

## Requirements and caveats

- Windows 11 **x64**, 22H2 or newer. Developed and tested on build 26300 (26H2).
- **Other taskbar tools fight over the same layers.** Several XAML diagnostics consumers can be
  attached at once, but whichever one writes `BackgroundFill` / `HoverFlyoutBackground` last
  wins, so TranslucentTB, Windhawk taskbar mods and similar may undo the look.
- The element names above are internal to Windows and are not a stable public API; a future
  build may need them adjusted.
- The binaries are **unsigned**, so SmartScreen may warn about an unknown publisher on first run
  (`More info` -> `Run anyway`).

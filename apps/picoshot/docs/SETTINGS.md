# settings.ini reference

PicoShot keeps all settings in one plain text file per Windows user:

```
%APPDATA%\PicoShot\settings.ini
```

`%APPDATA%` is the Roaming AppData known folder (`FOLDERID_RoamingAppData`), usually `C:\Users\<name>\AppData\Roaming`. The file never lives in Program Files, because a normal user cannot write there.

The source of truth for keys and defaults is `src/common/settings.cpp`. The shipped template is `res/settings.default.ini`. A unit test fails if the template and the code disagree, or if a key below is missing from the template.

Other files in the same folder, not settings: `state.ini` (what PicoShot remembers between captures: the last mode, the custom color, the last Save As folder) and `picoshot.log`. PicoKit leaves both alone.

## File rules

| Rule | Detail |
|---|---|
| Encoding | UTF-8. A BOM is accepted and kept on write. Other encodings make the file unreadable: PicoShot then uses all defaults and reports error 3 |
| Size | Up to 1 MB |
| Sections | `[name]`, case-insensitive |
| Keys | `key=value`, case-insensitive. Spaces around `=` are ignored |
| Comments | A line starting with `;` or `#`. An inline comment starts at a `;` that follows a space or tab: `dim_opacity=0.5 ; half` |
| Values | Trimmed. A `;` with no space before it is part of the value: `a;b` |
| Duplicates | The first occurrence of a key in a section wins |
| Missing key | Uses the default, silently |
| Invalid value | Uses the default. The daemon shows a notification naming the first invalid key, and GET_STATUS reports error 4 |
| Unknown keys and sections | Ignored on read, kept on write |
| First run | If the file is missing, the daemon creates it from the embedded `settings.default.ini` |

Booleans accept `true`, `false`, `1`, `0`, `yes`, `no`, `on` and `off`. Names in lists and choices are case-insensitive.

## When changes apply

| Keys | Applies |
|---|---|
| `[general] enabled`, `start_with_windows`, `log_level`, all of `[hotkey]` | After the daemon reloads: PicoKit sends RELOAD, the user picks Restart in the tray menu, or the change is made from the tray menu's Settings submenu (it reloads at once) |
| Everything else | At the next capture. PicoShot.exe reads the file every time it starts |

## [meta]

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `schema_version` | integer | `1` | 1 or more | Bumped only on a breaking change. A value above what the build knows shows a warning (error 5); known keys still load |

## [general]

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `enabled` | bool | `true` | | `false` disarms the hotkey. The tray Enabled item, ENABLE and DISABLE write this key |
| `start_with_windows` | bool | `true` | | Adds or removes the `PicoShot` value under `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` |
| `log_level` | choice | `off` | `off`, `error`, `debug` | Log file: `picoshot.log` next to settings.ini, rotated to `picoshot.log.old` at 1 MB |

## [hotkey]

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `capture` | hotkey | `Win+Shift+S` | Modifiers `Win`, `Ctrl`, `Alt`, `Shift` plus one key: `A`-`Z`, `0`-`9`, `F1`-`F24`, `PrintScreen` (`PrtSc`), `Pause`, `Insert`, `Delete`, `Home`, `End`, `PageUp`, `PageDown`, `Space` | A letter, digit or Space needs `Win`, `Ctrl` or `Alt`, so typing keeps working. `PrintScreen` alone is allowed |
| `takeover_windows_handler` | bool | `true` | | Only for `Win+Shift+S`. `true`: a keyboard hook takes the combo before Windows sees it. `false`: PicoShot uses RegisterHotKey, which fails because Windows owns the combo (error 1) |

## [capture]

Read by PicoShot.exe at every capture.

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `default_mode` | choice | `region` | `region`, `window`, `fullscreen` | Mode selected when the overlay opens |
| `remember_last_mode` | bool | `true` | | Start in the mode the last capture ended in, instead of `default_mode`. PicoShot keeps it in `state.ini` next to settings.ini |
| `fullscreen_default_target` | choice | `current_monitor` | `current_monitor`, `all` | What the Fullscreen button (and a click in Fullscreen mode) captures without the dropdown. `current_monitor` is the monitor under the cursor |
| `dim_opacity` | number | `0.5` | 0.0 to 0.9 | Darkness of the frozen screen outside the selection |
| `show_dimensions` | bool | `true` | | Width x height readout near the cursor while selecting |
| `include_cursor` | bool | `false` | | Draw the mouse cursor into the screenshot |

## [annotation]

Read by PicoShot.exe at every capture.

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `default_tool` | choice | `pen` | `pen`, `rectangle`, `arrow`, `text`, `blur`, `select` | Tool selected when the toolbar appears |
| `palette` | color list | `#FF3B30,#34C759,#FFFFFF` (red, green, white) | 1 to 6 colors, each `#RRGGBB` | One toolbar dot per color. A custom color swatch follows the dots; its color comes from a picker and is kept in `state.ini` |
| `default_color_index` | integer | `0` | 0 to palette size minus 1 | |
| `widths` | integer list | `2,4,8` | Exactly 3 values, each 1 to 64 (pixels) | Pixels at 100% scaling; on a 125% monitor a 4 becomes 5. `widths[default_width_index]` is the starting thickness. The thickness slider and the mouse wheel then set any value from 1 to 64 |
| `default_width_index` | integer | `1` | 0, 1, 2 | |
| `rectangle_filled` | bool | `false` | | Filled rectangles instead of outlines |
| `font` | text | `Segoe UI` | Font family name, up to 63 characters | Text tool, until a font is picked in the text format bar (remembered in `state.ini`) |
| `font_size` | integer | `24` | 6 to 200 | Text tool, in pixels at 100% scaling, like `widths`, until a size is picked in the text format bar |
| `blur_mode` | choice | `pixelate` | `pixelate`, `blur` | Blur tool |
| `blur_strength` | integer | `12` | 1 to 100 | Block size for `pixelate`, radius for `blur`, in pixels at 100% scaling. The effect reads only the captured screen inside the selection |

## [after_capture]

Read by PicoShot.exe at every capture.

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `on_confirm` | action list | `copy` | `copy`, or `copy,save` | Finish (check button, Ctrl+C) always copies. With `save` it also saves to `folder`, like `auto_save=true` |
| `close_after_copy` | bool | `true` | | Ctrl+C closes the capture. With `false` it copies and the capture stays open. The Finish button always closes |
| `close_after_save` | bool | `true` | | Save As (Ctrl+Shift+S) closes the capture after a successful save. With `false` the overlay stays for more edits. The Save button always closes |
| `show_toast` | bool | `false` | | A small card at the bottom right of the capture's monitor: thumbnail, what happened, file name. A click opens the folder with the file selected. It stays while the pointer is on it. The capture process stays alive for `toast_duration_ms` after freeing its frames; a new capture closes it first |
| `toast_duration_ms` | integer | `1500` | 500 to 10000 | |
| `play_sound` | bool | `false` | | The Windows "Notification" sound (`SystemNotification`) on copy or save |
| `open_folder_after_save` | bool | `false` | | Open Explorer with the saved file selected, after an automatic save or Save As |

## [saving]

Read by PicoShot.exe from Phase 2 on.

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `auto_save` | bool | `false` | | `true` saves every finished screenshot to `folder` too. The Save button saves either way. Also at the top of the tray menu's Settings |
| `folder` | path | `%PICTURES%\PicoShot` | Up to 259 characters | `%PICTURES%` at the start is the Pictures known folder (follows OneDrive). Other `%VAR%` environment variables expand. Created if missing |
| `subfolder_by_date` | bool | `false` | | Save into a `yyyy-MM` subfolder, created when missing |
| `format` | choice | `png` | `png`, `jpg`, `bmp` | Encoded with WIC |
| `jpeg_quality` | integer | `92` | 1 to 100 | Only for `jpg` |
| `filename_prefix` | bool | `true` | | `false` removes a leading `PicoShot` and the `_`, `-`, space or `.` after it from `filename_pattern`, so `PicoShot_2026-12-18_14-03-22.png` becomes `2026-12-18_14-03-22.png`. Also applies to the Save As default name |
| `filename_pattern` | text | `PicoShot_{yyyy}-{MM}-{dd}_{HH}-{mm}-{ss}` | Up to 127 characters, none of `\ / : * ? " < > \|` | Tokens below. The extension comes from `format` |
| `on_conflict` | choice | `append_number` | `append_number` | An existing file is never overwritten. A pattern without `{n}` gets `_2`, `_3` and so on |

`filename_pattern` tokens are case-sensitive:

| Token | Value |
|---|---|
| `{yyyy}` `{MM}` `{dd}` | Year, month, day of the capture, local time |
| `{HH}` `{mm}` `{ss}` `{ms}` | Hour (24 h), minute, second, millisecond (3 digits) |
| `{n}` | The lowest number from 1 that gives a file name not taken yet in the folder |
| `{mode}` | `region`, `window` or `fullscreen` |
| `{monitor}` | Number of the monitor holding most of the capture: the primary monitor is 1, the others follow left to right, then top to bottom |

Any other `{word}` stays in the name as typed.
| `save_as_remember_last_folder` | bool | `true` | | Save As opens in the folder used last time (`state.ini` `[saving] last_save_as_folder`); otherwise, and the first time, in `folder` |

## [clipboard]

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `formats` | format list | `png,dib` | Any of `png`, `dib`, at least one | `png` is the registered "PNG" format (browsers, Discord). `dib` is `CF_DIBV5` (Paint, Office) |

## [ui]

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `theme` | choice | `system` | `system`, `dark`, `light` | Mode bar and toolbar colors. `system` follows the Windows app theme (Settings, Personalization, Colors, app mode) |
| `bar_style` | choice | `blur` | `blur`, `solid` | Mode bar, toolbar and popover background. `blur`: the frozen screen under the bar, blurred and tinted with the theme color (like Windows 11 Mica Alt; works on Windows 10 too). `solid`: the plain theme color |
| `toolbar_position` | choice | `auto` | `auto`, `below`, `above` | `auto`: below the selection, above if there is no room, inside for a full-screen selection. `below` and `above` go inside when their side has no room |

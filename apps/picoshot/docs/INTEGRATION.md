# Toolkit integration contract

This document, together with `SETTINGS.md`, is everything Toolkit needs to build a PicoShot tab. PicoShot has no Toolkit code. Toolkit talks to PicoShot through four things:

1. A registry key that says PicoShot is installed.
2. `settings.ini`, which Toolkit reads and writes directly.
3. Window messages to the running daemon.
4. The installer and uninstaller command lines.

Numbers in this document are a public contract. They are never renumbered. New ones are only added.

## 1. Detection

The installer writes this key (Phase 6). It lives in the 64-bit registry view: from a 32-bit or AnyCPU process, open it with `RegistryView.Registry64`.

```
HKEY_LOCAL_MACHINE\Software\Synergy\PicoShot
    InstallPath     REG_SZ   folder holding PicoShotd.exe and PicoShot.exe, no trailing backslash
    Version         REG_SZ   semantic version, for example "0.1.0"
    SchemaVersion   REG_DWORD  settings.ini schema this version writes and understands
```

PicoShot is installed when the key exists and `InstallPath\PicoShotd.exe` exists.

The running daemon's version can differ from `Version` during an update. Ask it with GET_VERSION (section 3).

## 2. Settings

| Item | Value |
|---|---|
| Path | `Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData) + "\PicoShot\settings.ini"` |
| Encoding | UTF-8. Keep a BOM if the file has one. Write without one if it has none |
| Missing file | Treat as all defaults. The daemon creates it on its next start or RELOAD |
| Schema | `[meta] schema_version`. If it is above the version Toolkit knows, show a message and edit nothing |
| Every key, default and range | `docs/SETTINGS.md` |
| Other files in that folder | `state.ini` (PicoShot's memory between captures) and `picoshot.log`. Not settings: do not show or edit them |

Rules for writing:

1. Read the file, change only the lines of the keys you edit, write it back. Keep comments, blank lines, unknown keys and unknown sections exactly as they were. PicoShot's own writer does the same.
2. To add a key, put it after the last key of its section. To add a section, append it at the end of the file.
3. Write to `settings.ini.tmp` in the same folder, then replace `settings.ini` with it (`File.Replace`, or `File.Move` with overwrite). A reader then never sees half a file.
4. Values must not contain line breaks, and must not contain a `;` right after a space or tab, because that starts a comment.
5. After writing, send RELOAD. Capture settings apply at the next capture even without it. Hotkey, enabled, start-with-Windows and log level need RELOAD.
6. After RELOAD, read GET_STATUS. If `SETTINGS_WARNING` is set and the error is 4, a value was invalid: the daemon has shown a notification naming the first invalid key.

## 3. Control channel

The daemon owns one hidden top-level window.

| Item | Value |
|---|---|
| Window class | `PicoShotDaemonWindow` |
| Window title | `PicoShot` |
| Message | `RegisterWindowMessage("PicoShot.Command")` |
| How to send | `SendMessageTimeout(hwnd, msg, (IntPtr)command, IntPtr.Zero, SMTO_ABORTIFHUNG, 5000, out result)` |
| Result | The return value (`result`) |
| Alternative | `WM_COPYDATA` (0x004A) with `dwData = command`. `lpData` is ignored in v1. Same result |

No daemon running: `FindWindow` returns zero.

### Commands

| Value | Name | What it does | Returns |
|---|---|---|---|
| 1 | RELOAD | Re-reads settings.ini, re-arms the hotkey, adds or removes the Run entry, updates the tray icon | 1 |
| 2 | ENABLE | Writes `[general] enabled=true` to settings.ini and arms the hotkey | 1 |
| 3 | DISABLE | Writes `[general] enabled=false` to settings.ini and disarms the hotkey | 1 |
| 4 | GET_STATUS | Nothing | Status value, see below |
| 5 | QUIT | Removes the hook or hotkey and the tray icon, then exits | 1, sent before the window closes |
| 6 | CAPTURE | Reserved, not in v1 | 0 |
| 7 | GET_VERSION | Nothing | `(major << 16) \| (minor << 8) \| patch`, so 0.1.0 is `0x000100` |
| 100 | (internal) | Sent by a second `PicoShotd.exe` start. Not for Toolkit | 1 |
| 101 | (internal) | `WM_COPYDATA` only, from PicoShot.exe: shows its error as a tray notification. Not for Toolkit | 1 |
| other | | Nothing | 0 |

ENABLE and DISABLE write the file, so the state survives a restart. If the file cannot be written, the change still applies until the daemon restarts, and GET_STATUS reports error 6.

### Status value (GET_STATUS)

Bits 0 to 15 are flags. Bits 16 to 31 are the last error code.

| Bit | Value | Name | Meaning |
|---|---|---|---|
| 0 | `0x0001` | RUNNING | Always set when the daemon answers |
| 1 | `0x0002` | ENABLED | `[general] enabled` is true |
| 2 | `0x0004` | HOTKEY_ACTIVE | A hotkey press starts a capture |
| 3 | `0x0008` | TAKEOVER_ACTIVE | The Win+Shift+S keyboard hook is installed |
| 4 | `0x0010` | SETTINGS_WARNING | settings.ini was unreadable, invalid in places, or newer than this build |
| 5 | `0x0020` | STARTUP_REGISTERED | The `PicoShot` Run entry exists in `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` |

`ENABLED` set with `HOTKEY_ACTIVE` clear means the hotkey could not be armed. The error code says why.

### Error codes (status bits 16 to 31)

The code describes the most recent problem since the last RELOAD, ENABLE, DISABLE or start. 0 means none.

| Code | Name | Meaning | What Toolkit can tell the user |
|---|---|---|---|
| 0 | NONE | | |
| 1 | HOTKEY_TAKEN | RegisterHotKey failed: Windows or another program owns the combo | Pick another hotkey, close the other program, or turn on the Win+Shift+S takeover |
| 2 | HOOK_FAILED | The keyboard hook could not be installed | Restart PicoShot |
| 3 | SETTINGS_UNREADABLE | settings.ini exists but could not be read, or is not UTF-8. Defaults are in use | Repair or delete the file |
| 4 | SETTINGS_INVALID | Some values were invalid and use defaults | Check the values against SETTINGS.md |
| 5 | SETTINGS_NEWER | `schema_version` is newer than this PicoShot | Update PicoShot |
| 6 | SETTINGS_WRITE | settings.ini or its folder could not be written | Check folder permissions |
| 7 | STARTUP_KEY | The Run entry could not be added or removed | |
| 8 | SPAWN_FAILED | PicoShot.exe could not be started | Reinstall PicoShot |
| 9 | CAPTURE_CRASHED | PicoShot.exe ended with a crash code (0xC0000000 to 0xCFFFFFFF); that screenshot is lost | Report it with picoshot.log |

### C# example

```csharp
using System;
using System.Runtime.InteropServices;

static class PicoShot
{
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern uint RegisterWindowMessage(string name);
    [DllImport("user32.dll")]
    static extern IntPtr SendMessageTimeout(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam,
                                            uint flags, uint timeoutMs, out IntPtr result);

    const uint SMTO_ABORTIFHUNG = 0x0002;
    static readonly uint CommandMessage = RegisterWindowMessage("PicoShot.Command");

    public enum Command { Reload = 1, Enable = 2, Disable = 3, GetStatus = 4, Quit = 5, GetVersion = 7 }

    [Flags]
    public enum Status { Running = 0x1, Enabled = 0x2, HotkeyActive = 0x4, TakeoverActive = 0x8,
                         SettingsWarning = 0x10, StartupRegistered = 0x20 }

    /// <summary>Returns the command result, or null when no daemon is running or it does not answer.</summary>
    public static long? Send(Command cmd)
    {
        IntPtr hwnd = FindWindow("PicoShotDaemonWindow", null);
        if (hwnd == IntPtr.Zero) return null;
        IntPtr result;
        if (SendMessageTimeout(hwnd, CommandMessage, (IntPtr)(int)cmd, IntPtr.Zero,
                               SMTO_ABORTIFHUNG, 5000, out result) == IntPtr.Zero) return null;
        return result.ToInt64();
    }

    public static (Status flags, int error)? GetStatus()
    {
        long? v = Send(Command.GetStatus);
        if (v == null) return null;
        return ((Status)(v.Value & 0xFFFF), (int)((v.Value >> 16) & 0xFFFF));
    }
}
```

## 4. Process control

| Task | How |
|---|---|
| Is it running? | `FindWindow("PicoShotDaemonWindow", null) != IntPtr.Zero` |
| Start | Run `InstallPath\PicoShotd.exe` with no arguments, as the normal user (see below) |
| Quit | Send QUIT. Or run `PicoShotd.exe --quit`: it asks the running daemon to exit and waits up to 5 s. Exit code 0 when no daemon is left, 1 when it is still running |
| Restart | Quit, wait for the process to exit (up to 5 s), start |
| Start twice | The second process exits at once. The running daemon shows "PicoShot is already running" |

The daemon must run as the normal user, never elevated. An elevated daemon would run its capture overlay elevated too, and its settings writes would come from an admin token. If Toolkit runs elevated, it must not start `PicoShotd.exe` directly. Start it through the shell as the signed-in user, for example `explorer.exe "<InstallPath>\PicoShotd.exe"`, or through a non-elevated helper.

Messages from an elevated Toolkit reach the non-elevated daemon, because Windows allows messages to a lower integrity level. A non-elevated Toolkit also reaches it.

## 5. Install, update, uninstall (Phase 6)

| Task | Command (run elevated) |
|---|---|
| Install or update | `PicoShot-<version>-setup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART` |
| Install without start with Windows | add `/TASKS="!startup"` |
| Uninstall | `"<InstallPath>\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART` |
| Uninstall and remove settings | add `/REMOVEUSERDATA` |

- The installer runs `PicoShotd.exe --quit` before replacing files. Afterwards it runs `PicoShotd.exe --startup on|off` as the signed-in user (writes `start_with_windows`), then starts the daemon through `explorer.exe`, so the daemon never inherits setup's elevation.
- An update is a newer installer run over the old one. `%APPDATA%\PicoShot` keeps every setting; only `start_with_windows` follows the "Start with Windows" task, which Inno remembers from the last install.
- Uninstall runs `PicoShotd.exe --uninstall` (quits the daemon, removes the HKCU Run value), then removes the program files and the HKLM detection key. It asks whether to remove `%APPDATA%\PicoShot` (settings, state, log); silent uninstall keeps it unless `/REMOVEUSERDATA` is given. Saved screenshots are never removed.
- An uninstall elevated with another administrator's account sees that account's HKCU and %APPDATA%; the signed-in user's Run value and settings then stay.
- PicoShot never changes Explorer settings. The Win+Shift+S takeover is a keyboard hook that exists only while the daemon runs, so nothing needs undoing at uninstall.
- The installer is not code-signed in v1. Windows SmartScreen may warn on the first run.

## 6. Versions

| Item | Rule |
|---|---|
| `Version` | Semantic versioning: MAJOR.MINOR.PATCH |
| `SchemaVersion` | Rises only on a breaking settings change: a key renamed, removed, or given a new meaning. New keys do not raise it |
| Command and status numbers | Never change meaning. New commands, flags and error codes take new numbers |
| Toolkit seeing a newer `SchemaVersion` | Show "Update Toolkit to edit these settings" and keep the tab read-only |

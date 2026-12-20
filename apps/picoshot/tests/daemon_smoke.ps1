<#
Smoke test for PicoShotd.exe, driven the way PicoKit will drive it: FindWindow,
RegisterWindowMessage("PicoShot.Command") and SendMessage, from C# through P/Invoke.

Uses its own settings.ini in %TEMP%\picoshot_smoke (start_with_windows=false), so the
real %APPDATA%\PicoShot and the HKCU Run key are left alone. Sends synthetic key presses
(Win+Shift+S, Ctrl+Alt+Shift+F11), which briefly opens the Phase 1 placeholder window.

  powershell -ExecutionPolicy Bypass -File tests\daemon_smoke.ps1 -BuildDir C:\b\picoshot
  add -IdleSeconds 600 for the full idle CPU check, -ExplorerRestart to test the tray icon return.
#>
param(
    [Parameter(Mandatory = $true)][string]$BuildDir,
    [int]$IdleSeconds = 30,
    [switch]$ExplorerRestart
)
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class PicoShotCtl {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern uint RegisterWindowMessage(string s);
    [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr h, uint msg, IntPtr w, IntPtr l, uint flags, uint timeout, out IntPtr result);
    [DllImport("user32.dll", SetLastError = true)] static extern uint SendInput(uint n, INPUT[] inputs, int size);

    public static bool Running() { return FindWindow("PicoShotDaemonWindow", null) != IntPtr.Zero; }

    // Returns the command result, or -1 if no daemon answers.
    public static long Send(int cmd) {
        IntPtr h = FindWindow("PicoShotDaemonWindow", null);
        if (h == IntPtr.Zero) return -1;
        IntPtr r;
        if (SendMessageTimeout(h, RegisterWindowMessage("PicoShot.Command"), (IntPtr)cmd, IntPtr.Zero, 2, 5000, out r) == IntPtr.Zero) return -1;
        return r.ToInt64();
    }

    [StructLayout(LayoutKind.Sequential)] struct KEYBDINPUT { public ushort wVk; public ushort wScan; public uint dwFlags; public uint time; public IntPtr dwExtraInfo; }
    [StructLayout(LayoutKind.Sequential)] struct MOUSEINPUT { public int dx; public int dy; public uint mouseData; public uint dwFlags; public uint time; public IntPtr dwExtraInfo; }
    [StructLayout(LayoutKind.Explicit)] struct INPUT { [FieldOffset(0)] public uint type; [FieldOffset(8)] public KEYBDINPUT ki; [FieldOffset(8)] public MOUSEINPUT mi; }

    // Presses the keys in order, then releases them in reverse order.
    public static uint Press(params ushort[] vks) {
        INPUT[] a = new INPUT[vks.Length * 2];
        for (int i = 0; i < vks.Length; i++) {
            a[i].type = 1; a[i].ki.wVk = vks[i];
            a[i].ki.dwFlags = (vks[i] == 0x5B) ? 1u : 0u;
            int j = vks.Length * 2 - 1 - i;
            a[j].type = 1; a[j].ki.wVk = vks[i];
            a[j].ki.dwFlags = 2u | ((vks[i] == 0x5B) ? 1u : 0u);
        }
        return SendInput((uint)a.Length, a, Marshal.SizeOf(typeof(INPUT)));
    }
}
'@

$VK_LWIN = 0x5B; $VK_LSHIFT = 0xA0; $VK_LCONTROL = 0xA2; $VK_LMENU = 0xA4; $VK_F11 = 0x7A; $VK_S = 0x53
$CMD = @{ RELOAD = 1; ENABLE = 2; DISABLE = 3; GET_STATUS = 4; QUIT = 5; CAPTURE = 6; GET_VERSION = 7 }
$F = @{ RUNNING = 1; ENABLED = 2; HOTKEY = 4; TAKEOVER = 8; SETTINGS_WARNING = 0x10; STARTUP = 0x20 }

$script:failures = 0
function Check([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { Write-Host "PASS $name" } else { Write-Host "FAIL $name $detail"; $script:failures++ }
}
function Status { [PicoShotCtl]::Send($CMD.GET_STATUS) }
function Flags($s) { $s -band 0xFFFF }
function ErrCode($s) { ($s -shr 16) -band 0xFFFF }
function Has($s, $flag) { ((Flags $s) -band $flag) -eq $flag }
function CaptureProcs { @(Get-Process -Name PicoShot -ErrorAction SilentlyContinue) }
function KillCaptures { CaptureProcs | Stop-Process -Force; Start-Sleep -Milliseconds 300 }
function WaitFor([scriptblock]$cond, [int]$ms) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $ms) { if (& $cond) { return $true }; Start-Sleep -Milliseconds 50 }
    return [bool](& $cond)
}

$daemon = Join-Path $BuildDir 'PicoShotd.exe'
if (-not (Test-Path $daemon)) { throw "Not found: $daemon" }
if ([PicoShotCtl]::Running()) { throw 'A PicoShot daemon is already running. Quit it first.' }
KillCaptures

$dir = Join-Path $env:TEMP 'picoshot_smoke'
Remove-Item -Recurse -Force $dir -ErrorAction SilentlyContinue
New-Item -ItemType Directory $dir | Out-Null
$ini = Join-Path $dir 'settings.ini'
$log = Join-Path $dir 'picoshot.log'
$utf8Bom = New-Object System.Text.UTF8Encoding($true)
$base = @"
; written by daemon_smoke.ps1
[general]
enabled=true
start_with_windows=false
log_level=debug
toolkit_unknown=keep me

[hotkey]
capture=Win+Shift+S
takeover_windows_handler=true

[toolkit_section]
; a PicoKit comment
x=1
"@
function WriteIni([string]$text) { [IO.File]::WriteAllText($ini, $text, $utf8Bom) }
WriteIni $base
$runKeyBefore = $null -ne (Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name PicoShot -ErrorAction SilentlyContinue)

# 1. Start.
$p = Start-Process $daemon -ArgumentList '--settings', "`"$ini`"" -PassThru
Check 'daemon window appears' (WaitFor { [PicoShotCtl]::Running() } 3000)
$s = Status
Check 'status: running, enabled, hotkey, takeover' ((Has $s ($F.RUNNING + $F.ENABLED + $F.HOTKEY + $F.TAKEOVER))) ("status=0x{0:X}" -f $s)
Check 'status: no error, no warning' ((ErrCode $s) -eq 0 -and -not (Has $s $F.SETTINGS_WARNING)) ("status=0x{0:X}" -f $s)
Check 'GET_VERSION = 0.1.1' ([PicoShotCtl]::Send($CMD.GET_VERSION) -eq 0x000101)
Check 'reserved CAPTURE returns 0' ([PicoShotCtl]::Send($CMD.CAPTURE) -eq 0)
Check 'unknown command returns 0' ([PicoShotCtl]::Send(99) -eq 0)

# 2. Disable persists and keeps the rest of the file.
Check 'DISABLE returns 1' ([PicoShotCtl]::Send($CMD.DISABLE) -eq 1)
$s = Status
Check 'disabled: no enabled, no hotkey' (-not (Has $s $F.ENABLED) -and -not (Has $s $F.HOTKEY)) ("status=0x{0:X}" -f $s)
$text = [IO.File]::ReadAllText($ini)
Check 'settings.ini has enabled=false' ($text -match '(?m)^enabled=false\r?$')
Check 'unknown key, comment and section kept' ($text.Contains('toolkit_unknown=keep me') -and $text.Contains('; a PicoKit comment') -and $text.Contains('[toolkit_section]'))
$bytes = [IO.File]::ReadAllBytes($ini)
Check 'BOM kept' ($bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF)
[void][PicoShotCtl]::Press($VK_LWIN, $VK_LSHIFT, $VK_S)
Start-Sleep -Milliseconds 800
Check 'disabled: Win+Shift+S starts nothing' ((CaptureProcs).Count -eq 0)

# 3. Enable, then the hook path.
Check 'ENABLE returns 1' ([PicoShotCtl]::Send($CMD.ENABLE) -eq 1)
Check 'enabled again with takeover' (Has (Status) ($F.ENABLED + $F.HOTKEY + $F.TAKEOVER))
[void][PicoShotCtl]::Press($VK_LWIN, $VK_LSHIFT, $VK_S)
Check 'Win+Shift+S starts PicoShot.exe' (WaitFor { (CaptureProcs).Count -ge 1 } 2000)
Start-Sleep -Milliseconds 300
[void][PicoShotCtl]::Press($VK_LWIN, $VK_LSHIFT, $VK_S)
Start-Sleep -Milliseconds 800
Check 'second press while open starts nothing' ((CaptureProcs).Count -eq 1)
$spawn = Select-String -Path $log -Pattern 'capture placeholder started, (\d+) ms' | Select-Object -Last 1
if ($spawn) { Write-Host ("INFO hotkey to capture process main: {0} ms" -f $spawn.Matches[0].Groups[1].Value) }
KillCaptures

# 4. RegisterHotKey path with another combo.
WriteIni ($base -replace 'capture=Win\+Shift\+S', 'capture=Ctrl+Alt+Shift+F11')
Check 'RELOAD returns 1' ([PicoShotCtl]::Send($CMD.RELOAD) -eq 1)
$s = Status
Check 'Ctrl+Alt+Shift+F11: hotkey active, no hook' ((Has $s $F.HOTKEY) -and -not (Has $s $F.TAKEOVER)) ("status=0x{0:X}" -f $s)
[void][PicoShotCtl]::Press($VK_LCONTROL, $VK_LMENU, $VK_LSHIFT, $VK_F11)
Check 'Ctrl+Alt+Shift+F11 starts PicoShot.exe' (WaitFor { (CaptureProcs).Count -ge 1 } 2000)
KillCaptures

# 5. Invalid value falls back to the default and is reported.
WriteIni ($base -replace 'capture=Win\+Shift\+S', 'capture=Shift+S')
[void][PicoShotCtl]::Send($CMD.RELOAD)
$s = Status
Check 'invalid hotkey: settings warning, error 4' ((Has $s $F.SETTINGS_WARNING) -and (ErrCode $s) -eq 4) ("status=0x{0:X}" -f $s)
Check 'invalid hotkey: default Win+Shift+S hooked' (Has $s ($F.HOTKEY + $F.TAKEOVER))

# 6. Win+Shift+S without takeover: Windows owns it, reported as error 1.
WriteIni ($base -replace 'takeover_windows_handler=true', 'takeover_windows_handler=false')
[void][PicoShotCtl]::Send($CMD.RELOAD)
$s = Status
Check 'no takeover: hotkey inactive, error 1 (taken)' (-not (Has $s $F.HOTKEY) -and (ErrCode $s) -eq 1) ("status=0x{0:X}" -f $s)

# 7. Corrupt file (not UTF-8): defaults, error 3.
[IO.File]::WriteAllBytes($ini, [byte[]](0x5B, 0x61, 0x5D, 0x0A, 0x6B, 0x3D, 0xFF, 0xFE, 0x0A))
[void][PicoShotCtl]::Send($CMD.RELOAD)
$s = Status
Check 'corrupt file: error 3, defaults armed' ((ErrCode $s) -eq 3 -and (Has $s ($F.HOTKEY + $F.TAKEOVER))) ("status=0x{0:X}" -f $s)

# 8. Missing file: the daemon recreates it from the embedded defaults (start_with_windows=true there,
#    so restore the test file right after to keep the Run key untouched for long).
Remove-Item $ini
[void][PicoShotCtl]::Send($CMD.RELOAD)
Check 'missing file: recreated from defaults' ((Test-Path $ini) -and ([IO.File]::ReadAllText($ini)).Contains('filename_pattern='))
Check 'missing file: no error' ((ErrCode (Status)) -eq 0)
WriteIni $base
[void][PicoShotCtl]::Send($CMD.RELOAD)
Check 'valid file again: no error, Run entry removed' ((ErrCode (Status)) -eq 0 -and -not (Has (Status) $F.STARTUP))

# 9. Second instance exits and leaves one daemon.
$p2 = Start-Process $daemon -ArgumentList '--settings', "`"$ini`"" -PassThru
Check 'second instance exits' ($p2.WaitForExit(3000))
Check 'one daemon left' (@(Get-Process -Name PicoShotd).Count -eq 1)

# 10. Explorer restart (optional): the tray icon must come back.
if ($ExplorerRestart) {
    Stop-Process -Name explorer -Force
    $null = WaitFor { Get-Process explorer -ErrorAction SilentlyContinue } 15000
    if (-not (Get-Process explorer -ErrorAction SilentlyContinue)) { Start-Process explorer.exe }
    Check 'TaskbarCreated: tray icon added again' (WaitFor { (Get-Content $log -Raw) -match 'TaskbarCreated' } 15000)
    Check 'hook still active after Explorer restart' (Has (Status) $F.TAKEOVER)
}

# 11. Idle footprint. Windows thread-pool workers (started by shell and registry calls)
#     exit after about 30 s of no work, so wait for the thread count to settle first.
$settled = WaitFor { $p.Refresh(); $p.Threads.Count -eq 1 } 120000
Check 'idle: one thread within 120 s' $settled ("threads=" + $p.Threads.Count)
$p.Refresh()
$cpu0 = $p.TotalProcessorTime.TotalMilliseconds
$counterName = (Get-Counter '\Process(PicoShotd*)\ID Process').CounterSamples | Where-Object { $_.CookedValue -eq $p.Id } | Select-Object -First 1
$inst = $counterName.InstanceName
$pws = (Get-Counter "\Process($inst)\Working Set - Private").CounterSamples[0].CookedValue
Start-Sleep -Seconds $IdleSeconds
$p.Refresh()
$cpu = $p.TotalProcessorTime.TotalMilliseconds - $cpu0
Write-Host ("IDLE private commit {0:N0} KB, private working set {1:N0} KB, working set {2:N0} KB, threads {3}, handles {4}, CPU {5} ms over {6} s" -f `
    ($p.PrivateMemorySize64 / 1KB), ($pws / 1KB), ($p.WorkingSet64 / 1KB), $p.Threads.Count, $p.HandleCount, $cpu, $IdleSeconds)
Check 'idle: no CPU' ($cpu -eq 0) ("cpu=$cpu ms")

# 12. --quit stops it.
$q = Start-Process $daemon -ArgumentList '--quit' -PassThru -Wait
Check '--quit exits 0' ($q.ExitCode -eq 0)
Check 'daemon gone' ($p.WaitForExit(3000))
Check 'no PicoShot process left' ((CaptureProcs).Count -eq 0 -and @(Get-Process -Name PicoShotd -ErrorAction SilentlyContinue).Count -eq 0)
$runKeyAfter = $null -ne (Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name PicoShot -ErrorAction SilentlyContinue)
Check 'Run key unchanged (start_with_windows=false)' ($runKeyBefore -eq $runKeyAfter)

Write-Host ""
Write-Host ("{0} failure(s). Log: {1}" -f $script:failures, $log)
exit $script:failures

<#
Smoke test for the Phase 2 capture path: hotkey, frozen overlay, drag selection, Enter,
Ctrl+C, Esc, clipboard, auto-save, file names, a failing save folder, and timings.

It shows a test window whose every pixel encodes its own position, drags a selection over
it with synthetic mouse input, and checks the clipboard and the saved file pixel by pixel
(sampled), so an offset or scaling error of one pixel fails the test.

Uses its own settings in %TEMP%\picoshot_capture. The real %APPDATA%\PicoShot, the Pictures
folder and the Run key are left alone. Moves the mouse and replaces the clipboard.

  powershell -ExecutionPolicy Bypass -File tests\capture_smoke.ps1 -BuildDir C:\b\picoshot
  -Runs 10 sets how many Enter captures are timed (default 5).
#>
param(
    [Parameter(Mandatory = $true)][string]$BuildDir,
    [int]$Runs = 5
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing

Add-Type -ReferencedAssemblies System.Windows.Forms, System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Text;
public static class Cap {
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr v);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll", SetLastError = true)] static extern uint SendInput(uint n, INPUT[] inputs, int size);

    [StructLayout(LayoutKind.Sequential)] struct KEYBDINPUT { public ushort wVk; public ushort wScan; public uint dwFlags; public uint time; public IntPtr dwExtraInfo; }
    [StructLayout(LayoutKind.Sequential)] struct MOUSEINPUT { public int dx; public int dy; public uint mouseData; public uint dwFlags; public uint time; public IntPtr dwExtraInfo; }
    [StructLayout(LayoutKind.Explicit)] struct INPUT { [FieldOffset(0)] public uint type; [FieldOffset(8)] public KEYBDINPUT ki; [FieldOffset(8)] public MOUSEINPUT mi; }

    public static string ForegroundClass() {
        StringBuilder sb = new StringBuilder(256);
        GetClassName(GetForegroundWindow(), sb, 256);
        return sb.ToString();
    }

    public static bool DaemonRunning() { return FindWindow("PicoShotDaemonWindow", null) != IntPtr.Zero; }

    public static bool OverlayVisible() {
        IntPtr h = FindWindow("PicoShotOverlay", null);
        return h != IntPtr.Zero && IsWindowVisible(h);
    }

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

    static void Mouse(uint flags) {
        INPUT[] a = new INPUT[1];
        a[0].type = 0; a[0].mi.dwFlags = flags;
        SendInput(1, a, Marshal.SizeOf(typeof(INPUT)));
    }

    // Left-button drag in physical pixels, in steps so the overlay sees moves in between.
    public static void Drag(int x1, int y1, int x2, int y2, bool doubleClickAfter) {
        SetCursorPos(x1, y1); System.Threading.Thread.Sleep(60);
        Mouse(0x0002); System.Threading.Thread.Sleep(30);
        for (int i = 1; i <= 10; i++) {
            SetCursorPos(x1 + (x2 - x1) * i / 10, y1 + (y2 - y1) * i / 10);
            System.Threading.Thread.Sleep(15);
        }
        Mouse(0x0004); System.Threading.Thread.Sleep(60);
    }

    public static void RightClick() { Mouse(0x0008); Mouse(0x0010); }

    public static void Click(int x, int y) {
        SetCursorPos(x, y); System.Threading.Thread.Sleep(80);
        Mouse(0x0002); System.Threading.Thread.Sleep(30); Mouse(0x0004); System.Threading.Thread.Sleep(80);
    }

    // Pixel (x, y) of the test pattern: R = x low byte, G = y low byte, B = high nibbles.
    public static int Encode(int x, int y) {
        return ((x & 0xFF) << 16) | ((y & 0xFF) << 8) | (((x >> 8) & 0xF) << 4) | ((y >> 8) & 0xF);
    }

    public static Bitmap Pattern(int w, int h) {
        Bitmap b = new Bitmap(w, h, PixelFormat.Format32bppRgb);
        BitmapData d = b.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.WriteOnly, PixelFormat.Format32bppRgb);
        int[] row = new int[w];
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) row[x] = Encode(x, y);
            Marshal.Copy(row, 0, d.Scan0 + y * d.Stride, w);
        }
        b.UnlockBits(d);
        return b;
    }

    // Counts sampled pixels of img that differ from the pattern at offset (ox, oy).
    public static int Mismatches(Bitmap img, int ox, int oy) {
        int bad = 0;
        for (int y = 0; y < img.Height; y += 7)
            for (int x = 0; x < img.Width; x += 5)
                if ((img.GetPixel(x, y).ToArgb() & 0xFFFFFF) != Encode(x + ox, y + oy)) bad++;
        int[] cx = { 0, img.Width - 1 }, cy = { 0, img.Height - 1 };
        foreach (int x in cx) foreach (int y in cy)
            if ((img.GetPixel(x, y).ToArgb() & 0xFFFFFF) != Encode(x + ox, y + oy)) bad++;
        return bad;
    }
}
'@
# Physical pixels, like PicoShot, so coordinates mean the same thing on both sides.
[Cap]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null

$VK_LWIN = 0x5B; $VK_LSHIFT = 0xA0; $VK_LCONTROL = 0xA2; $VK_S = 0x53; $VK_C = 0x43
$VK_RETURN = 0x0D; $VK_ESCAPE = 0x1B

$script:failures = 0
function Check([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { Write-Host "PASS $name $detail" } else { Write-Host "FAIL $name $detail"; $script:failures++ }
}
function WaitFor([scriptblock]$cond, [int]$ms) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $ms) { if (& $cond) { return $true }; [Windows.Forms.Application]::DoEvents(); Start-Sleep -Milliseconds 20 }
    return [bool](& $cond)
}
function CaptureProcs { @(Get-Process -Name PicoShot -ErrorAction SilentlyContinue) }

$daemon = Join-Path $BuildDir 'PicoShotd.exe'
if (-not (Test-Path $daemon)) { throw "Not found: $daemon" }
if ([Cap]::DaemonRunning()) { throw 'A PicoShot daemon is already running. Quit it first.' }
CaptureProcs | Stop-Process -Force

$dir = Join-Path $env:TEMP 'picoshot_capture'
Remove-Item -Recurse -Force $dir -ErrorAction SilentlyContinue
New-Item -ItemType Directory $dir | Out-Null
$ini = Join-Path $dir 'settings.ini'
$log = Join-Path $dir 'picoshot.log'
$out = Join-Path $dir 'out'
# PicoShot.exe reads settings.ini at every start, so no RELOAD is needed between captures.
function WriteIni([string]$saving = '', [string]$after = '', [string]$folder = $out, [string]$capture = 'remember_last_mode=false') {
    $text = "[general]`r`nstart_with_windows=false`r`nlog_level=debug`r`n[capture]`r`n$capture`r`n" +
            "[saving]`r`nfolder=$folder`r`n$saving`r`n[after_capture]`r`n$after`r`n"
    [IO.File]::WriteAllText($ini, $text, (New-Object System.Text.UTF8Encoding($false)))
}
WriteIni

# Test pattern window on the primary monitor.
$scr = [Windows.Forms.Screen]::PrimaryScreen.Bounds
$fx = $scr.X + 300; $fy = $scr.Y + 200; $fw = 700; $fh = 400
$form = New-Object Windows.Forms.Form
$form.FormBorderStyle = 'None'; $form.StartPosition = 'Manual'; $form.TopMost = $true; $form.ShowInTaskbar = $false
$form.Bounds = New-Object Drawing.Rectangle($fx, $fy, $fw, $fh)
$form.BackgroundImage = [Cap]::Pattern($fw, $fh)
$form.Show(); $form.Refresh(); [Windows.Forms.Application]::DoEvents()

$p = Start-Process $daemon -ArgumentList '--settings', "`"$ini`"" -PassThru
Check 'daemon started' (WaitFor { [Cap]::DaemonRunning() } 3000)

function Sentinel { [Windows.Forms.Clipboard]::SetText('picoshot-sentinel') }
function ClipPng {
    $o = [Windows.Forms.Clipboard]::GetDataObject()
    if (-not $o -or -not $o.GetDataPresent('PNG')) { return $null }
    return New-Object Drawing.Bitmap($o.GetData('PNG'))
}
function OutFiles { @(Get-ChildItem $out -File -ErrorAction SilentlyContinue) }

# Opens the overlay with the hotkey and returns whether it showed and took focus.
function OpenOverlay {
    $before = (CaptureProcs).Count
    [Cap]::Press($VK_LWIN, $VK_LSHIFT, $VK_S) | Out-Null
    $shown = WaitFor { [Cap]::OverlayVisible() } 3000
    Start-Sleep -Milliseconds 100
    return @{ shown = $shown; fg = ([Cap]::ForegroundClass() -eq 'PicoShotOverlay') }
}
function WaitClosed { WaitFor { (CaptureProcs).Count -eq 0 } 5000 }

# 1. Drag + Enter: copy and save (defaults on_confirm=copy,save, auto_save=true).
Sentinel
$o = OpenOverlay
Check 'hotkey shows the overlay' $o.shown
Check 'overlay has keyboard focus' $o.fg ("foreground=" + [Cap]::ForegroundClass())
$x1 = $fx + 50; $y1 = $fy + 40; $x2 = $fx + 449; $y2 = $fy + 339   # 400 x 300 inclusive
[Cap]::Drag($x1, $y1, $x2, $y2, $false)
[Cap]::Press($VK_RETURN) | Out-Null
Check 'Enter closes the capture' (WaitClosed)
$bmp = ClipPng
Check 'clipboard has PNG' ($null -ne $bmp)
if ($bmp) {
    Check 'clipboard PNG is 400x300' ($bmp.Width -eq 400 -and $bmp.Height -eq 300) "$($bmp.Width)x$($bmp.Height)"
    $bad = [Cap]::Mismatches($bmp, 50, 40)
    Check 'clipboard PNG pixels match the screen' ($bad -eq 0) "mismatches=$bad"
    $bmp.Dispose()
}
$dib = [Windows.Forms.Clipboard]::GetImage()
Check 'clipboard DIB is 400x300' ($dib -and $dib.Width -eq 400 -and $dib.Height -eq 300)
if ($dib) { $dib.Dispose() }
$files = OutFiles
Check 'one file saved' ($files.Count -eq 1) ($files | ForEach-Object Name)
if ($files.Count -ge 1) {
    Check 'default file name' ($files[0].Name -match '^PicoShot_\d{4}-\d{2}-\d{2}_\d{2}-\d{2}-\d{2}\.png$') $files[0].Name
    $img = New-Object Drawing.Bitmap($files[0].FullName)
    $bad = [Cap]::Mismatches($img, 50, 40)
    Check 'saved PNG is 400x300 and matches' ($img.Width -eq 400 -and $img.Height -eq 300 -and $bad -eq 0) "mismatches=$bad"
    $img.Dispose()
}

# 2. Esc cancels: nothing copied, nothing saved.
Sentinel
$n0 = (OutFiles).Count
$o = OpenOverlay
[Cap]::Drag($x1, $y1, $x2, $y2, $false)
[Cap]::Press($VK_ESCAPE) | Out-Null
Check 'Esc closes the capture' (WaitClosed)
Check 'Esc: clipboard unchanged' ([Windows.Forms.Clipboard]::GetText() -eq 'picoshot-sentinel')
Check 'Esc: nothing saved' ((OutFiles).Count -eq $n0)

# 3. Right-click with no selection cancels; with a selection it only clears it.
$o = OpenOverlay
[Cap]::Drag($x1, $y1, $x2, $y2, $false)
[Cap]::RightClick(); Start-Sleep -Milliseconds 200
Check 'right-click clears the selection, overlay stays' ((CaptureProcs).Count -eq 1 -and [Cap]::OverlayVisible())
[Cap]::RightClick()
Check 'second right-click cancels' (WaitClosed)

# 4. A click without a drag selects nothing: Enter does nothing, Esc still works.
$o = OpenOverlay
[Cap]::Drag($x1, $y1, $x1 + 1, $y1 + 1, $false)
[Cap]::Press($VK_RETURN) | Out-Null; Start-Sleep -Milliseconds 300
Check 'click without drag: Enter does nothing' ((CaptureProcs).Count -eq 1)
[Cap]::Press($VK_ESCAPE) | Out-Null
Check 'then Esc closes' (WaitClosed)

# 5. Ctrl+C with auto_save=false: copied, not saved. Reverse drag direction.
WriteIni "auto_save=false"
Sentinel
$n0 = (OutFiles).Count
$o = OpenOverlay
[Cap]::Drag($fx + 299, $fy + 199, $fx + 100, $fy + 100, $false)   # 200 x 100, dragged up-left
[Cap]::Press($VK_LCONTROL, $VK_C) | Out-Null
Check 'Ctrl+C closes the capture' (WaitClosed)
$bmp = ClipPng
Check 'Ctrl+C: 200x100 copied from the right place' ($bmp -and $bmp.Width -eq 200 -and $bmp.Height -eq 100 -and ([Cap]::Mismatches($bmp, 100, 100) -eq 0))
if ($bmp) { $bmp.Dispose() }
Check 'Ctrl+C with auto_save=false: nothing saved' ((OutFiles).Count -eq $n0)

# 6. JPG, {n} counter, date subfolder, on_confirm=save only.
WriteIni "format=jpg`r`njpeg_quality=80`r`nfilename_pattern=shot_{n}_{mode}_{monitor}`r`nsubfolder_by_date=true`r`nauto_save=false" "on_confirm=save"
Sentinel
for ($i = 0; $i -lt 2; $i++) {
    $o = OpenOverlay
    [Cap]::Drag($x1, $y1, $x1 + 63, $y1 + 31, $false)
    [Cap]::Press($VK_RETURN) | Out-Null
    $null = WaitClosed
}
$sub = Join-Path $out (Get-Date -Format 'yyyy-MM')
$jpgs = @(Get-ChildItem $sub -Filter *.jpg -ErrorAction SilentlyContinue | Sort-Object Name)
Check 'JPG saved twice with {n} = 1 and 2 in yyyy-MM' ($jpgs.Count -eq 2 -and $jpgs[0].Name -eq 'shot_1_region_1.jpg' -and $jpgs[1].Name -eq 'shot_2_region_1.jpg') ($jpgs | ForEach-Object Name)
if ($jpgs.Count -ge 1) { $j = New-Object Drawing.Bitmap($jpgs[0].FullName); Check 'JPG is 64x32' ($j.Width -eq 64 -and $j.Height -eq 32); $j.Dispose() }
Check 'on_confirm=save: clipboard unchanged' ([Windows.Forms.Clipboard]::GetText() -eq 'picoshot-sentinel')

# 7. Save folder that cannot be created: the daemon shows an error notification.
$blocker = Join-Path $dir 'afile'
Set-Content $blocker 'x'
WriteIni '' 'on_confirm=copy,save' "$blocker\sub"
$o = OpenOverlay
[Cap]::Drag($x1, $y1, $x1 + 20, $y1 + 20, $false)
[Cap]::Press($VK_RETURN) | Out-Null
$null = WaitClosed
# PicoShot.exe logs the error, then the daemon logs it again when it shows the notification.
$errLines = @(Get-Content $log | Where-Object { $_ -match 'Screenshot not saved: the folder .* could not be created' })
Check 'bad folder: error logged by PicoShot.exe and shown by the daemon' ($errLines.Count -eq 2) "lines=$($errLines.Count)"
$bmp = ClipPng
Check 'bad folder: still copied' ($bmp -and $bmp.Width -eq 21)
if ($bmp) { $bmp.Dispose() }

# 8. Cross-monitor drag, when there is a second monitor.
$second = [Windows.Forms.Screen]::AllScreens | Where-Object { -not $_.Primary } | Select-Object -First 1
if ($second) {
    WriteIni "auto_save=false"
    $b = $second.Bounds
    $ax = $scr.X + $scr.Width - 100; $ay = $scr.Y + 100
    $bx = $b.X + [Math]::Min(100, $b.Width - 1); $by = $b.Y + [Math]::Min(150, $b.Height - 1)
    $o = OpenOverlay
    [Cap]::Drag($ax, $ay, $bx, $by, $false)
    [Cap]::Press($VK_RETURN) | Out-Null
    $null = WaitClosed
    $bmp = ClipPng
    $ew = [Math]::Abs($bx - $ax) + 1; $eh = [Math]::Abs($by - $ay) + 1
    Check 'cross-monitor selection size' ($bmp -and $bmp.Width -eq $ew -and $bmp.Height -eq $eh) "expected ${ew}x$eh"
    if ($bmp) { $bmp.Dispose() }
}

# 9. Pixel accuracy on every monitor (mixed DPI included): the pattern window moves to each
# monitor, a 200 x 100 selection is copied, and the copy must match the pattern exactly.
WriteIni "auto_save=false"
$k = 0
foreach ($screen in [Windows.Forms.Screen]::AllScreens) {
    $k++
    $sb = $screen.Bounds
    $mx = $sb.X + 100; $my = $sb.Y + 100
    $form.Bounds = New-Object Drawing.Rectangle($mx, $my, 400, 300)
    $form.Refresh(); [Windows.Forms.Application]::DoEvents(); Start-Sleep -Milliseconds 200
    $placed = ($form.Bounds.X -eq $mx -and $form.Bounds.Y -eq $my -and $form.Bounds.Width -eq 400)
    $o = OpenOverlay
    [Cap]::Drag($mx + 20, $my + 20, $mx + 219, $my + 119, $false)
    [Cap]::Press($VK_LCONTROL, $VK_C) | Out-Null
    $null = WaitClosed
    $bmp = ClipPng
    $bad = if ($bmp) { [Cap]::Mismatches($bmp, 20, 20) } else { -1 }
    Check "screen $k ($($sb.Width)x$($sb.Height) at $($sb.X),$($sb.Y)): 200x100 matches" ($placed -and $bmp -and $bmp.Width -eq 200 -and $bmp.Height -eq 100 -and $bad -eq 0) "mismatches=$bad placed=$placed"
    if ($bmp) { $bmp.Dispose() }
}
$form.Bounds = New-Object Drawing.Rectangle($fx, $fy, $fw, $fh)
$form.Refresh(); [Windows.Forms.Application]::DoEvents()

# 10. Modes. Bar and dropdown positions come from the capture log.
function LastLog([string]$pattern) { @(Get-Content $log | Where-Object { $_ -match $pattern }) | Select-Object -Last 1 }
function BarCenter([string]$seg) {
    $line = LastLog 'modebar:'
    if ($line -notmatch "$seg (-?\d+),(-?\d+),(-?\d+),(-?\d+)") { throw "no $seg in: $line" }
    return @{ x = ([int]$Matches[1] + [int]$Matches[3]) / 2; y = ([int]$Matches[2] + [int]$Matches[4]) / 2 }
}
function MenuItem([int]$i) {
    $line = LastLog 'modemenu:'
    if ($line -notmatch 'left (-?\d+), right (-?\d+), first top (-?\d+), item height (\d+)') { throw "no menu in: $line" }
    return @{ x = ([int]$Matches[1] + [int]$Matches[2]) / 2; y = [int]$Matches[3] + [int]$Matches[4] * $i + [int]$Matches[4] / 2 }
}
function ClipSize { $b = ClipPng; if (-not $b) { return 'none' }; $r = "$($b.Width)x$($b.Height)"; $b.Dispose(); return $r }
# Every mode check starts from a text clipboard, so a capture that copies nothing reads as 'none'.
function OpenOverlay2 { Sentinel; OpenOverlay }
$primary = [Windows.Forms.Screen]::PrimaryScreen.Bounds
# Frame order: primary first, then left to right, then top to bottom.
$ordered = @([Windows.Forms.Screen]::AllScreens | Sort-Object @{ e = { -not $_.Primary } }, @{ e = { $_.Bounds.X } }, @{ e = { $_.Bounds.Y } })
$virt = [Windows.Forms.SystemInformation]::VirtualScreen

# 10a. W key, click the pattern window, Enter: exactly the window, named by {mode}.
WriteIni "auto_save=true`r`nfilename_pattern={mode}_{monitor}" '' $out 'remember_last_mode=false'
[Cap]::SetCursorPos($primary.X + 50, $primary.Y + 600) | Out-Null
$o = OpenOverlay2
[Cap]::Press(0x57) | Out-Null; Start-Sleep -Milliseconds 100
[Cap]::Click($fx + 200, $fy + 150)
[Cap]::Press($VK_RETURN) | Out-Null
$null = WaitClosed
$bmp = ClipPng
$bad = if ($bmp) { [Cap]::Mismatches($bmp, 0, 0) } else { -1 }
Check 'window mode: the pattern window, pixel-exact' ($bmp -and $bmp.Width -eq $fw -and $bmp.Height -eq $fh -and $bad -eq 0) "$(if ($bmp) { "$($bmp.Width)x$($bmp.Height)" }) mismatches=$bad"
if ($bmp) { $bmp.Dispose() }
Check 'window mode: file window_1.png' (Test-Path (Join-Path $out 'window_1.png'))
Check 'window mode: log says end window' ((LastLog 'modes:') -match 'end window')

# 10b. Window button on the bar, then Ctrl+C.
WriteIni "auto_save=false"
$o = OpenOverlay2
$c = BarCenter 'window'
[Cap]::Click($c.x, $c.y)
[Cap]::Click($fx + 10, $fy + 10)
[Cap]::Press($VK_LCONTROL, $VK_C) | Out-Null
$null = WaitClosed
Check 'Window button + click + Ctrl+C' ((ClipSize) -eq "${fw}x$fh") (ClipSize)

# 10c. A drag in Window mode selects a region and ends in Region mode.
$o = OpenOverlay2
[Cap]::Press(0x57) | Out-Null; Start-Sleep -Milliseconds 100
[Cap]::Drag($fx + 10, $fy + 10, $fx + 109, $fy + 59, $false)
[Cap]::Press($VK_RETURN) | Out-Null
$null = WaitClosed
Check 'drag in Window mode: 100x50 region' ((ClipSize) -eq '100x50' -and (LastLog 'modes:') -match 'start region, end region') (ClipSize)

# 10d. F key: the monitor under the cursor (the primary).
[Cap]::SetCursorPos($primary.X + 50, $primary.Y + 600) | Out-Null
$o = OpenOverlay2
[Cap]::Press(0x46) | Out-Null; Start-Sleep -Milliseconds 100
[Cap]::Press($VK_RETURN) | Out-Null
$null = WaitClosed
Check 'F key: current monitor' ((ClipSize) -eq "$($primary.Width)x$($primary.Height)") (ClipSize)

# 10e. fullscreen_default_target=all: the Fullscreen button takes every monitor.
WriteIni "auto_save=false" '' $out "remember_last_mode=false`r`nfullscreen_default_target=all"
$o = OpenOverlay2
$c = BarCenter 'fullscreen'
[Cap]::Click($c.x, $c.y)
[Cap]::Press($VK_RETURN) | Out-Null
$null = WaitClosed
Check 'Fullscreen button, target all: virtual screen' ((ClipSize) -eq "$($virt.Width)x$($virt.Height)") "$(ClipSize) expected $($virt.Width)x$($virt.Height)"

# 10f. Dropdown: every Monitor n item, then All monitors.
WriteIni "auto_save=false"
for ($n = 1; $n -le $ordered.Count; $n++) {
    [Cap]::SetCursorPos($primary.X + 50, $primary.Y + 600) | Out-Null
    $o = OpenOverlay2
    $c = BarCenter 'arrow'
    [Cap]::Click($c.x, $c.y)
    $it = MenuItem $n
    [Cap]::Click($it.x, $it.y)
    [Cap]::Press($VK_RETURN) | Out-Null
    $null = WaitClosed
    $e = $ordered[$n - 1].Bounds
    Check "dropdown Monitor ${n}: $($e.Width)x$($e.Height)" ((ClipSize) -eq "$($e.Width)x$($e.Height)") (ClipSize)
}
$o = OpenOverlay2
$c = BarCenter 'arrow'
[Cap]::Click($c.x, $c.y)
$it = MenuItem ($ordered.Count + 1)
[Cap]::Click($it.x, $it.y)
[Cap]::Press($VK_RETURN) | Out-Null
$null = WaitClosed
Check 'dropdown All monitors' ((ClipSize) -eq "$($virt.Width)x$($virt.Height)") (ClipSize)

# 10g. Esc with the dropdown open closes only the dropdown.
$o = OpenOverlay2
$c = BarCenter 'arrow'
[Cap]::Click($c.x, $c.y)
[Cap]::Press($VK_ESCAPE) | Out-Null; Start-Sleep -Milliseconds 300
Check 'Esc closes the dropdown, overlay stays' ((CaptureProcs).Count -eq 1)
[Cap]::Press($VK_ESCAPE) | Out-Null
Check 'second Esc cancels' (WaitClosed)

# 10h. remember_last_mode: the next capture starts in the mode the last one ended in.
WriteIni "auto_save=false" '' $out 'remember_last_mode=true'
$o = OpenOverlay2
[Cap]::Press(0x57) | Out-Null; Start-Sleep -Milliseconds 100
[Cap]::Press($VK_ESCAPE) | Out-Null
$null = WaitClosed
$o = OpenOverlay2
[Cap]::Press($VK_ESCAPE) | Out-Null
$null = WaitClosed
Check 'remember_last_mode: starts in window' ((LastLog 'modes:') -match 'start window')
Check 'state.ini holds last_mode=window' ((Get-Content (Join-Path $dir 'state.ini') -Raw) -match 'last_mode=window')
WriteIni "auto_save=false" '' $out "remember_last_mode=false`r`ndefault_mode=fullscreen"
$o = OpenOverlay2
[Cap]::Press($VK_ESCAPE) | Out-Null
$null = WaitClosed
Check 'default_mode=fullscreen without remember' ((LastLog 'modes:') -match 'start fullscreen')

# 11. Timed runs: hotkey to visible overlay, and peak memory at confirm.
WriteIni "auto_save=true"
[Cap]::SetCursorPos($primary.X + 50, $primary.Y + 600) | Out-Null
for ($i = 0; $i -lt $Runs; $i++) {
    $o = OpenOverlay
    [Cap]::Drag($x1, $y1, $x2, $y2, $false)
    [Cap]::Press($VK_RETURN) | Out-Null
    $null = WaitClosed
    Start-Sleep -Milliseconds 300
}

& $daemon --quit | Out-Null
$form.Close()
Check 'no PicoShot process left' ((CaptureProcs).Count -eq 0 -and $p.WaitForExit(3000))

Write-Host ''
Write-Host 'Timing and memory lines from the capture log:'
Get-Content $log | Where-Object { $_ -match 'timing:|exit:|monitor \d' } | ForEach-Object { Write-Host "  $_" }
Write-Host ''
if ($script:failures) { Write-Host "$script:failures FAILED"; exit 1 } else { Write-Host 'ALL PASSED' }

# Builds out\NeonToolsSetup.exe with Inno Setup from the staged folder -Dist, stamped with the suite version
# from version.h, plus out\SHA256SUMS.txt for the release. build.cmd builds the helper first and calls this.
param(
    [Parameter(Mandatory = $true)][string]$Dist,
    [string]$Helper,
    [string]$OutDir
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path   # $PSScriptRoot is empty in Windows PowerShell 5.1 param defaults
if (-not $Helper) { $Helper = Join-Path $here 'build\NeonToolsSetupHelper.exe' }
if (-not $OutDir) { $OutDir = Join-Path $here '..\out' }

$version = (Select-String -Path (Join-Path $here 'version.h') -Pattern 'NEONTOOLS_VERSION_STR "([^"]+)"').Matches[0].Groups[1].Value

# ISCC.exe: on PATH, or where the Inno Setup 6 installer put it (per user or for all users).
$iscc = (Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source
if (-not $iscc) {
    foreach ($key in 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1',
                     'HKLM:\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1',
                     'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1') {
        $loc = (Get-ItemProperty $key -ErrorAction SilentlyContinue).InstallLocation
        if ($loc -and (Test-Path (Join-Path $loc 'ISCC.exe'))) { $iscc = Join-Path $loc 'ISCC.exe'; break }
    }
}
if (-not $iscc) { throw 'ISCC.exe not found. Install Inno Setup 6.7 or newer (winget install JRSoftware.InnoSetup).' }

function Hash([string]$rel) {
    $f = Join-Path $Dist $rel
    if (Test-Path $f) { (Get-FileHash $f -Algorithm SHA256).Hash } else { '' }
}

$dist = (Resolve-Path $Dist).Path
$out = [IO.Path]::GetFullPath($OutDir)
& $iscc /Qp "/DAppVersion=$version" "/DSourceDir=$dist" "/DHelperExe=$((Resolve-Path $Helper).Path)" "/DOutputDir=$out" `
    "/DHookHash=$(Hash 'NeonStart\NeonHook.dll')" "/DTapHash=$(Hash 'NeonBar\TaskbarLiteTap.dll')" (Join-Path $here 'NeonTools.iss')
if ($LASTEXITCODE) { throw "ISCC failed with exit code $LASTEXITCODE" }

$setup = Join-Path $out 'NeonToolsSetup.exe'
$sha = (Get-FileHash $setup -Algorithm SHA256).Hash.ToLower()
Set-Content (Join-Path $out 'SHA256SUMS.txt') "$sha  NeonToolsSetup.exe" -Encoding ascii
Write-Host "NeonToolsSetup.exe $version, $((Get-Item $setup).Length) bytes"

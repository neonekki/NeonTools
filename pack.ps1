# Builds TaskbarLite and stages a release zip in dist\.
#
#   powershell -ExecutionPolicy Bypass -File pack.ps1 -Version 1.1.2
#
# The staged folder is self-contained on purpose: the VC++ runtime DLLs and the Windows App SDK
# runtime files sit next to the setup app, so it runs on a machine that has neither installed.

param(
    [Parameter(Mandatory = $true)]
    [string]$Version,

    # Skip the builds and package whatever is already in Setup\x64\Release.
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$out = Join-Path $root 'Setup\x64\Release'
$stage = Join-Path $root "dist\TaskbarLite-$Version"
$zip = Join-Path $root "dist\TaskbarLite-$Version.zip"

if (-not $SkipBuild) {
    & (Join-Path $root 'build.bat')
    if ($LASTEXITCODE -ne 0) { throw 'build.bat failed' }

    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found' }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'Visual Studio with the C++ toolset not found' }

    & (Join-Path $vs 'MSBuild\Current\Bin\MSBuild.exe') (Join-Path $root 'Setup\TaskbarLiteSetup.vcxproj') `
        -restore -p:Configuration=Release -p:Platform=x64 -v:m -nologo
    if ($LASTEXITCODE -ne 0) { throw 'the setup app build failed' }
}

if (-not (Test-Path $out)) { throw "build output not found: $out" }

# Keep the host and the TAP in step with the sources; the setup project only consumes them.
Copy-Item (Join-Path $root 'TaskbarLite.exe') $out -Force
Copy-Item (Join-Path $root 'TaskbarLiteTap.dll') $out -Force

if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage -Force | Out-Null

# Everything the app loads at run time: the setup app and its WinUI/Windows App SDK payload,
# the engine + TAP, and the VC++ runtime the setup app links against. The folders matter too -
# Microsoft.UI.Xaml\Assets holds the acrylic noise texture, and the language folders the mui files.
$skip = '.pdb', '.lib', '.exp', '.obj', '.ilk'
Get-ChildItem $out -File | Where-Object { $_.Extension -notin $skip } |
    Copy-Item -Destination $stage -Force
# The app itself is English-only, so keep the English WinUI strings and drop the other ~80
# language folders - the resource index falls back to en-us.
Get-ChildItem $out -Directory |
    Where-Object { $_.Name -notmatch '^[a-z]{2,3}(-[A-Za-z]{2,4})+$' -or $_.Name -ieq 'en-us' } |
    ForEach-Object { Copy-Item $_.FullName $stage -Recurse -Force }
Copy-Item (Join-Path $root 'README.md') $stage -Force
Copy-Item (Join-Path $root 'Enable startup.bat'), (Join-Path $root 'Disable startup.bat') $stage -Force

if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip -CompressionLevel Optimal

'{0} -> {1:N1} MB' -f $zip, ((Get-Item $zip).Length / 1MB)

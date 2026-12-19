# Builds the installer: PicoStart-Setup.exe, a self-extracting package made by Windows' own IExpress that runs
# "PicoStart.exe -install". Run build.cmd first. Output: PicoStart-Setup.exe beside the built files (CI passes its own -Out).
param([string]$Out = "$PSScriptRoot\..\..\build\bin\Release64")
$ErrorActionPreference = 'Stop'
$out = (Resolve-Path $Out).Path
$target = "$out\PicoStart-Setup.exe"
$sed = "$env:TEMP\PicoStart-Setup.sed"
@"
[Version]
Class=IEXPRESS
SEDVersion=3
[Options]
PackagePurpose=InstallApp
ShowInstallProgramWindow=1
HideExtractAnimation=1
UseLongFileName=1
InsideCompressed=0
CAB_FixedSize=0
CAB_ResvCodeSigning=0
RebootMode=N
InstallPrompt=Install PicoStart, a lightweight Start menu for Windows 11?
DisplayLicense=
FinishMessage=PicoStart is installed and running. Press the Windows key to open it. Its settings are under the PicoStart icon in the notification area.
TargetName=$target
FriendlyName=PicoStart Setup
AppLaunched=PicoStart.exe -install
PostInstallCmd=<None>
AdminQuietInstCmd=
UserQuietInstCmd=
SourceFiles=SourceFiles
[Strings]
FILE0="PicoStart.exe"
FILE1="PicoHook.dll"
[SourceFiles]
SourceFiles0=$out\
[SourceFiles0]
%FILE0%=
%FILE1%=
"@ | Set-Content -Encoding ascii $sed
Remove-Item $target -ErrorAction SilentlyContinue
# The 32-bit IExpress: the 64-bit one wrote nothing in testing. IExpress also writes nothing when the SED path is quoted.
# shortcut: an unquoted path breaks if %TEMP% has a space; use the 8.3 name if that comes up
$ix = "$env:SystemRoot\SysWOW64\iexpress.exe"
if (!(Test-Path $ix)) { $ix = "$env:SystemRoot\System32\iexpress.exe" }
Start-Process $ix -ArgumentList '/N', '/Q', $sed -Wait
if (!(Test-Path $target)) { throw "IExpress did not write $target" }
"Built $target"

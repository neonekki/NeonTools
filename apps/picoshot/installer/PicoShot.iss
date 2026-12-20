; PicoShot installer. Inno Setup 6.3 or newer.
;
;   iscc /DBuildDir=C:\b\picoshot installer\PicoShot.iss
;
; Output: installer\out\PicoShot-<version>-setup.exe. installer\build_installer.cmd does both
; the build and this step.
;
; Silent:     PicoShot-<version>-setup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART [/TASKS="!startup"]
; Uninstall:  "C:\Program Files\PicoShot\unins000.exe" /VERYSILENT [/REMOVEUSERDATA]

#ifndef BuildDir
  #define BuildDir "..\out"
#endif
#define DaemonExe BuildDir + "\PicoShotd.exe"
#if !FileExists(DaemonExe)
  #error PicoShotd.exe not found. Build first, or pass /DBuildDir=<build folder>.
#endif
#define AppVersion GetStringFileInfo(DaemonExe, "ProductVersion")

[Setup]
AppId={{3E47E952-E963-48A3-A6BF-8A3AE4B7900C}
AppName=PicoShot
AppVersion={#AppVersion}
AppVerName=PicoShot {#AppVersion}
AppPublisher=Synergy Tweaks
AppPublisherURL=https://github.com/Synergy-Tweaks/PicoShot
AppSupportURL=https://github.com/Synergy-Tweaks/PicoShot/issues
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\PicoShot
DefaultGroupName=PicoShot
DisableProgramGroupPage=yes
DisableDirPage=auto
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Windows 10 22H2 (build 19045) or newer.
MinVersion=10.0.19045
SetupIconFile=..\res\PicoShot.ico
UninstallDisplayIcon={app}\PicoShotd.exe
UninstallDisplayName=PicoShot
OutputDir=out
OutputBaseFilename=PicoShot-{#AppVersion}-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
; Files in use (a capture still open) are closed by Restart Manager; nothing is restarted
; by it, the [Code] below starts the daemon itself.
CloseApplications=yes
RestartApplications=no
; Neither setup nor PicoShot changes Explorer, so no restart or sign-out is needed.
RestartIfNeededByRun=no

[Tasks]
Name: startup; Description: "Start PicoShot when I sign in to Windows"; Flags: checkedonce

[Files]
Source: "{#BuildDir}\PicoShotd.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\PicoShot.exe"; DestDir: "{app}"; Flags: ignoreversion
; Reference copy; each user's settings.ini is created in %APPDATA%\PicoShot on first run.
Source: "..\res\settings.default.ini"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\PicoShot"; Filename: "{app}\PicoShotd.exe"; Comment: "Start PicoShot (Win+Shift+S)"
Name: "{autoprograms}\PicoShot settings guide"; Filename: "https://github.com/Synergy-Tweaks/PicoShot/blob/main/docs/SETTINGS.md"

[Registry]
; Detection key for Toolkit (docs/INTEGRATION.md section 1). 64-bit view.
Root: HKLM64; Subkey: "Software\Synergy\PicoShot"; Flags: uninsdeletekey
Root: HKLM64; Subkey: "Software\Synergy\PicoShot"; ValueType: string; ValueName: "InstallPath"; ValueData: "{app}"
Root: HKLM64; Subkey: "Software\Synergy\PicoShot"; ValueType: string; ValueName: "Version"; ValueData: "{#AppVersion}"
Root: HKLM64; Subkey: "Software\Synergy\PicoShot"; ValueType: dword; ValueName: "SchemaVersion"; ValueData: "1"
Root: HKLM64; Subkey: "Software\Synergy"; Flags: uninsdeletekeyifempty

[UninstallRun]
; Quits the running daemon and removes the HKCU Run value before the files go.
Filename: "{app}\PicoShotd.exe"; Parameters: "--uninstall"; Flags: runhidden waituntilterminated; RunOnceId: "PicoShotQuit"

[Code]
const
  QuitWaitMs = 5000;

function DaemonPath(): String;
begin
  Result := ExpandConstant('{app}\PicoShotd.exe');
end;

// Before files are replaced: ask a running daemon to exit (it waits up to 5 s).
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
begin
  Result := '';
  if FileExists(DaemonPath()) then
    Exec(DaemonPath(), '--quit', '', SW_HIDE, ewWaitUntilTerminated, Code);
end;

// After files are in place: write the start-with-Windows choice into the signed-in user's
// settings.ini, then start the daemon through Explorer so it never runs elevated.
procedure CurStepChanged(CurStep: TSetupStep);
var
  Code: Integer;
  Arg: String;
begin
  if CurStep <> ssPostInstall then Exit;
  if WizardIsTaskSelected('startup') then Arg := 'on' else Arg := 'off';
  if not ExecAsOriginalUser(DaemonPath(), '--startup ' + Arg, '', SW_HIDE, ewWaitUntilTerminated, Code)
     or (Code <> 0) then
    SuppressibleMsgBox('PicoShot could not save the "Start with Windows" choice to %APPDATA%\PicoShot\settings.ini. ' +
      'Change start_with_windows there, or from the tray menu, after setup.', mbError, MB_OK, IDOK);
  if not ExecAsOriginalUser(ExpandConstant('{win}\explorer.exe'), AddQuotes(DaemonPath()), '', SW_SHOWNORMAL,
                            ewNoWait, Code) then
    SuppressibleMsgBox('PicoShot was installed but could not be started. Start it from the Start menu.',
      mbError, MB_OK, IDOK);
end;

// User data: %APPDATA%\PicoShot (settings.ini, state.ini, picoshot.log). Saved screenshots
// are never removed. Kept unless the user agrees, or /REMOVEUSERDATA is passed.
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Dir: String;
  Remove: Boolean;
begin
  if CurUninstallStep <> usPostUninstall then Exit;
  Dir := ExpandConstant('{userappdata}\PicoShot');
  if not DirExists(Dir) then Exit;
  Remove := Pos('/REMOVEUSERDATA', Uppercase(GetCmdTail())) > 0;
  if not Remove and not UninstallSilent() then
    Remove := MsgBox('Also remove your PicoShot settings and log (' + Dir + ')?' + #13#10 +
                     'Saved screenshots are not removed.', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES;
  if Remove and not DelTree(Dir, True, True, True) then
    SuppressibleMsgBox('Some files in ' + Dir + ' could not be removed.', mbError, MB_OK, IDOK);
end;

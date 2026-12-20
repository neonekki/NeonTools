; Pico installer (Inno Setup 6.7 or newer). build.ps1 compiles it; run that, not ISCC by hand.
;
; Silent use, for a playbook or a script:
;   PicoSetup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART            all apps, start at sign-in
;   ... /COMPONENTS="picostart,picoshot"                                       only these apps (core is always in)
;   ... /TASKS="autostart,desktopicon"                                       options; "!autostart" leaves one out
;   ... /DIR="D:\Tools\Pico" /LOG="C:\Logs\Pico.log"
;   "C:\Program Files\Pico\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
; Exit codes are Inno Setup's: 0 done, 1 or 3 to 7 failed, 2 cancelled. A restart that is still needed (a DLL
; explorer holds) is HKLM\Software\Synergy-Tweaks\Pico RebootRequired=1; /NORESTART stops Setup from restarting.

; ---- values build.ps1 passes with /D; the defaults let the script compile on its own for a quick look ----
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\out\Pico"
#endif
#ifndef HelperExe
  #define HelperExe "build\PicoSetupHelper.exe"
#endif
#ifndef OutputDir
  #define OutputDir "..\out"
#endif
; SHA256 of the two DLLs explorer loads. An unchanged one is not touched, so an update needs no restart.
#ifndef HookHash
  #define HookHash ""
#endif
#ifndef TapHash
  #define TapHash ""
#endif

; ---- each app's own version, read from its exe ----
#define PicodVersion GetFileProductVersion(SourceDir + "\Pico.exe")
#define HubVersion GetFileProductVersion(SourceDir + "\Hub\Pico.exe")
#define StartVersion GetFileProductVersion(SourceDir + "\PicoStart\Pico.exe")
#define ShotVersion GetFileProductVersion(SourceDir + "\PicoShot\Pico.exe")
#define TaskbarVersion GetFileProductVersion(SourceDir + "\PicoBar\Pico.exe")
#define InfoKey "Software\Synergy-Tweaks\Pico"

[Setup]
; One fixed AppId: one Apps & Features entry, and every version updates the one before it in place.
AppId={{F119F1EA-6392-4459-BDC1-FF6D1B96ECCE}
AppName=Pico
AppVersion={#AppVersion}
AppVerName=Pico {#AppVersion}
AppPublisher=Synergy-Tweaks
AppCopyright=Copyright (c) 2026 neonekki
VersionInfoVersion={#AppVersion}
VersionInfoDescription=Pico Setup
VersionInfoProductName=Pico
DefaultDirName={autopf}\Pico
DisableProgramGroupPage=yes
UninstallDisplayName=Pico
UninstallDisplayIcon={app}\Pico.exe
; Program Files for every user; the apps themselves never run elevated.
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19041
; Restart Manager would offer to close explorer (it holds TaskbarLiteTap.dll); the helper's stop step closes
; only Pico, and a held DLL is moved aside instead (MoveAsideIfLocked).
CloseApplications=no
RestartApplications=no
WizardStyle=modern dynamic
SetupIconFile=..\apps\picoshot\res\PicoShot.ico
Compression=lzma2/ultra64
SolidCompression=yes
OutputDir={#OutputDir}
OutputBaseFilename=PicoSetup
SetupLogging=yes

[Types]
Name: "full"; Description: "All Pico apps"
Name: "custom"; Description: "Choose apps"; Flags: iscustom

; core: Picod (tray icon, hotkeys, starts the apps) and the Hub (settings). Each app below can be left out;
; the ones chosen start out on for every user (defaults.ini, read by Picod at a user's first run).
[Components]
Name: "core"; Description: "Pico: tray icon and the Pico Hub (settings)"; Types: full custom; Flags: fixed
Name: "picostart"; Description: "PicoStart: Start and search menu for the Win key and the Start button"; Types: full
Name: "picobar"; Description: "PicoBar: taskbar look (transparency, colors, size)"; Types: full
Name: "picoshot"; Description: "PicoShot: screenshots with Win+Shift+S or its own hotkey"; Types: full

[Tasks]
Name: "autostart"; Description: "Start Pico when anyone signs in"
Name: "desktopicon"; Description: "Pico Hub shortcut on the desktop"; Flags: unchecked

; ignoreversion: every build replaces the file; the helper stopped everything that ran from {app} first.
; uninsrestartdelete: a DLL explorer still holds at uninstall goes at the next restart.
[Files]
Source: "{#HelperExe}"; DestDir: "{app}"; Flags: ignoreversion; Components: core
Source: "{#HelperExe}"; Flags: dontcopy
Source: "{#SourceDir}\Pico.exe"; DestDir: "{app}"; Flags: ignoreversion; Components: core
Source: "{#SourceDir}\Hub\*"; DestDir: "{app}\Hub"; Flags: ignoreversion recursesubdirs createallsubdirs; Components: core
Source: "{#SourceDir}\PicoStart\Pico.exe"; DestDir: "{app}\PicoStart"; Flags: ignoreversion; Components: picostart
Source: "{#SourceDir}\PicoStart\PicoHook.dll"; DestDir: "{app}\PicoStart"; Flags: ignoreversion uninsrestartdelete; Components: picostart; \
  Check: Changed('PicoStart\PicoHook.dll', '{#HookHash}'); BeforeInstall: MoveAsideIfLocked('PicoStart\PicoHook.dll')
Source: "{#SourceDir}\PicoBar\Pico.exe"; DestDir: "{app}\PicoBar"; Flags: ignoreversion; Components: picobar
Source: "{#SourceDir}\PicoBar\TaskbarLiteTap.dll"; DestDir: "{app}\PicoBar"; Flags: ignoreversion uninsrestartdelete; Components: picobar; \
  Check: Changed('PicoBar\TaskbarLiteTap.dll', '{#TapHash}'); BeforeInstall: MoveAsideIfLocked('PicoBar\TaskbarLiteTap.dll')
Source: "{#SourceDir}\PicoShot\Pico.exe"; DestDir: "{app}\PicoShot"; Flags: ignoreversion; Components: picoshot

; An app left out of an update is removed; a DLL explorer holds stays until the next restart.
[InstallDelete]
Type: filesandordirs; Name: "{app}\PicoStart"; Components: not picostart
Type: filesandordirs; Name: "{app}\PicoBar"; Components: not picobar
Type: filesandordirs; Name: "{app}\PicoShot"; Components: not picoshot

; Same AppUserModelID as the Hub's window, so a pinned Hub matches its shortcut.
[Icons]
Name: "{commonprograms}\Pico Hub"; Filename: "{app}\Hub\Pico.exe"; WorkingDir: "{app}\Hub"; Comment: "Pico settings"; AppUserModelID: "Pico.Suite"
Name: "{commondesktop}\Pico Hub"; Filename: "{app}\Hub\Pico.exe"; WorkingDir: "{app}\Hub"; Comment: "Pico settings"; AppUserModelID: "Pico.Suite"; Tasks: desktopicon

; The apps chosen here, for Picod to turn on at each user's first run.
[INI]
Filename: "{app}\defaults.ini"; Section: "apps"; Key: "picostart"; String: "{code:OnOff|picostart}"
Filename: "{app}\defaults.ini"; Section: "apps"; Key: "picobar"; String: "{code:OnOff|picobar}"
Filename: "{app}\defaults.ini"; Section: "apps"; Key: "picoshot"; String: "{code:OnOff|picoshot}"

[Registry]
; Start Picod at every sign-in. Picod then skips its own per-user Run value (picod/startup.cpp).
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "Pico"; ValueData: """{app}\Pico.exe"""; Tasks: autostart; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "Pico"; Tasks: not autostart; Flags: deletevalue
; What is installed, for Toolkit and scripts. Versions are each app's own.
Root: HKLM; Subkey: "Software\Synergy-Tweaks"; Flags: uninsdeletekeyifempty
Root: HKLM; Subkey: "{#InfoKey}"; Flags: uninsdeletekey
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Version"; ValueData: "{#AppVersion}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "InstallDir"; ValueData: "{app}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Components"; ValueData: "{code:ComponentList}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Picod"; ValueData: "{#PicodVersion}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Hub"; ValueData: "{#HubVersion}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "PicoStart"; ValueData: "{#StartVersion}"; Components: picostart
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: none; ValueName: "PicoStart"; Components: not picostart; Flags: deletevalue
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "PicoBar"; ValueData: "{#TaskbarVersion}"; Components: picobar
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: none; ValueName: "PicoBar"; Components: not picobar; Flags: deletevalue
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "PicoShot"; ValueData: "{#ShotVersion}"; Components: picoshot
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: none; ValueName: "PicoShot"; Components: not picoshot; Flags: deletevalue

[Run]
; PicoStart blocks Windows' own Start and Search hosts from the next restart, so no user gets an admin prompt
; when PicoStart first starts. Only on a first PicoStart install that starts at sign-in, so a PC is never left
; with the stock menu blocked and nothing to replace it.
Filename: "{app}\PicoStart\Pico.exe"; Parameters: "-stock defer"; Flags: runhidden waituntilterminated; \
  Components: picostart; Tasks: autostart; Check: PicoStartIsNew; StatusMsg: "Setting up PicoStart..."
; The Hub, as the signed-in user (never elevated), from the last page of an interactive install.
Filename: "{app}\PicoSetupHelper.exe"; Parameters: "run-as-user ""{app}\Hub\Pico.exe"""; Flags: postinstall nowait runhidden skipifsilent; \
  Description: "Open Pico Hub"; Check: CanRunAsUser

[UninstallDelete]
; defaults.ini, the helper's log and any *.old DLLs moved aside by an update.
Type: filesandordirs; Name: "{app}"

[Code]
var
  Helper: String;            // PicoSetupHelper.exe in {tmp}
  PicodWasRunning: Boolean;   // started again after the install
  NewPicoStart: Boolean;      // PicoStart was not installed before this run
  RestartNeeded: Boolean;    // a file explorer holds goes at the next restart

function IsUpdate: Boolean;  // the Hub's update: /SILENT ... /update
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), '/update') = 0 then Result := True;
end;

// A playbook may run Setup as SYSTEM or TrustedInstaller: then nothing is started, Picod starts at sign-in.
function CanRunAsUser: Boolean;
begin
  Result := CompareText(GetUserNameString, 'SYSTEM') <> 0;
end;

function PicoStartIsNew: Boolean;
begin
  Result := NewPicoStart;
end;

function OnOff(Component: String): String;
begin
  if WizardIsComponentSelected(Component) then Result := '1' else Result := '0';
end;

function ComponentList(Param: String): String;
begin
  Result := 'core';
  if WizardIsComponentSelected('picostart') then Result := Result + ',picostart';
  if WizardIsComponentSelected('picobar') then Result := Result + ',picobar';
  if WizardIsComponentSelected('picoshot') then Result := Result + ',picoshot';
end;

function RunHelper(Params: String): Integer;
var
  Code: Integer;
begin
  if not Exec(Helper, Params, '', SW_HIDE, ewWaitUntilTerminated, Code) then Code := -1;
  Log(Format('helper %s: %d', [Params, Code]));
  Result := Code;
end;

// False when the file in {app} already has this content: an unchanged DLL in explorer stays where it is.
function Changed(Rel, Hash: String): Boolean;
var
  F: String;
begin
  F := ExpandConstant('{app}\' + Rel);
  Result := True;
  if (Hash <> '') and FileExists(F) then
    try
      Result := CompareText(GetSHA256OfFile(F), Hash) <> 0;
    except
      Result := True;
    end;
end;

// A DLL explorer holds cannot be replaced, but it can be renamed: the new one is written beside it and the
// old one is deleted at the next restart.
procedure MoveAsideIfLocked(Rel: String);
var
  F, Old: String;
begin
  F := ExpandConstant('{app}\' + Rel);
  if not FileExists(F) or DeleteFile(F) then Exit;
  Old := F + '.' + GetDateTimeString('yyyymmddhhnnss', #0, #0) + '.old';
  if RenameFile(F, Old) then begin
    RestartReplace(Old, '');
    Log('in use, moved aside: ' + F);
  end else
    Log('in use and could not be moved aside: ' + F);
  RestartNeeded := True;
end;

function InitializeSetup: Boolean;
var
  V: TWindowsVersion;
begin
  Result := True;
  GetWindowsVersionEx(V);
  if (V.Build < 22000) and not WizardSilent then
    Result := SuppressibleMsgBox('Windows 10 support is experimental: PicoStart and PicoBar are untested there.' + #13#10#13#10 +
      'Install anyway?', mbInformation, MB_OKCANCEL, IDOK) = IDOK;
end;

// Before any file is written: stop Pico, lift PicoStart's block when PicoStart is left out, and remove the
// 0.1.x layout (exes in the root, its own Uninstall.exe and Apps entry).
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  App: String;
begin
  Result := '';
  ExtractTemporaryFile('PicoSetupHelper.exe');
  Helper := ExpandConstant('{tmp}\PicoSetupHelper.exe');
  App := ExpandConstant('{app}');
  NewPicoStart := not FileExists(App + '\PicoStart\Pico.exe');
  PicodWasRunning := RunHelper('stop "' + App + '"') = 10;
  if not NewPicoStart and not WizardIsComponentSelected('picostart') then RunHelper('stock-on "' + App + '"');
  if RunHelper('prepare "' + App + '"') = 3010 then RestartNeeded := True;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  App: String;
begin
  if CurStep <> ssPostInstall then Exit;
  App := ExpandConstant('{app}');
  RegWriteDWordValue(HKLM, '{#InfoKey}', 'RebootRequired', Ord(RestartNeeded));
  if not CanRunAsUser then Exit;
  // Picod again after an update, or for the first time after an interactive install (it turns the chosen apps on).
  if PicodWasRunning or not WizardSilent then RunHelper('run-as-user "' + App + '\Pico.exe"');
  if IsUpdate then RunHelper('run-as-user "' + App + '\Hub\Pico.exe"');   // the Hub closed to update itself
end;

function NeedRestart: Boolean;
begin
  Result := RestartNeeded;
end;

// ---- uninstall ----

var
  UninstallRestart: Boolean;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  App, H, AppData: String;
  Code: Integer;
begin
  App := ExpandConstant('{app}');
  H := ExpandConstant('{tmp}\PicoSetupHelper.exe');
  if CurUninstallStep = usUninstall then begin
    FileCopy(App + '\PicoSetupHelper.exe', H, False);   // the copy in {app} is deleted with the rest
    Exec(H, 'stop "' + App + '"', '', SW_HIDE, ewWaitUntilTerminated, Code);
    Exec(H, 'stock-on "' + App + '"', '', SW_HIDE, ewWaitUntilTerminated, Code);   // Windows' Start menu works again
    RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'Pico');
    // Settings stay in a silent uninstall; otherwise the user decides.
    if not UninstallSilent and (MsgBox('Keep your Pico settings, in case you install it again?', mbConfirmation, MB_YESNO) = IDNO) then begin
      AppData := ExpandConstant('{userappdata}');
      DelTree(AppData + '\PicoStart', True, True, True);
      DelTree(AppData + '\PicoShot', True, True, True);
      DelTree(AppData + '\PicoBar', True, True, True);
    end;
  end else if CurUninstallStep = usPostUninstall then begin
    // What explorer still holds (TaskbarLiteTap.dll keeps the taskbar look until then) goes at the next restart.
    if Exec(H, 'deltree "' + App + '"', '', SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 3010) then UninstallRestart := True;
  end;
end;

function UninstallNeedRestart: Boolean;
begin
  Result := UninstallRestart;
end;

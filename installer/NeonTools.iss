; NeonTools installer (Inno Setup 6.7 or newer). build.ps1 compiles it; run that, not ISCC by hand.
;
; Silent use, for a playbook or a script:
;   NeonToolsSetup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART            all apps, start at sign-in
;   ... /COMPONENTS="neonstart,neonsnip"                                       only these apps (core is always in)
;   ... /TASKS="autostart,desktopicon"                                       options; "!autostart" leaves one out
;   ... /DIR="D:\Tools\NeonTools" /LOG="C:\Logs\NeonTools.log"
;   "C:\Program Files\NeonTools\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
; Exit codes are Inno Setup's: 0 done, 1 or 3 to 7 failed, 2 cancelled. A restart that is still needed (a DLL
; explorer holds) is HKLM\Software\NeonTools RebootRequired=1; /NORESTART stops Setup from restarting.

; ---- values build.ps1 passes with /D; the defaults let the script compile on its own for a quick look ----
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\out\NeonTools"
#endif
#ifndef HelperExe
  #define HelperExe "build\NeonToolsSetupHelper.exe"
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
#define NeondVersion GetFileProductVersion(SourceDir + "\NeonTools.exe")
#define HubVersion GetFileProductVersion(SourceDir + "\Hub\NeonTools.exe")
#define StartVersion GetFileProductVersion(SourceDir + "\NeonStart\NeonTools.exe")
#define ShotVersion GetFileProductVersion(SourceDir + "\NeonSnip\NeonTools.exe")
#define TaskbarVersion GetFileProductVersion(SourceDir + "\NeonBar\NeonTools.exe")
#define InfoKey "Software\NeonTools"

[Setup]
; One fixed AppId: one Apps & Features entry, and every version updates the one before it in place.
AppId={{132071C2-3540-4ED4-B884-6FC06DDB581A}
AppName=NeonTools
AppVersion={#AppVersion}
AppVerName=NeonTools {#AppVersion}
AppPublisher=neonekki
AppCopyright=Copyright (c) 2026 neonekki
VersionInfoVersion={#AppVersion}
VersionInfoDescription=NeonTools Setup
VersionInfoProductName=NeonTools
DefaultDirName={autopf}\NeonTools
DisableProgramGroupPage=yes
UninstallDisplayName=NeonTools
UninstallDisplayIcon={app}\NeonTools.exe
; Program Files for every user; the apps themselves never run elevated.
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19041
; Restart Manager would offer to close explorer (it holds TaskbarLiteTap.dll); the helper's stop step closes
; only NeonTools, and a held DLL is moved aside instead (MoveAsideIfLocked).
CloseApplications=no
RestartApplications=no
WizardStyle=modern dynamic
SetupIconFile=..\apps\neonsnip\res\NeonTools.ico
Compression=lzma2/ultra64
SolidCompression=yes
OutputDir={#OutputDir}
OutputBaseFilename=NeonToolsSetup
SetupLogging=yes

[Types]
Name: "full"; Description: "All NeonTools apps"
Name: "custom"; Description: "Choose apps"; Flags: iscustom

; core: Neond (tray icon, hotkeys, starts the apps) and the Hub (settings). Each app below can be left out;
; the ones chosen start out on for every user (defaults.ini, read by Neond at a user's first run).
[Components]
Name: "core"; Description: "NeonTools: tray icon and the NeonTools Hub (settings)"; Types: full custom; Flags: fixed
Name: "neonstart"; Description: "NeonStart: Start and search menu for the Win key and the Start button"; Types: full
Name: "neonbar"; Description: "NeonBar: taskbar look (transparency, colors, size)"; Types: full
Name: "neonsnip"; Description: "NeonSnip: screenshots with Win+Shift+S or its own hotkey"; Types: full

[Tasks]
Name: "autostart"; Description: "Start NeonTools when anyone signs in"
Name: "desktopicon"; Description: "NeonTools Hub shortcut on the desktop"; Flags: unchecked

; ignoreversion: every build replaces the file; the helper stopped everything that ran from {app} first.
; uninsrestartdelete: a DLL explorer still holds at uninstall goes at the next restart.
[Files]
Source: "{#HelperExe}"; DestDir: "{app}"; Flags: ignoreversion; Components: core
Source: "{#HelperExe}"; Flags: dontcopy
Source: "{#SourceDir}\NeonTools.exe"; DestDir: "{app}"; Flags: ignoreversion; Components: core
Source: "{#SourceDir}\Hub\*"; DestDir: "{app}\Hub"; Flags: ignoreversion recursesubdirs createallsubdirs; Components: core
Source: "{#SourceDir}\NeonStart\NeonTools.exe"; DestDir: "{app}\NeonStart"; Flags: ignoreversion; Components: neonstart
Source: "{#SourceDir}\NeonStart\NeonHook.dll"; DestDir: "{app}\NeonStart"; Flags: ignoreversion uninsrestartdelete; Components: neonstart; \
  Check: Changed('NeonStart\NeonHook.dll', '{#HookHash}'); BeforeInstall: MoveAsideIfLocked('NeonStart\NeonHook.dll')
Source: "{#SourceDir}\NeonBar\NeonTools.exe"; DestDir: "{app}\NeonBar"; Flags: ignoreversion; Components: neonbar
Source: "{#SourceDir}\NeonBar\TaskbarLiteTap.dll"; DestDir: "{app}\NeonBar"; Flags: ignoreversion uninsrestartdelete; Components: neonbar; \
  Check: Changed('NeonBar\TaskbarLiteTap.dll', '{#TapHash}'); BeforeInstall: MoveAsideIfLocked('NeonBar\TaskbarLiteTap.dll')
Source: "{#SourceDir}\NeonSnip\NeonTools.exe"; DestDir: "{app}\NeonSnip"; Flags: ignoreversion; Components: neonsnip

; An app left out of an update is removed; a DLL explorer holds stays until the next restart.
[InstallDelete]
Type: filesandordirs; Name: "{app}\NeonStart"; Components: not neonstart
Type: filesandordirs; Name: "{app}\NeonBar"; Components: not neonbar
Type: filesandordirs; Name: "{app}\NeonSnip"; Components: not neonsnip

; Same AppUserModelID as the Hub's window, so a pinned Hub matches its shortcut.
[Icons]
Name: "{commonprograms}\NeonTools Hub"; Filename: "{app}\Hub\NeonTools.exe"; WorkingDir: "{app}\Hub"; Comment: "NeonTools settings"; AppUserModelID: "NeonTools.Suite"
Name: "{commondesktop}\NeonTools Hub"; Filename: "{app}\Hub\NeonTools.exe"; WorkingDir: "{app}\Hub"; Comment: "NeonTools settings"; AppUserModelID: "NeonTools.Suite"; Tasks: desktopicon

; The apps chosen here, for Neond to turn on at each user's first run.
[INI]
Filename: "{app}\defaults.ini"; Section: "apps"; Key: "neonstart"; String: "{code:OnOff|neonstart}"
Filename: "{app}\defaults.ini"; Section: "apps"; Key: "neonbar"; String: "{code:OnOff|neonbar}"
Filename: "{app}\defaults.ini"; Section: "apps"; Key: "neonsnip"; String: "{code:OnOff|neonsnip}"

[Registry]
; Start Neond at every sign-in. Neond then skips its own per-user Run value (neond/startup.cpp).
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "NeonTools"; ValueData: """{app}\NeonTools.exe"""; Tasks: autostart; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "NeonTools"; Tasks: not autostart; Flags: deletevalue
; What is installed, for Toolkit and scripts. Versions are each app's own.
Root: HKLM; Subkey: "{#InfoKey}"; Flags: uninsdeletekey
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Version"; ValueData: "{#AppVersion}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "InstallDir"; ValueData: "{app}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Components"; ValueData: "{code:ComponentList}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Neond"; ValueData: "{#NeondVersion}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Hub"; ValueData: "{#HubVersion}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "NeonStart"; ValueData: "{#StartVersion}"; Components: neonstart
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: none; ValueName: "NeonStart"; Components: not neonstart; Flags: deletevalue
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "NeonBar"; ValueData: "{#TaskbarVersion}"; Components: neonbar
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: none; ValueName: "NeonBar"; Components: not neonbar; Flags: deletevalue
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "NeonSnip"; ValueData: "{#ShotVersion}"; Components: neonsnip
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: none; ValueName: "NeonSnip"; Components: not neonsnip; Flags: deletevalue

[Run]
; NeonStart blocks Windows' own Start and Search hosts from the next restart, so no user gets an admin prompt
; when NeonStart first starts. Only on a first NeonStart install that starts at sign-in, so a PC is never left
; with the stock menu blocked and nothing to replace it.
Filename: "{app}\NeonStart\NeonTools.exe"; Parameters: "-stock defer"; Flags: runhidden waituntilterminated; \
  Components: neonstart; Tasks: autostart; Check: NeonStartIsNew; StatusMsg: "Setting up NeonStart..."
; The Hub, as the signed-in user (never elevated), from the last page of an interactive install.
Filename: "{app}\NeonToolsSetupHelper.exe"; Parameters: "run-as-user ""{app}\Hub\NeonTools.exe"""; Flags: postinstall nowait runhidden skipifsilent; \
  Description: "Open NeonTools Hub"; Check: CanRunAsUser

[UninstallDelete]
; defaults.ini, the helper's log and any *.old DLLs moved aside by an update.
Type: filesandordirs; Name: "{app}"

[Code]
var
  Helper: String;            // NeonToolsSetupHelper.exe in {tmp}
  NeondWasRunning: Boolean;   // started again after the install
  NewNeonStart: Boolean;      // NeonStart was not installed before this run
  RestartNeeded: Boolean;    // a file explorer holds goes at the next restart

function IsUpdate: Boolean;  // the Hub's update: /SILENT ... /update
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), '/update') = 0 then Result := True;
end;

// A playbook may run Setup as SYSTEM or TrustedInstaller: then nothing is started, Neond starts at sign-in.
function CanRunAsUser: Boolean;
begin
  Result := CompareText(GetUserNameString, 'SYSTEM') <> 0;
end;

function NeonStartIsNew: Boolean;
begin
  Result := NewNeonStart;
end;

function OnOff(Component: String): String;
begin
  if WizardIsComponentSelected(Component) then Result := '1' else Result := '0';
end;

function ComponentList(Param: String): String;
begin
  Result := 'core';
  if WizardIsComponentSelected('neonstart') then Result := Result + ',neonstart';
  if WizardIsComponentSelected('neonbar') then Result := Result + ',neonbar';
  if WizardIsComponentSelected('neonsnip') then Result := Result + ',neonsnip';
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
    Result := SuppressibleMsgBox('Windows 10 support is experimental: NeonStart and NeonBar are untested there.' + #13#10#13#10 +
      'Install anyway?', mbInformation, MB_OKCANCEL, IDOK) = IDOK;
end;

// Before any file is written: stop NeonTools, and lift NeonStart's block when NeonStart is left out.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  App: String;
begin
  Result := '';
  ExtractTemporaryFile('NeonToolsSetupHelper.exe');
  Helper := ExpandConstant('{tmp}\NeonToolsSetupHelper.exe');
  App := ExpandConstant('{app}');
  NewNeonStart := not FileExists(App + '\NeonStart\NeonTools.exe');
  NeondWasRunning := RunHelper('stop "' + App + '"') = 10;
  if not NewNeonStart and not WizardIsComponentSelected('neonstart') then RunHelper('stock-on "' + App + '"');
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  App: String;
begin
  if CurStep <> ssPostInstall then Exit;
  App := ExpandConstant('{app}');
  RegWriteDWordValue(HKLM, '{#InfoKey}', 'RebootRequired', Ord(RestartNeeded));
  if not CanRunAsUser then Exit;
  // Neond again after an update, or for the first time after an interactive install (it turns the chosen apps on).
  if NeondWasRunning or not WizardSilent then RunHelper('run-as-user "' + App + '\NeonTools.exe"');
  if IsUpdate then RunHelper('run-as-user "' + App + '\Hub\NeonTools.exe"');   // the Hub closed to update itself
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
  H := ExpandConstant('{tmp}\NeonToolsSetupHelper.exe');
  if CurUninstallStep = usUninstall then begin
    FileCopy(App + '\NeonToolsSetupHelper.exe', H, False);   // the copy in {app} is deleted with the rest
    Exec(H, 'stop "' + App + '"', '', SW_HIDE, ewWaitUntilTerminated, Code);
    Exec(H, 'stock-on "' + App + '"', '', SW_HIDE, ewWaitUntilTerminated, Code);   // Windows' Start menu works again
    RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'NeonTools');
    // Settings stay in a silent uninstall; otherwise the user decides.
    if not UninstallSilent and (MsgBox('Keep your NeonTools settings, in case you install it again?', mbConfirmation, MB_YESNO) = IDNO) then begin
      AppData := ExpandConstant('{userappdata}');
      DelTree(AppData + '\NeonStart', True, True, True);
      DelTree(AppData + '\NeonSnip', True, True, True);
      DelTree(AppData + '\NeonBar', True, True, True);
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

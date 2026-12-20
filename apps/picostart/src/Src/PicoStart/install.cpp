// Per-user install and uninstall: no admin rights, nothing outside the user's profile and HKCU (the one admin prompt blocks the
// stock Start host, see Stock). `PicoStart.exe -install` closes any running PicoStart and unhooks it from explorer, copies
// PicoStart.exe and PicoHook.dll to %LOCALAPPDATA%\Programs\PicoStart, starts it with the sign-in Run key, lists it in
// Settings > Apps and then asks for a restart: explorer keeps an old PicoHook.dll until it restarts, and PicoStart starts fresh
// at sign-in. `-uninstall` reverses that. Every step is logged (picolog.h).
#include "picostart.h"
#include <shlobj.h>
#include <tlhelp32.h>

constexpr wchar_t kRun[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kUninstall[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PicoStart";
constexpr wchar_t const* kFiles[] = {L"PicoStart.exe", L"PicoHook.dll"};

static std::wstring KnownFolder(KNOWNFOLDERID const& id) {
  PWSTR p = nullptr;
  std::wstring out;
  if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) out = p;
  CoTaskMemFree(p);
  return out;
}
static std::wstring InstallDir() {  // empty if Windows cannot say where per-user programs go
  const std::wstring base = KnownFolder(FOLDERID_UserProgramFiles);
  return base.empty() ? base : base + L"\\PicoStart";
}
std::wstring ExeDir() {
  wchar_t path[MAX_PATH];
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  *wcsrchr(path, L'\\') = 0;
  return path;
}
static void SetString(HKEY key, wchar_t const* name, std::wstring const& value) {
  RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<BYTE const*>(value.c_str()), DWORD((value.size() + 1) * sizeof(wchar_t)));
}
static void CloseRunning() {  // asks the running menu to exit and waits up to 3 s
  HWND menu = FindWindowW(L"PicoStart.Menu", nullptr);
  if (!menu) return;
  DWORD pid = 0;
  GetWindowThreadProcessId(menu, &pid);
  HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
  PostMessageW(menu, WM_CLOSE, 0, 0);
  const DWORD wait = process ? WaitForSingleObject(process, 3000) : WAIT_FAILED;
  LOG(L"asked PicoStart (pid %lu) to close: %s", pid, wait == WAIT_OBJECT_0 ? L"closed" : L"still running");
  if (process) CloseHandle(process);
}
// Any other PicoStart.exe still running: hung, hidden, or an older build that ignored WM_CLOSE. Its files must be free.
static void KillOthers() {
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  PROCESSENTRY32W pe{sizeof pe};
  for (BOOL more = Process32FirstW(snap, &pe); more; more = Process32NextW(snap, &pe)) {
    if (_wcsicmp(pe.szExeFile, L"PicoStart.exe") || pe.th32ProcessID == GetCurrentProcessId()) continue;
    HANDLE p = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
    const bool ok = p && TerminateProcess(p, 0) && WaitForSingleObject(p, 3000) == WAIT_OBJECT_0;
    LOG(L"stopped PicoStart.exe pid %lu: %s", pe.th32ProcessID, ok ? L"yes" : L"no");
    if (p) CloseHandle(p);
  }
  CloseHandle(snap);
}
// Waits up to `ms` for explorer to unload PicoHook.dll (it leaves 1 s after the unhook message). Logs what is still loaded.
static bool HookGone(DWORD ms) {
  HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
  DWORD pid = 0;
  if (!tray || !GetWindowThreadProcessId(tray, &pid)) return true;
  for (ULONGLONG end = GetTickCount64() + ms;; Sleep(100)) {
    std::wstring loaded;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
    MODULEENTRY32W me{sizeof me};
    for (BOOL more = snap != INVALID_HANDLE_VALUE && Module32FirstW(snap, &me); more; more = Module32NextW(snap, &me))
      if (!_wcsicmp(me.szModule, L"PicoHook.dll") || !_wcsicmp(me.szModule, L"StartMenuDLL.dll")) loaded += std::wstring(L" ") + me.szExePath;
    if (snap != INVALID_HANDLE_VALUE) CloseHandle(snap);
    if (loaded.empty()) return LOG(L"explorer (pid %lu) has no PicoStart hook loaded", pid), true;
    if (GetTickCount64() > end) return LOG(L"explorer (pid %lu) still has:%s", pid, loaded.c_str()), false;
  }
}
static bool Ask(wchar_t const* text) { return MessageBoxW(nullptr, text, L"PicoStart", MB_YESNO | MB_ICONQUESTION) == IDYES; }
// Older PicoStart builds hooked explorer with Open-Shell's StartMenuDLL.dll (its exit request: MSG_EXIT, 8). Left in explorer
// after an upgrade, it ate Start clicks and toggled the menu a second time, closing it again.
void UnhookOld() {
  if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr)) PostMessageW(tray, RegisterWindowMessageW(L"OpenShellMenu.StartMenuMsg"), 8, 0);
}
void Unhook() {
  if (HWND prog = GetShellWindow()) PostMessageW(prog, RegisterWindowMessageW(L"PicoStart.Unhook"), 0, 0);  // PicoHook.dll
  UnhookOld();
}

void CleanOld(std::wstring const& dir) {
  WIN32_FIND_DATAW fd;
  if (HANDLE h = FindFirstFileW((dir + L"\\*.old").c_str(), &fd); h != INVALID_HANDLE_VALUE) {
    do {
      const BOOL ok = DeleteFileW((dir + L"\\" + fd.cFileName).c_str());  // fails while explorer still has it loaded
      LOG(L"delete %s: %s", fd.cFileName, ok ? L"done" : L"still in use");
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
}

// Explorer keeps an old PicoHook.dll loaded until it unhooks or restarts. A loaded file cannot be overwritten, but it can be
// renamed: the old one moves aside as *.old and is deleted after the restart (CleanOld at PicoStart's start).
static bool Replace(std::wstring const& from, std::wstring const& to) {
  if (CopyFileW(from.c_str(), to.c_str(), FALSE)) return LOG(L"copied %s", to.c_str()), true;
  LOG(L"%s is in use (error %lu): moving it aside", to.c_str(), GetLastError());
  const std::wstring old = to + L"." + std::to_wstring(GetTickCount64()) + L".old";
  const bool ok = MoveFileExW(to.c_str(), old.c_str(), 0) && CopyFileW(from.c_str(), to.c_str(), FALSE);
  LOG(L"copied %s after moving the old one aside: %s (error %lu)", to.c_str(), ok ? L"yes" : L"no", ok ? 0 : GetLastError());
  return ok;
}

static bool Reboot() {
  HANDLE token;
  if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
    TOKEN_PRIVILEGES tp{1};
    LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid);
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
    CloseHandle(token);
  }
  const bool ok = ExitWindowsEx(EWX_REBOOT, SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_MINOR_INSTALLATION | SHTDN_REASON_FLAG_PLANNED);
  LOG(L"restart: %s (error %lu)", ok ? L"started" : L"failed", ok ? 0 : GetLastError());
  return ok;
}

int Install() {
  const std::wstring from = ExeDir(), to = InstallDir();
  LOG(L"install %s from %s to %s", PICOSTART_VERSION, from.c_str(), to.c_str());
  if (to.empty()) return 1;
  // Stop the old version completely: its hook leaves explorer, then its process ends.
  Unhook();
  CloseRunning();
  KillOthers();
  HookGone(5000);  // only logged: the restart below drops whatever explorer still holds
  SHCreateDirectoryExW(nullptr, to.c_str(), nullptr);
  CleanOld(to);
  DeleteFileW((to + L"\\StartMenuDLL.dll").c_str());  // the Open-Shell hook of builds before 0.2
  if (_wcsicmp(from.c_str(), to.c_str()))
    for (auto f : kFiles)
      if (!Replace(from + L"\\" + f, to + L"\\" + f)) {
        MessageBoxW(nullptr, (std::wstring(L"Could not copy ") + f + L" into " + to + L". Restart your PC, then run Setup again.").c_str(),
                    L"PicoStart", MB_ICONERROR);
        return 1;
      }
  const std::wstring exe = to + L"\\PicoStart.exe";
  HKEY key;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, kRun, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
    SetString(key, L"PicoStart", L"\"" + exe + L"\"");  // hooks explorer only while the tray's Enabled is on
    RegCloseKey(key);
  }
  if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstall, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
    SetString(key, L"DisplayName", L"PicoStart");
    SetString(key, L"DisplayVersion", PICOSTART_VERSION);
    SetString(key, L"DisplayIcon", exe);
    SetString(key, L"InstallLocation", to);
    SetString(key, L"UninstallString", L"\"" + exe + L"\" -uninstall");
    const DWORD one = 1;
    RegSetValueExW(key, L"NoModify", 0, REG_DWORD, reinterpret_cast<BYTE const*>(&one), sizeof one);
    RegSetValueExW(key, L"NoRepair", 0, REG_DWORD, reinterpret_cast<BYTE const*>(&one), sizeof one);
    RegCloseKey(key);
  }
  // Enabled: on after every install, also over settings that had it off. The stock hosts are blocked now, but keep running
  // until the restart, so Windows' own menu still works until then.
  Settings s = LoadSettings();
  s.enabled = true;
  SaveSettings(s);
  const bool blocked = StockBlocked() || RunElevated(L"-stock defer");
  LOG(L"installed; enabled 1, stock blocked %d", blocked);
  if (!blocked)
    MessageBoxW(nullptr,
                L"PicoStart is on, but Windows' Start menu and search hosts are still running: turning them off needs administrator "
                L"rights. PicoStart asks again when it starts.",
                L"PicoStart", MB_ICONWARNING);
  if (MessageBoxW(nullptr,
                  L"PicoStart is installed. Restart your PC to finish: Windows keeps the old version loaded until it restarts, and PicoStart "
                  L"starts when you sign in.\n\nSave your work, then click OK to restart now. Until you restart, the Start menu may not work.",
                  L"PicoStart", MB_OKCANCEL | MB_ICONINFORMATION) == IDOK)
    Reboot();
  else
    LOG(L"restart postponed");
  return 0;
}

int Uninstall() {
  if (!Ask(L"Remove PicoStart and turn the Windows Start menu back on?")) return 1;
  LOG(L"uninstall %s", PICOSTART_VERSION);
  Unhook();
  CloseRunning();
  RunElevated(L"-stock on");  // unblock Windows' own Start and Search hosts; a refused prompt leaves them blocked
  RegDeleteKeyValueW(HKEY_CURRENT_USER, kRun, L"PicoStart");
  RegDeleteTreeW(HKEY_CURRENT_USER, kUninstall);
  const std::wstring data = KnownFolder(FOLDERID_RoamingAppData) + L"\\PicoStart", old = KnownFolder(FOLDERID_LocalAppData) + L"\\PicoStart";
  if (!Ask(L"Keep your PicoStart settings and pins, in case you install it again?")) {
    for (auto f : {L"settings.ini", L"settings.ini.bak", L"state.json", L"state.json.bak"}) DeleteFileW((data + L"\\" + f).c_str());
    RemoveDirectoryW(data.c_str());
    DeleteFileW((old + L"\\settings.json").c_str());  // from 0.7 and older
    DeleteFileW((old + L"\\settings.json.bak").c_str());
    RemoveDirectoryW(old.c_str());
  }
  // This exe cannot delete itself: a hidden cmd removes the folder after this process exits.
  const std::wstring dir = InstallDir();
  if (dir.empty()) return 0;
  const std::wstring cmd = L"/c ping -n 3 127.0.0.1 >nul & rmdir /s /q \"" + dir + L"\"";
  wchar_t system[MAX_PATH];
  GetSystemDirectoryW(system, MAX_PATH);
  ShellExecuteW(nullptr, nullptr, (std::wstring(system) + L"\\cmd.exe").c_str(), cmd.c_str(), system, SW_HIDE);
  return 0;
}
// ---- the stock Start menu and search hosts

// Image File Execution Options with a "Debugger" that does not exist: Windows cannot start the host.
// Reversible, touches no system file, and the marker value lets "on" remove only what PicoStart set.
constexpr wchar_t kIfeo[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\";
constexpr wchar_t kBlocked[] = L"PicoStart.blocked";
constexpr wchar_t const* kHosts[] = {L"StartMenuExperienceHost.exe", L"SearchHost.exe"};

int Stock(bool on, bool kill) {
  int failed = 0;
  for (auto exe : kHosts) {
    const std::wstring key = std::wstring(kIfeo) + exe;
    if (on) {
      wchar_t value[64]{};
      DWORD size = sizeof value;
      if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Debugger", RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS &&
          !wcscmp(value, kBlocked))
        failed += RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Debugger") != ERROR_SUCCESS;
      continue;
    }
    HKEY k;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) {
      ++failed;
      continue;
    }
    SetString(k, L"Debugger", kBlocked);
    RegCloseKey(k);
  }
  LOG(L"stock hosts %s: %d failed", on ? L"restored" : kill ? L"blocked and stopped" : L"blocked from the next restart", failed);
  if (!on && kill) {  // stop the copies already running; Windows cannot restart them now
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe{sizeof pe};
    for (BOOL more = Process32FirstW(snap, &pe); more; more = Process32NextW(snap, &pe))
      for (auto exe : kHosts)
        if (!_wcsicmp(pe.szExeFile, exe))
          if (HANDLE p = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID)) TerminateProcess(p, 0), CloseHandle(p);
    CloseHandle(snap);
  }
  return failed;
}

bool StockBlocked() {
  wchar_t value[64]{};
  DWORD size = sizeof value;
  return RegGetValueW(HKEY_LOCAL_MACHINE, (std::wstring(kIfeo) + kHosts[0]).c_str(), L"Debugger", RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS &&
         !wcscmp(value, kBlocked);
}

bool RunElevated(wchar_t const* args) {
  wchar_t exe[MAX_PATH];
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  SHELLEXECUTEINFOW sei{sizeof sei, SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC};
  sei.lpVerb = L"runas";
  sei.lpFile = exe;
  sei.lpParameters = args;
  sei.nShow = SW_HIDE;
  if (!ShellExecuteExW(&sei) || !sei.hProcess) return LOG(L"elevated %s: refused or failed (error %lu)", args, GetLastError()), false;  // the user said no to the prompt
  WaitForSingleObject(sei.hProcess, 15000);
  DWORD code = 1;
  GetExitCodeProcess(sei.hProcess, &code);
  CloseHandle(sei.hProcess);
  LOG(L"elevated %s: exit code %lu", args, code);
  return code == 0;
}

bool StockMenuPresent() {
  wchar_t path[MAX_PATH];
  GetWindowsDirectoryW(path, MAX_PATH);
  return GetFileAttributesW((std::wstring(path) + L"\\SystemApps\\Microsoft.Windows.StartMenuExperienceHost_cw5n1h2txyewy\\StartMenuExperienceHost.exe").c_str()) !=
         INVALID_FILE_ATTRIBUTES;
}

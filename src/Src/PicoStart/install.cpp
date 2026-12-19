// Per-user install and uninstall: no admin rights, nothing outside the user's profile and HKCU.
// `PicoStart.exe -install` copies PicoStart.exe and PicoHook.dll to %LOCALAPPDATA%\Programs\PicoStart,
// starts it with the sign-in Run key and lists it in Settings > Apps. `-uninstall` reverses that.
#include "picostart.h"
#include <shlobj.h>
#include <tlhelp32.h>

constexpr wchar_t kRun[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kUninstall[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PicoStart";
constexpr wchar_t kVersion[] = L"0.3.1";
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
static std::wstring ExeDir() {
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
  if (process) {
    WaitForSingleObject(process, 3000);
    CloseHandle(process);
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

// Explorer keeps an old PicoHook.dll loaded until it unhooks or restarts. A loaded file cannot be overwritten, but it can be
// renamed: the old one moves aside as *.old and is deleted by a later install once Explorer has let go of it.
static bool Replace(std::wstring const& from, std::wstring const& to) {
  if (CopyFileW(from.c_str(), to.c_str(), FALSE)) return true;
  const std::wstring old = to + L"." + std::to_wstring(GetTickCount64()) + L".old";
  return MoveFileExW(to.c_str(), old.c_str(), 0) && CopyFileW(from.c_str(), to.c_str(), FALSE);
}

int Install() {
  const std::wstring from = ExeDir(), to = InstallDir();
  if (to.empty()) return 1;
  Unhook();  // an older PicoStart DLL left hooked would open a second menu on each Start press
  CloseRunning();
  Sleep(1500);  // the hook leaves explorer 1 s after the unhook; hooking sooner would keep its old code loaded
  SHCreateDirectoryExW(nullptr, to.c_str(), nullptr);
  WIN32_FIND_DATAW fd;
  if (HANDLE h = FindFirstFileW((to + L"\\*.old").c_str(), &fd); h != INVALID_HANDLE_VALUE) {
    do DeleteFileW((to + L"\\" + fd.cFileName).c_str());  // fails quietly while still loaded
    while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  DeleteFileW((to + L"\\StartMenuDLL.dll").c_str());  // the old hook, unloaded by UnhookOld
  if (_wcsicmp(from.c_str(), to.c_str()))
    for (auto f : kFiles)
      if (!Replace(from + L"\\" + f, to + L"\\" + f)) {
        MessageBoxW(nullptr, (std::wstring(L"Could not copy ") + f + L" into " + to + L". Close any program using it, then try again.").c_str(),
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
    SetString(key, L"DisplayVersion", kVersion);
    SetString(key, L"DisplayIcon", exe);
    SetString(key, L"InstallLocation", to);
    SetString(key, L"UninstallString", L"\"" + exe + L"\" -uninstall");
    const DWORD one = 1;
    RegSetValueExW(key, L"NoModify", 0, REG_DWORD, reinterpret_cast<BYTE const*>(&one), sizeof one);
    RegSetValueExW(key, L"NoRepair", 0, REG_DWORD, reinterpret_cast<BYTE const*>(&one), sizeof one);
    RegCloseKey(key);
  }
  ShellExecuteW(nullptr, nullptr, exe.c_str(), L"-enable", to.c_str(), SW_SHOWNORMAL);
  return 0;
}

int Uninstall() {
  if (!Ask(L"Remove PicoStart and turn the Windows Start menu back on?")) return 1;
  Unhook();
  CloseRunning();
  RunElevated(L"-stock on");  // unblock Windows' own Start and Search hosts; a refused prompt leaves them blocked
  RegDeleteKeyValueW(HKEY_CURRENT_USER, kRun, L"PicoStart");
  RegDeleteTreeW(HKEY_CURRENT_USER, kUninstall);
  const std::wstring data = KnownFolder(FOLDERID_LocalAppData) + L"\\PicoStart";
  if (!Ask(L"Keep your PicoStart settings and pins, in case you install it again?")) {
    DeleteFileW((data + L"\\settings.json").c_str());
    DeleteFileW((data + L"\\settings.json.bak").c_str());
    RemoveDirectoryW(data.c_str());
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

int Stock(bool on) {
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
  if (!on) {  // stop the copies already running; Windows cannot restart them now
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

bool RunElevated(wchar_t const* args) {
  wchar_t exe[MAX_PATH];
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  SHELLEXECUTEINFOW sei{sizeof sei, SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC};
  sei.lpVerb = L"runas";
  sei.lpFile = exe;
  sei.lpParameters = args;
  sei.nShow = SW_HIDE;
  if (!ShellExecuteExW(&sei) || !sei.hProcess) return false;  // the user said no to the prompt
  WaitForSingleObject(sei.hProcess, 15000);
  DWORD code = 1;
  GetExitCodeProcess(sei.hProcess, &code);
  CloseHandle(sei.hProcess);
  return code == 0;
}

bool StockMenuPresent() {
  wchar_t path[MAX_PATH];
  GetWindowsDirectoryW(path, MAX_PATH);
  return GetFileAttributesW((std::wstring(path) + L"\\SystemApps\\Microsoft.Windows.StartMenuExperienceHost_cw5n1h2txyewy\\StartMenuExperienceHost.exe").c_str()) !=
         INVALID_FILE_ATTRIBUTES;
}

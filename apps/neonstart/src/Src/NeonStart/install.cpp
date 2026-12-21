// Leaving explorer, blocking Windows' own Start and Search hosts, and running this exe elevated. Setup (installer/) does the rest.
#include "neonstart.h"
#include <tlhelp32.h>

static void SetString(HKEY key, wchar_t const* name, std::wstring const& value) {
  RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<BYTE const*>(value.c_str()), DWORD((value.size() + 1) * sizeof(wchar_t)));
}
void Unhook() {
  if (HWND prog = GetShellWindow()) PostMessageW(prog, RegisterWindowMessageW(L"NeonStart.Unhook"), 0, 0);  // NeonHook.dll
}

// ---- the stock Start menu and search hosts

// Image File Execution Options with a "Debugger" that does not exist: Windows cannot start the host.
// Reversible, touches no system file, and the marker value lets "on" remove only what NeonStart set.
constexpr wchar_t kIfeo[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\";
constexpr wchar_t kBlocked[] = L"NeonStart.blocked";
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

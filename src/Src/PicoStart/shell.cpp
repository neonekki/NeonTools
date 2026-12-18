// Apps, recent files, launching, power actions and the signed-in user.
#include "picostart.h"
#include <propkey.h>
#include <shlobj.h>
#include <powrprof.h>
#include <sddl.h>
#define SECURITY_WIN32
#include <security.h>
#include <algorithm>
#include <map>

using namespace winrt;

std::vector<Entry> LoadApps(std::vector<Entry> const& old, int iconPx) {
  auto wic = create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  std::map<std::wstring, Bitmap> known;
  for (auto& e : old) known[e.target] = e.icon;
  std::vector<Entry> apps;
  com_ptr<IShellItem> folder;
  com_ptr<IEnumShellItems> items;
  if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(folder.put()))) ||
      FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(items.put()))))
    return old;
  for (com_ptr<IShellItem> it; items->Next(1, it.put(), nullptr) == S_OK; it = nullptr) {
    PWSTR name = nullptr, parse = nullptr;
    if (SUCCEEDED(it->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && SUCCEEDED(it->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &parse))) {
      const std::wstring_view p = parse;  // web links ("Samples for Desktop Apps"): http(s) or a .url file; steam:// games stay
      if (p.starts_with(L"http:") || p.starts_with(L"https:") ||
          (p.size() > 4 && CompareStringOrdinal(p.data() + p.size() - 4, 4, L".url", 4, TRUE) == CSTR_EQUAL)) {
        CoTaskMemFree(name);
        CoTaskMemFree(parse);
        continue;
      }
      Entry e{name, L"shell:AppsFolder\\" + std::wstring(parse)};  // launches Win32 and Store apps alike
      auto k = known.find(e.target);
      e.icon = k != known.end() && k->second ? k->second : IconOf(wic.get(), it.get(), iconPx);
      apps.push_back(std::move(e));
    }
    CoTaskMemFree(name);
    CoTaskMemFree(parse);
  }
  std::sort(apps.begin(), apps.end(), [](Entry const& a, Entry const& b) {
    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE, a.name.c_str(), -1, b.name.c_str(), -1, nullptr, nullptr, 0) ==
           CSTR_LESS_THAN;
  });
  return apps;
}

std::wstring Ago(FILETIME ft) {
  FILETIME now;
  GetSystemTimeAsFileTime(&now);
  auto ticks = [](FILETIME f) { return (int64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 10'000'000; };
  int64_t s = std::max<int64_t>(0, ticks(now) - ticks(ft));
  auto say = [](int64_t n, wchar_t const* unit) {
    return std::to_wstring(n) + L" " + unit + (n == 1 ? L"" : L"s") + L" ago";
  };
  if (s < 60) return L"Just now";
  if (s < 3600) return say(s / 60, L"minute");
  if (s < 86400) return say(s / 3600, L"hour");
  return say(s / 86400, L"day");
}

std::vector<Entry> LoadRecent(size_t count, int iconPx) {
  auto wic = create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  PWSTR dir = nullptr;
  std::vector<std::pair<FILETIME, std::wstring>> links;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Recent, 0, nullptr, &dir))) {
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((std::wstring(dir) + L"\\*.lnk").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
      do links.push_back({fd.ftLastWriteTime, std::wstring(dir) + L"\\" + fd.cFileName});
      while (FindNextFileW(find, &fd));
      FindClose(find);
    }
  }
  CoTaskMemFree(dir);
  std::sort(links.begin(), links.end(), [](auto& a, auto& b) { return CompareFileTime(&a.first, &b.first) > 0; });
  std::vector<Entry> recent;
  for (auto& [time, path] : links) {
    if (recent.size() == count) break;
    com_ptr<IShellItem> item;
    PWSTR name = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(item.put()))) &&
        SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)))
      recent.push_back({name, path, Ago(time), IconOf(wic.get(), item.get(), iconPx), uint64_t(time.dwHighDateTime) << 32 | time.dwLowDateTime});
    CoTaskMemFree(name);
  }
  return recent;
}

void Launch(std::wstring const& target, bool admin) {
  SHELLEXECUTEINFOW sei{sizeof sei};
  sei.lpFile = target.c_str();
  sei.lpVerb = admin ? L"runas" : nullptr;
  sei.nShow = SW_SHOWNORMAL;
  if (ShellExecuteExW(&sei)) Used(target);
}

bool IsPackaged(std::wstring const& target) { return target.find(L'!') != target.npos; }  // Store apps: Family!App

void OpenLocation(std::wstring const& target) {
  std::wstring path = target;
  constexpr std::wstring_view apps = L"shell:AppsFolder\\";
  if (target.starts_with(apps)) {
    path.clear();
    winrt::com_ptr<IShellItem2> item;
    PWSTR link = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(item.put()))) &&
        SUCCEEDED(item->GetString(PKEY_Link_TargetParsingPath, &link)))
      path = link;
    CoTaskMemFree(link);
    std::wstring id = target.substr(apps.size());
    GUID folder;
    PWSTR base = nullptr;  // desktop apps without an app ID: {known folder}\relative\path.exe
    const size_t close = id.find(L'}');
    if (path.empty() && id.starts_with(L'{') && close != id.npos && SUCCEEDED(CLSIDFromString(id.substr(0, close + 1).c_str(), &folder)) &&
        SUCCEEDED(SHGetKnownFolderPath(folder, 0, nullptr, &base)))
      path = base + id.substr(close + 1);
    CoTaskMemFree(base);
  }
  PIDLIST_ABSOLUTE pidl = nullptr;
  if (!path.empty() && SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr))) {
    SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
    CoTaskMemFree(pidl);
  }
}

static void EnableShutdownPrivilege() {
  HANDLE token;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token)) return;
  TOKEN_PRIVILEGES tp{1};
  LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid);
  tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
  AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
  CloseHandle(token);
}

static bool FastStartup() {
  DWORD on = 0, size = sizeof on;
  RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Power", L"HiberbootEnabled",
               RRF_RT_REG_DWORD, nullptr, &on, &size);
  return on != 0;
}

void DoPower(Power p) {
  constexpr DWORD reason = SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED;
  switch (p) {
    case Power::Lock: LockWorkStation(); break;
    case Power::SignOut: ExitWindowsEx(EWX_LOGOFF, reason); break;
    case Power::Sleep: SetSuspendState(FALSE, FALSE, FALSE); break;
    case Power::Hibernate: SetSuspendState(TRUE, FALSE, FALSE); break;
    case Power::Restart:
      EnableShutdownPrivilege();
      ExitWindowsEx(EWX_REBOOT, reason);
      break;
    case Power::ShutDown:  // like the stock menu: hybrid shutdown when Fast Startup is on
      EnableShutdownPrivilege();
      ExitWindowsEx(EWX_SHUTDOWN | EWX_POWEROFF | (FastStartup() ? EWX_HYBRID_SHUTDOWN : 0), reason);
      break;
  }
}

bool PowerRestricted() { return SHRestricted(REST_NOCLOSE) != 0; }
bool CanHibernate() { return IsPwrHibernateAllowed() != FALSE; }

std::wstring UserName() {
  wchar_t name[256];
  ULONG size = ARRAYSIZE(name);
  if (GetUserNameExW(NameDisplay, name, &size) && *name) return name;
  DWORD n = ARRAYSIZE(name);
  return GetUserNameW(name, &n) ? name : L"User";
}

Bitmap UserPicture() {
  HANDLE token;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return nullptr;
  BYTE buf[256];
  DWORD len = 0;
  PWSTR sid = nullptr;
  bool ok = GetTokenInformation(token, TokenUser, buf, sizeof buf, &len) &&
            ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid, &sid);
  CloseHandle(token);
  if (!ok) return nullptr;
  std::wstring key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AccountPicture\\Users\\" + std::wstring(sid);
  LocalFree(sid);
  wchar_t path[MAX_PATH];
  DWORD size = sizeof path;
  if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Image96", RRF_RT_REG_SZ, nullptr, path, &size) != ERROR_SUCCESS) return nullptr;
  return LoadImageFile(path);
}

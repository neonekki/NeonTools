// Apps, recent files, launching, power actions and the signed-in user.
#include "neonstart.h"
#include <propkey.h>
#include <shlobj.h>
#include <powrprof.h>
#include <sddl.h>
#define SECURITY_WIN32
#include <security.h>
#include <algorithm>
#include <cmath>
#include <map>

using namespace winrt;

// Search's frequency bonus for each app: 60 per doubling of the run count, less when the last run is a week or a month old.
static void Weigh(std::vector<Entry>& apps, uint64_t since) {
  auto lower = [](std::wstring s) { return CharLowerBuffW(s.data(), DWORD(s.size())), s; };
  std::map<std::wstring, Usage> seen;
  for (auto& u : LoadUsage()) seen[lower(u.id)] = u;
  FILETIME ft;
  GetSystemTimeAsFileTime(&ft);
  const uint64_t now = uint64_t(ft.dwHighDateTime) << 32 | ft.dwLowDateTime, day = 864'000'000'000;
  constexpr size_t prefix = std::wstring_view(L"shell:AppsFolder\\").size();
  for (auto& e : apps)
    if (auto u = seen.find(lower(e.target.substr(prefix))); u != seen.end() && u->second.time > since) {
      const uint64_t age = now > u->second.time ? (now - u->second.time) / day : 0;
      e.use = int(std::min(300., 60 * std::log2(1. + u->second.count)) * (age <= 7 ? 1 : age <= 30 ? .6 : .25));
    }
}

std::vector<Entry> LoadApps(std::vector<Entry> const& old, int iconPx, uint64_t since, bool full) {
  if (!full) {
    std::vector<Entry> same = old;
    for (auto& e : same) e.use = 0;
    Weigh(same, since);
    return same;
  }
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
  Weigh(apps, since);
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

static bool Less(std::wstring const& a, std::wstring const& b) {
  return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS, a.c_str(), -1, b.c_str(), -1, nullptr, nullptr, 0) ==
         CSTR_LESS_THAN;
}

static void Index(std::vector<Node> const& nodes, std::map<std::wstring, Entry const*>& out) {
  for (auto& n : nodes) out[n.e.target] = &n.e, Index(n.kids, out);
}

// Adds dir's shortcuts and folders to `into`. A folder already there from the other Programs folder takes the contents of both.
static void Walk(std::wstring const& dir, std::vector<Node>& into, IWICImagingFactory* wic, int px, std::map<std::wstring, Entry const*> const& known,
                 std::map<std::wstring_view, Entry const*> const& byName) {
  WIN32_FIND_DATAW fd;
  HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &fd);
  if (find == INVALID_HANDLE_VALUE) return;
  com_ptr<IShellItem> parent;  // made for the first new path
  do {
    const std::wstring_view file = fd.cFileName;
    const bool folder = fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
    auto ext = [&](wchar_t const* e) {
      const size_t n = wcslen(e);
      return file.size() > n && CompareStringOrdinal(file.data() + file.size() - n, int(n), e, int(n), TRUE) == CSTR_EQUAL;
    };
    if (file == L"." || file == L".." || (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) || (!folder && (ext(L".ini") || ext(L".url"))))
      continue;  // desktop.ini, and web links as in LoadApps
    const std::wstring path = dir + L"\\" + fd.cFileName;
    com_ptr<IShellItem> item;
    std::wstring label;
    const auto k = known.find(path);
    const bool cached = k != known.end() && k->second->icon;
    if (cached) {  // a reload asks the shell only about new paths: parsing them all took 0.4 s
      label = k->second->name;
    } else {
      PWSTR name = nullptr;  // the shell's name: localized, no .lnk
      if (!parent) SHCreateItemFromParsingName(dir.c_str(), nullptr, IID_PPV_ARGS(parent.put()));
      if (!parent || FAILED(SHCreateItemFromRelativeName(parent.get(), fd.cFileName, nullptr, IID_PPV_ARGS(item.put()))) ||  // 4x faster than the full path
          FAILED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)))
        continue;
      label = name;
      CoTaskMemFree(name);
    }
    auto same = std::find_if(into.begin(), into.end(), [&](Node const& n) {
      return n.folder == folder && CompareStringOrdinal(n.e.name.c_str(), -1, label.c_str(), -1, TRUE) == CSTR_EQUAL;
    });
    if (same != into.end() && !folder) continue;  // the same shortcut in both Programs folders
    Node* node = same != into.end() ? &*same : nullptr;
    if (!node) {
      node = &into.emplace_back(Node{{label, path}, {}, folder});
      const auto a = folder ? byName.end() : byName.find(label);  // All apps has this icon already: 1 bitmap for both lists
      node->e.icon = cached ? k->second->icon : a != byName.end() && a->second && a->second->icon ? a->second->icon : IconOf(wic, item.get(), px);
    }
    if (folder) Walk(path, node->kids, wic, px, known, byName);
  } while (FindNextFileW(find, &fd));
  FindClose(find);
}

static void Order(std::vector<Node>& nodes) {  // empty folders out; shortcuts first, then folders, each A to Z
  std::erase_if(nodes, [](Node const& n) { return n.folder && n.kids.empty(); });
  std::sort(nodes.begin(), nodes.end(), [](Node const& a, Node const& b) { return a.folder != b.folder ? b.folder : Less(a.e.name, b.e.name); });
  for (auto& n : nodes) Order(n.kids);
}

std::vector<Node> LoadPrograms(std::vector<Node> const& old, std::vector<Entry> const& apps, int iconPx) {
  auto wic = create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  std::map<std::wstring, Entry const*> known;
  Index(old, known);
  std::map<std::wstring_view, Entry const*> byName;  // null: two apps share the name
  for (auto& a : apps)
    if (auto [it, added] = byName.try_emplace(a.name, &a); !added) it->second = nullptr;
  std::vector<Node> tree;
  for (auto id : {&FOLDERID_Programs, &FOLDERID_CommonPrograms}) {
    PWSTR dir = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(*id, 0, nullptr, &dir))) Walk(dir, tree, wic.get(), iconPx, known, byName);
    CoTaskMemFree(dir);
  }
  for (auto& a : apps)  // Store apps have no shortcut file
    if (IsPackaged(a.target)) tree.push_back({a});
  Order(tree);
  return tree;
}

std::vector<Usage> LoadUsage() {
  std::vector<Usage> out;
  DWORD track = 1, size = sizeof track;  // Settings > Privacy > General: "Let Windows improve Start and search results by tracking app launches"
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", L"Start_TrackProgs", RRF_RT_REG_DWORD, nullptr,
               &track, &size);
  HKEY key;
  if (!track || RegOpenKeyExW(HKEY_CURRENT_USER,
                              L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\UserAssist\\{CEBFF5CD-ACE2-4F4F-9178-9926F41749EA}\\Count",
                              0, KEY_READ, &key) != ERROR_SUCCESS)
    return out;
  wchar_t name[1024];
  BYTE data[72];  // Windows 7 and later: run count at 4, last run FILETIME at 60
  for (DWORD i = 0;; ++i) {
    DWORD n = ARRAYSIZE(name), bytes = sizeof data;
    const LSTATUS r = RegEnumValueW(key, i, name, &n, nullptr, nullptr, data, &bytes);
    if (r == ERROR_NO_MORE_ITEMS) break;
    if (r != ERROR_SUCCESS || bytes < 68) continue;  // a longer or shorter record is not an app
    for (wchar_t* c = name; *c; ++c)  // value names are ROT13
      if ((*c | 32) >= L'a' && (*c | 32) <= L'z') *c = wchar_t((*c | 32) <= L'm' ? *c + 13 : *c - 13);
    Usage u{name};
    memcpy(&u.count, data + 4, sizeof u.count);
    memcpy(&u.time, data + 60, sizeof u.time);
    if (u.count) out.push_back(std::move(u));
  }
  RegCloseKey(key);
  return out;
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

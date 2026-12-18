// Search: calculator, run commands, apps, Windows settings, files (Windows Search index) and web.
#include "picostart.h"
#include <atlbase.h>
#include <atldbcli.h>
#include <searchapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

// ---- calculator: + - * / and brackets, own parser, no script engine

struct Parser {
  std::wstring_view s;
  size_t i = 0;
  bool ok = true;
  void Skip() {
    while (i < s.size() && s[i] == L' ') ++i;
  }
  bool Eat(wchar_t c) {
    Skip();
    if (i < s.size() && s[i] == c) return ++i, true;
    return false;
  }
  double Atom() {
    if (Eat(L'-')) return -Atom();
    if (Eat(L'+')) return Atom();
    if (Eat(L'(')) {
      double v = Sum();
      ok = ok && Eat(L')');
      return v;
    }
    Skip();
    size_t start = i;
    while (i < s.size() && (iswdigit(s[i]) || s[i] == L'.')) ++i;
    std::wstring num(s.substr(start, i - start));
    wchar_t* end = nullptr;
    double v = num.empty() ? 0 : wcstod(num.c_str(), &end);
    ok = ok && !num.empty() && !*end;
    return v;
  }
  double Product() {
    double v = Atom();
    for (;;) {
      if (Eat(L'*')) v *= Atom();
      else if (Eat(L'/')) v /= Atom();
      else return v;
    }
  }
  double Sum() {
    double v = Product();
    for (;;) {
      if (Eat(L'+')) v += Product();
      else if (Eat(L'-')) v -= Product();
      else return v;
    }
  }
};

static std::optional<double> Calc(std::wstring_view q) {
  if (q.empty() || q.size() > 200 || q.find_first_not_of(L"0123456789+-*/(). ") != q.npos) return std::nullopt;
  bool digit = false, op = false;  // needs an operator after a digit, so "42" alone stays a search
  for (wchar_t c : q) {
    if (iswdigit(c)) digit = true;
    else if (digit && wcschr(L"+-*/", c)) op = true;
  }
  Parser p{q};
  double v = op ? p.Sum() : 0;
  p.Skip();
  if (!op || !p.ok || p.i != q.size() || !std::isfinite(v)) return std::nullopt;
  return v;
}

static std::wstring Number(double v) {
  wchar_t buf[64];
  swprintf_s(buf, L"%.12g", v == 0 ? 0.0 : v);  // no "-0"
  return buf;
}

// ---- run commands, paths and URLs

static bool StartsWith(std::wstring_view s, std::wstring_view p) {
  return s.size() >= p.size() && CompareStringOrdinal(s.data(), int(p.size()), p.data(), int(p.size()), TRUE) == CSTR_EQUAL;
}

static bool IsLocation(std::wstring_view q) {  // URL, UNC path, drive path or environment path
  return StartsWith(q, L"http://") || StartsWith(q, L"https://") || StartsWith(q, L"www.") || StartsWith(q, L"\\\\") ||
         StartsWith(q, L"%") || (q.size() >= 3 && iswalpha(q[0]) && q[1] == L':' && q[2] == L'\\');
}

static std::pair<std::wstring, std::wstring> SplitCommand(std::wstring_view q) {
  size_t sp = q.find(L' ');
  if (sp == q.npos) return {std::wstring(q), L""};
  return {std::wstring(q.substr(0, sp)), std::wstring(q.substr(sp + 1))};
}

static bool IsCommand(std::wstring_view q) {  // first word is a program on PATH: cmd, regedit, services.msc
  auto [file, args] = SplitCommand(q);
  wchar_t found[MAX_PATH];
  for (wchar_t const* ext : {L".exe", L".msc", L".cpl"})
    if (SearchPathW(nullptr, file.c_str(), ext, MAX_PATH, found, nullptr)) return true;
  return false;
}

// ---- Windows settings: names, extra search words and ms-settings: pages

struct Setting {
  wchar_t const *name, *words, *uri;
};
static constexpr Setting kSettings[] = {
    {L"Display", L"resolution brightness scale monitor", L"ms-settings:display"},
    {L"Night light", L"blue light warm", L"ms-settings:nightlight"},
    {L"Graphics", L"gpu", L"ms-settings:display-advancedgraphics"},
    {L"Sound", L"volume audio speakers microphone", L"ms-settings:sound"},
    {L"Notifications", L"alerts", L"ms-settings:notifications"},
    {L"Focus", L"do not disturb", L"ms-settings:quiethours"},
    {L"Power & battery", L"sleep energy", L"ms-settings:powersleep"},
    {L"Storage", L"disk space cleanup", L"ms-settings:storagesense"},
    {L"Multitasking", L"snap windows alt tab", L"ms-settings:multitasking"},
    {L"Clipboard", L"copy paste history", L"ms-settings:clipboard"},
    {L"Remote Desktop", L"rdp", L"ms-settings:remotedesktop"},
    {L"About", L"pc name specs system info", L"ms-settings:about"},
    {L"Bluetooth & devices", L"bt pair", L"ms-settings:bluetooth"},
    {L"Printers & scanners", L"print", L"ms-settings:printers"},
    {L"Mouse", L"pointer cursor scroll", L"ms-settings:mousetouchpad"},
    {L"Touchpad", L"trackpad gestures", L"ms-settings:devices-touchpad"},
    {L"Typing", L"keyboard autocorrect", L"ms-settings:typing"},
    {L"AutoPlay", L"", L"ms-settings:autoplay"},
    {L"USB", L"", L"ms-settings:usb"},
    {L"Network & internet", L"connection", L"ms-settings:network"},
    {L"Wi-Fi", L"wifi wireless", L"ms-settings:network-wifi"},
    {L"Ethernet", L"cable lan", L"ms-settings:network-ethernet"},
    {L"VPN", L"", L"ms-settings:network-vpn"},
    {L"Mobile hotspot", L"tethering", L"ms-settings:network-mobilehotspot"},
    {L"Airplane mode", L"flight", L"ms-settings:network-airplanemode"},
    {L"Proxy", L"", L"ms-settings:network-proxy"},
    {L"Personalization", L"look appearance", L"ms-settings:personalization"},
    {L"Background", L"wallpaper desktop picture", L"ms-settings:personalization-background"},
    {L"Colors", L"dark mode light mode accent theme", L"ms-settings:colors"},
    {L"Themes", L"", L"ms-settings:themes"},
    {L"Lock screen", L"", L"ms-settings:lockscreen"},
    {L"Taskbar", L"tray alignment", L"ms-settings:taskbar"},
    {L"Fonts", L"", L"ms-settings:fonts"},
    {L"Installed apps", L"uninstall programs remove", L"ms-settings:appsfeatures"},
    {L"Default apps", L"browser open with", L"ms-settings:defaultapps"},
    {L"Startup apps", L"autostart boot", L"ms-settings:startupapps"},
    {L"Optional features", L"", L"ms-settings:optionalfeatures"},
    {L"Accounts", L"user", L"ms-settings:accounts"},
    {L"Your info", L"profile picture", L"ms-settings:yourinfo"},
    {L"Sign-in options", L"password pin windows hello", L"ms-settings:signinoptions"},
    {L"Email & accounts", L"mail", L"ms-settings:emailandaccounts"},
    {L"Date & time", L"clock time zone", L"ms-settings:dateandtime"},
    {L"Language & region", L"locale", L"ms-settings:regionlanguage"},
    {L"Speech", L"voice", L"ms-settings:speech"},
    {L"Game Bar", L"xbox capture", L"ms-settings:gaming-gamebar"},
    {L"Game Mode", L"gaming", L"ms-settings:gaming-gamemode"},
    {L"Accessibility", L"ease of access", L"ms-settings:easeofaccess"},
    {L"Text size", L"font size bigger", L"ms-settings:easeofaccess-display"},
    {L"Magnifier", L"zoom", L"ms-settings:easeofaccess-magnifier"},
    {L"Narrator", L"screen reader", L"ms-settings:easeofaccess-narrator"},
    {L"Contrast themes", L"high contrast", L"ms-settings:easeofaccess-highcontrast"},
    {L"Privacy & security", L"permissions", L"ms-settings:privacy"},
    {L"Windows Security", L"antivirus defender firewall", L"ms-settings:windowsdefender"},
    {L"Location", L"gps", L"ms-settings:privacy-location"},
    {L"Camera", L"webcam", L"ms-settings:privacy-webcam"},
    {L"Microphone", L"mic", L"ms-settings:privacy-microphone"},
    {L"Windows Update", L"updates patch", L"ms-settings:windowsupdate"},
    {L"Recovery", L"reset reinstall", L"ms-settings:recovery"},
    {L"Activation", L"product key license", L"ms-settings:activation"},
    {L"Troubleshoot", L"fix problems", L"ms-settings:troubleshoot"},
};

// ---- ranking

static std::wstring Lower(std::wstring_view s) {
  std::wstring out(s);
  if (!out.empty()) LCMapStringEx(LOCALE_NAME_USER_DEFAULT, LCMAP_LOWERCASE, s.data(), int(s.size()), out.data(), int(out.size()), nullptr, nullptr, 0);
  return out;
}

// 0: name starts with the query, 1: a word starts with it, 2: contains it, -1: no match.
static int Match(std::wstring_view name, std::wstring const& lowerQuery, size_t* at) {
  const std::wstring n = Lower(name);
  int best = -1;
  for (size_t pos = n.find(lowerQuery); pos != n.npos; pos = n.find(lowerQuery, pos + 1)) {
    const int cls = pos == 0 ? 0 : !iswalnum(n[pos - 1]) ? 1 : 2;
    if (best < 0 || cls < best) best = cls, *at = pos;
  }
  return best;
}

static std::wstring UrlEncode(std::wstring_view s) {
  std::string utf8(WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr), '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), utf8.data(), int(utf8.size()), nullptr, nullptr);
  std::wstring out;
  for (unsigned char c : utf8) {
    if (isalnum(c) || strchr("-._~", c)) {
      out += wchar_t(c);
    } else {
      wchar_t hex[4];
      swprintf_s(hex, L"%%%02X", c);
      out += hex;
    }
  }
  return out;
}

std::vector<Result> Search(std::wstring_view query, Chip chip, std::vector<Entry> const& apps, std::vector<Result> const& files,
                           bool withSettings) {
  const size_t a = query.find_first_not_of(L' '), b = query.find_last_not_of(L' ');
  const std::wstring q(a == query.npos ? L"" : query.substr(a, b - a + 1)), lq = Lower(q);
  std::vector<Result> out;
  if (q.empty()) return out;
  if (chip == ChipAll) {
    if (auto v = Calc(q)) out.push_back({Kind::Calc, Number(*v), L"Calculator \x2022 Enter copies the result", Number(*v)});
    else if (IsLocation(q) || IsCommand(q)) out.push_back({Kind::Run, q, L"Run command", q});
  }
  struct Candidate {
    int cls, kind;  // name starts with the query first, then apps before settings before files
    Result r;
  };
  std::vector<Candidate> found;
  size_t at = 0;
  if (chip == ChipAll || chip == ChipApps)
    for (auto& e : apps)
      if (int m = Match(e.name, lq, &at); m >= 0) found.push_back({m > 0, 0, {Kind::App, e.name, L"", e.target, e.icon, at, q.size()}});
  if ((chip == ChipAll || chip == ChipSettings) && withSettings)
    for (auto& s : kSettings) {
      int m = Match(s.name, lq, &at);
      Result r{Kind::Setting, s.name, L"Settings", s.uri, nullptr, m >= 0 ? at : 0, m >= 0 ? q.size() : 0};
      if (m >= 0 || Match(s.words, lq, &at) >= 0) found.push_back({m != 0, 1, r});
    }
  if (chip == ChipAll || chip == ChipFiles)
    for (auto& f : files) {
      Result r = f;
      int m = Match(f.name, lq, &at);
      r.hit = m >= 0 ? at : 0;
      r.hitLen = m >= 0 ? q.size() : 0;
      found.push_back({m != 0, 2, r});
    }
  std::stable_sort(found.begin(), found.end(), [](auto& x, auto& y) { return std::tie(x.cls, x.kind) < std::tie(y.cls, y.kind); });
  const size_t room = 6 - out.size() - (chip == ChipAll);
  for (size_t i = 0; i < found.size() && i < room; ++i) out.push_back(std::move(found[i].r));
  if (chip == ChipAll)
    out.push_back({Kind::Web, L"Search the web for \"" + q + L"\"", L"Opens your browser", L"https://www.bing.com/search?q=" + UrlEncode(q)});
  return out;
}

void Run(Result const& r) {
  if (r.kind == Kind::Calc) {  // Enter copies the result
    if (!OpenClipboard(nullptr)) return;
    EmptyClipboard();
    const size_t bytes = (r.target.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
      memcpy(GlobalLock(mem), r.target.c_str(), bytes);
      GlobalUnlock(mem);
      if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
    }
    CloseClipboard();
  } else if (r.kind == Kind::Run && !IsLocation(r.target)) {
    auto [file, args] = SplitCommand(r.target);
    SHELLEXECUTEINFOW sei{sizeof sei};
    sei.lpFile = file.c_str();
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);
  } else {
    Launch(r.target);
  }
}

// ---- files: one worker thread, latest query wins

static bool Superseded();

// Index-free search for PCs that turn the Windows Search service off to save memory.
// Walks the user's folders breadth first on each query, so nothing stays in memory between searches.
static std::vector<Result> Walk(std::wstring const& lq, IWICImagingFactory* wic, int px) {
  std::vector<std::wstring> dirs;
  for (auto id : {&FOLDERID_Desktop, &FOLDERID_Documents, &FOLDERID_Downloads, &FOLDERID_Pictures, &FOLDERID_Videos, &FOLDERID_Music}) {
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(*id, 0, nullptr, &p))) dirs.push_back(p);
    CoTaskMemFree(p);
  }
  struct Hit {
    int cls;
    std::wstring name, dir;
  };
  std::vector<Hit> hits;
  int starts = 0;
  const ULONGLONG deadline = GetTickCount64() + 400;  // shortcut: big folders get cut off after 400 ms, add a name cache if users miss files
  for (size_t i = 0; i < dirs.size() && starts < 6 && GetTickCount64() < deadline && !Superseded(); ++i) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((dirs[i] + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) continue;
    do {
      const DWORD attr = fd.dwFileAttributes;
      if (fd.cFileName[0] == L'.' || attr & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
      if (attr & FILE_ATTRIBUTE_DIRECTORY && !(attr & FILE_ATTRIBUTE_REPARSE_POINT) && _wcsicmp(fd.cFileName, L"node_modules"))
        dirs.push_back(dirs[i] + L"\\" + fd.cFileName);  // junctions are skipped: they can loop
      size_t at;
      const int m = Match(fd.cFileName, lq, &at);
      if (m == 0 || m == 1) hits.push_back({m, fd.cFileName, dirs[i]}), starts += m == 0;  // "contains" matches flood the list
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  std::stable_sort(hits.begin(), hits.end(), [](auto& a, auto& b) { return a.cls < b.cls; });
  std::vector<Result> out;
  for (size_t i = 0; i < hits.size() && i < 6; ++i) {
    Result r{Kind::File, hits[i].name, hits[i].dir, hits[i].dir + L"\\" + hits[i].name};
    if (r.name.size() > 4 && !_wcsicmp(r.name.c_str() + r.name.size() - 4, L".lnk")) r.name.resize(r.name.size() - 4);  // Explorer hides it too
    winrt::com_ptr<IShellItem> item;
    if (SUCCEEDED(SHCreateItemFromParsingName(r.target.c_str(), nullptr, IID_PPV_ARGS(item.put())))) r.icon = IconOf(wic, item.get(), px);
    out.push_back(std::move(r));
  }
  return out;
}

static std::vector<Result> QueryIndex(std::wstring const& q, IWICImagingFactory* wic, int px) {
  std::vector<Result> out;
  ATL::CDataSource source;
  ATL::CSession session;
  ATL::CComPtr<ISearchManager> manager;
  ATL::CComPtr<ISearchCatalogManager> catalog;
  ATL::CComPtr<ISearchQueryHelper> helper;
  if (FAILED(manager.CoCreateInstance(__uuidof(CSearchManager)))) return Walk(Lower(q), wic, px);  // Windows Search service off
  if (FAILED(source.OpenFromInitializationString(L"provider=Search.CollatorDSO.1;EXTENDED PROPERTIES=\"Application=Windows\"")) ||
      FAILED(session.Open(source)) || FAILED(manager->GetCatalog(L"SystemIndex", &catalog)) || FAILED(catalog->GetQueryHelper(&helper)))
    return out;
  helper->put_QuerySelectColumns(L"System.ItemNameDisplay,System.ItemPathDisplay,System.ItemFolderPathDisplay");
  helper->put_QueryContentProperties(L"System.ItemNameDisplay");  // file names only, as the stock menu does by default
  helper->put_QueryTermExpansion(SEARCH_TERM_PREFIX_ALL);         // matches while the user is still typing
  helper->put_QueryWhereRestrictions(
      L"AND SCOPE='file:' AND NOT System.Shell.SFGAOFlagsStrings = SOME ARRAY['superhidden'] AND System.Shell.OmitFromView!='true'");
  helper->put_QuerySorting(L"System.Search.Rank DESC");
  helper->put_QueryMaxResults(6);
  LPWSTR sql = nullptr;
  if (FAILED(helper->GenerateSQLFromUserQuery(q.c_str(), &sql))) return out;  // the helper escapes the user's text
  ATL::CCommand<ATL::CDynamicStringAccessorW, ATL::CRowset> rows;
  HRESULT hr = rows.Open(session, sql);
  CoTaskMemFree(sql);
  if (FAILED(hr)) return out;
  for (hr = rows.MoveFirst(); hr == S_OK && out.size() < 6; hr = rows.MoveNext()) {
    auto text = [&](DBORDINAL col) { auto s = rows.GetString(col); return std::wstring(s ? s : L""); };
    Result r{Kind::File, text(1), text(3), text(2)};
    winrt::com_ptr<IShellItem> item;
    if (SUCCEEDED(SHCreateItemFromParsingName(r.target.c_str(), nullptr, IID_PPV_ARGS(item.put())))) r.icon = IconOf(wic, item.get(), px);
    out.push_back(std::move(r));
  }
  return out;
}

static struct {
  std::mutex lock;
  std::condition_variable wake;
  std::wstring query;
  HWND hwnd{};
  UINT msg{};
  unsigned gen{};
  int px{};
  bool pending = false, started = false;
} s_files;

static bool Superseded() {  // a newer query is waiting
  std::lock_guard l(s_files.lock);
  return s_files.pending;
}

void FileSearch(HWND hwnd, UINT msg, std::wstring query, unsigned gen, int iconPx) {
  {
    std::lock_guard l(s_files.lock);
    s_files.query = std::move(query);
    s_files.hwnd = hwnd;
    s_files.msg = msg;
    s_files.gen = gen;
    s_files.px = iconPx;
    s_files.pending = true;
    if (s_files.started) {
      s_files.wake.notify_one();
      return;
    }
    s_files.started = true;
  }
  std::thread([] {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    auto wic = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    for (;;) {  // blocks while idle: no CPU use when nobody types
      std::wstring q;
      HWND hwnd;
      UINT msg;
      unsigned gen;
      int px;
      {
        std::unique_lock l(s_files.lock);
        s_files.wake.wait(l, [] { return s_files.pending; });
        s_files.pending = false;
        q = s_files.query, hwnd = s_files.hwnd, msg = s_files.msg, gen = s_files.gen, px = s_files.px;
      }
      Sleep(60);  // lets fast typing replace the query before the index is asked
      if (Superseded()) continue;
      auto results = std::make_unique<std::vector<Result>>(q.empty() ? std::vector<Result>{} : QueryIndex(q, wic.get(), px));
      if (PostMessageW(hwnd, msg, gen, LPARAM(results.get()))) results.release();
    }
  }).detach();
}

// ---- self-check: `PicoStart.exe -selftest` returns the number of failed checks

int SelfCheck() {
  int failed = 0;
  auto check = [&](bool ok) { failed += !ok; };
  auto calc = [](wchar_t const* q) { return Calc(q).value_or(-12345); };
  check(calc(L"2+3*4") == 14);
  check(calc(L"(2+3)*4") == 20);
  check(calc(L"-3+5") == 2);
  check(calc(L"10/4") == 2.5);
  check(calc(L"1.5 * 2") == 3);
  check(calc(L"2*(3+(4-1))") == 12);
  check(!Calc(L"42"));
  check(!Calc(L"2+"));
  check(!Calc(L"1/0"));
  check(!Calc(L"(2+3"));
  check(!Calc(L"2+3)"));
  check(!Calc(L"abc+1"));
  check(Number(0.1 + 0.2) == L"0.3");

  std::vector<Entry> apps{{L"Visual Studio Code"}, {L"Code Writer"}, {L"Xcode"}, {L"Display Fusion"}};
  auto r = Search(L"code", ChipApps, apps, {});
  check(r.size() == 3 && r[0].name == L"Code Writer" && r[1].name == L"Visual Studio Code" && r[2].name == L"Xcode");
  check(r.size() == 3 && r[1].hit == 14 && r[1].hitLen == 4);
  r = Search(L"disp", ChipAll, apps, {});
  check(r.size() >= 3 && r[0].kind == Kind::App && r[1].kind == Kind::Setting && r.back().kind == Kind::Web);
  r = Search(L"2*21", ChipAll, apps, {});
  check(!r.empty() && r[0].kind == Kind::Calc && r[0].name == L"42");
  r = Search(L"wifi", ChipSettings, apps, {});
  check(r.size() == 1 && r[0].name == L"Wi-Fi" && r[0].hitLen == 0);
  std::vector<Entry> many(20, Entry{L"Code"});
  check(Search(L"code", ChipAll, many, {}).size() == 6);
  check(UrlEncode(L"a b&c") == L"a%20b%26c");
  return failed;
}

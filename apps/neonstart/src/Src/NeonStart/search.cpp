// Search: calculator, run commands, apps, Windows settings, files (Windows Search index) and web.
#include "neonstart.h"
#include <map>
#include <atlbase.h>
#include <atldbcli.h>
#include <searchapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#pragma comment(lib, "shlwapi.lib")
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
  static std::wstring last;  // main thread only; a miss walks all of PATH three times, about 3 ms
  static bool answer = false;
  auto file = SplitCommand(q).first;
  if (file == last) return answer;
  last = std::move(file);
  answer = false;
  wchar_t found[MAX_PATH];
  for (wchar_t const* ext : {L".exe", L".msc", L".cpl"})
    if (SearchPathW(nullptr, last.c_str(), ext, MAX_PATH, found, nullptr)) return answer = true;
  return false;
}

// ---- Windows settings: names, extra search words and ms-settings: pages

struct Setting {
  wchar_t const *name, *words, *uri;
};
static constexpr Setting kSettings[] = {
    {L"Display", L"resolution brightness scale monitor", L"ms-settings:display"},
    {L"Advanced display", L"refresh rate hz monitor info", L"ms-settings:display-advanced"},
    {L"HDR", L"high dynamic range", L"ms-settings:display-hdr"},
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
    {L"Mouse", L"pointer cursor scroll speed sensitivity buttons wheel", L"ms-settings:mousetouchpad"},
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
    {L"Mouse pointer", L"cursor size color", L"ms-settings:easeofaccess-mousepointer"},
    {L"Text cursor", L"caret thickness indicator", L"ms-settings:easeofaccess-cursor"},
    {L"Keyboard accessibility", L"sticky keys filter keys toggle keys on-screen keyboard", L"ms-settings:easeofaccess-keyboard"},
    {L"Color filters", L"colorblind grayscale invert", L"ms-settings:easeofaccess-colorfilter"},
    {L"Visual effects", L"animation transparency scrollbars", L"ms-settings:easeofaccess-visualeffects"},
    {L"Sound devices", L"output input playback recording", L"ms-settings:sound-devices"},
    {L"Volume mixer", L"app volume", L"ms-settings:apps-volume"},
    {L"Power mode", L"best performance battery saver plan", L"ms-settings:powersleep"},
    {L"Storage Sense", L"temporary files free up", L"ms-settings:storagepolicies"},
    {L"For developers", L"developer mode sudo terminal", L"ms-settings:developers"},
    {L"Windows Update advanced", L"active hours delivery optimization", L"ms-settings:windowsupdate-options"},
    {L"Apps for websites", L"links", L"ms-settings:appsforwebsites"},
    // Classic Control Panel pages, still where the detailed controls live
    {L"Mouse properties", L"pointer speed acceleration enhance pointer precision double-click", L"main.cpl"},
    {L"Keyboard properties", L"repeat rate delay cursor blink", L"shell:::{725BE8F7-668E-4C7B-8F90-46BDB0936430}"},
    {L"Sound control panel", L"playback recording devices exclusive mode sample rate", L"mmsys.cpl"},
    {L"Power options", L"power plan ultimate performance", L"powercfg.cpl"},
    {L"Network connections", L"adapter ipv4 dns ethernet properties", L"ncpa.cpl"},
    {L"System properties", L"advanced performance virtual memory pagefile environment variables", L"SystemPropertiesAdvanced.exe"},
    {L"Device Manager", L"drivers hardware", L"devmgmt.msc"},
    {L"Disk Management", L"partition format drive letter", L"diskmgmt.msc"},
    {L"Services", L"service startup type", L"services.msc"},
    {L"Programs and Features", L"uninstall classic", L"appwiz.cpl"},
    {L"Firewall", L"windows defender firewall rules", L"firewall.cpl"},
    {L"Internet options", L"proxy ie", L"inetcpl.cpl"},
    {L"Region", L"date format", L"intl.cpl"},
    {L"User accounts", L"netplwiz password", L"netplwiz.exe"},
};

// ---- search options from the settings: sources, hidden names, folders, web engine

static constexpr wchar_t const* kWebEngines[] = {L"", L"https://www.google.com/search?q=", L"https://www.bing.com/search?q=",
                                                 L"https://duckduckgo.com/?q=", L"https://search.brave.com/search?q=",
                                                 L"https://www.ecosia.org/search?q="};
static struct {
  std::mutex lock;  // the file worker reads dirs while the menu thread may replace them
  bool folders = true, commands = true, actions = true;
  int web = 0;
  std::vector<std::wstring> hide, dirs;
} s_opt;

static std::vector<std::wstring> SplitList(std::wstring_view s) {
  std::vector<std::wstring> out;
  while (!s.empty()) {
    const size_t semi = s.find(L';');
    std::wstring_view one = s.substr(0, semi);
    s = semi == s.npos ? L"" : s.substr(semi + 1);
    while (one.starts_with(L' ')) one.remove_prefix(1);
    while (one.ends_with(L' ')) one.remove_suffix(1);
    if (!one.empty()) out.emplace_back(one);
  }
  return out;
}

void SetSearchOptions(Settings const& s) {
  std::lock_guard l(s_opt.lock);
  s_opt.folders = s.folders, s_opt.commands = s.commands, s_opt.actions = s.actions;
  s_opt.web = s.web >= 0 && s.web < int(std::size(kWebEngines)) ? s.web : 0;
  s_opt.hide = SplitList(s.hide), s_opt.dirs = SplitList(s.locations);
}

static bool Hidden(std::wstring_view name) {  // matches a hide pattern such as *.log; main thread and worker both call it
  std::lock_guard l(s_opt.lock);
  const std::wstring n(name);
  for (auto& p : s_opt.hide)
    if (PathMatchSpecW(n.c_str(), p.c_str())) return true;
  return false;
}

// ---- ranking

// Power actions by name, so "shutdown" then Enter shuts down. A whole command word puts the row first; a partial one lists
// it after the apps, so "sign" then Enter still opens Signal rather than signing out.
struct PowerWord {
  Power p;
  wchar_t const *name, *sub, *words;  // words: lowercase, '|' between them
};
static constexpr PowerWord kPower[] = {
    {Power::ShutDown, L"Shut down", L"Turns the PC off", L"shut down|shutdown|power off|poweroff|turn off"},
    {Power::Restart, L"Restart", L"Restarts the PC", L"restart|reboot"},
    {Power::Lock, L"Lock", L"Locks the PC", L"lock|lock pc|lock screen"},
    {Power::Sleep, L"Sleep", L"Low power, wakes in seconds", L"sleep|suspend"},
    {Power::Hibernate, L"Hibernate", L"Saves to disk and powers off", L"hibernate"},
    {Power::SignOut, L"Sign out", L"Closes your apps and signs out", L"sign out|signout|log off|logoff|log out|logout"},
};
static int PowerMatch(PowerWord const& w, std::wstring_view lq) {  // 0 a whole word, 1 the start of one, -1 none
  int best = -1;
  for (std::wstring_view rest = w.words; !rest.empty();) {
    const size_t bar = rest.find(L'|');
    const std::wstring_view word = rest.substr(0, bar);
    rest = bar == rest.npos ? L"" : rest.substr(bar + 1);
    if (word == lq) return 0;
    if (lq.size() >= 2 && word.starts_with(lq)) best = 1;
  }
  return best;
}

static std::wstring Lower(std::wstring_view s) {
  std::wstring out(s);
  if (!out.empty()) LCMapStringEx(LOCALE_NAME_USER_DEFAULT, LCMAP_LOWERCASE, s.data(), int(s.size()), out.data(), int(out.size()), nullptr, nullptr, 0);
  return out;
}

// The query is the starts of n's words in order: "vsc" and "vs code" find "Visual Studio Code". Only a space skips words.
static bool WordStarts(std::wstring_view n, std::wstring_view q) {
  if (q.empty()) return true;
  const bool skip = q[0] == L' ';
  while (q.starts_with(L' ')) q.remove_prefix(1);
  for (size_t i = 0; i < n.size(); ++i) {
    if (!iswalnum(n[i]) || (i && iswalnum(n[i - 1]))) continue;  // not a word start
    size_t end = i;
    while (end < n.size() && iswalnum(n[end])) ++end;
    for (size_t k = 0; k < q.size() && i + k < end && n[i + k] == q[k];)
      if (++k; WordStarts(n.substr(end), q.substr(k))) return true;
    if (!skip) return false;
  }
  return false;
}

// 0: name starts with the query, 1: a later word starts with it, 2: it is the starts of several words (at stays 0), -1: no match.
// Mid-word hits ("s" in "Discord") don't count.
static int Match(std::wstring_view name, std::wstring const& lowerQuery, size_t* at) {
  const std::wstring n = Lower(name);
  for (size_t pos = n.find(lowerQuery); pos != n.npos; pos = n.find(lowerQuery, pos + 1))
    if (pos == 0 || !iswalnum(n[pos - 1])) return *at = pos, pos == 0 ? 0 : 1;
  *at = 0;
  return lowerQuery.size() > 1 && WordStarts(n, lowerQuery) ? 2 : -1;
}

bool NameMatches(std::wstring_view name, std::wstring_view query) {
  size_t at;
  const size_t a = query.find_first_not_of(L' '), b = query.find_last_not_of(L' ');
  return a != query.npos && Match(name, Lower(query.substr(a, b - a + 1)), &at) >= 0;
}

// What a file is, shown under its name in place of its folder.
static std::wstring TypeOf(std::wstring const& path) {
  const DWORD attr = GetFileAttributesW(path.c_str());
  if (attr != INVALID_FILE_ATTRIBUTES && attr & FILE_ATTRIBUTE_DIRECTORY) return L"Folder";
  const size_t dot = path.rfind(L'.'), slash = path.find_last_of(L"\\/");
  const std::wstring ext = L" " + (dot != path.npos && (slash == path.npos || dot > slash) ? Lower(path.substr(dot)) : L"") + L" ";
  static constexpr std::pair<wchar_t const*, wchar_t const*> kTypes[] = {
      {L" .mp4 .mkv .mov .avi .webm .wmv .m4v .flv ", L"Video"},
      {L" .png .jpg .jpeg .gif .bmp .webp .heic .tif .tiff .svg .ico ", L"Image"},
      {L" .mp3 .wav .flac .m4a .aac .ogg .opus .wma ", L"Audio"},
      {L" .pdf .doc .docx .txt .md .rtf .odt ", L"Document"},
      {L" .xls .xlsx .csv .ods ", L"Spreadsheet"},
      {L" .ppt .pptx .odp ", L"Presentation"},
      {L" .zip .rar .7z .tar .gz .xz .iso ", L"Archive"},
      {L" .exe .msi .bat .cmd .ps1 ", L"Application"},
      {L" .lnk .url ", L"Shortcut"},
      {L" .c .cpp .h .hpp .cs .py .js .ts .tsx .jsx .json .html .css .java .rs .go .lua .xml .yml .yaml .ini ", L"Code"}};
  if (ext.size() > 3)
    for (auto [list, name] : kTypes)
      if (wcsstr(list, ext.c_str())) return name;
  return L"File";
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

// Higher is better: opened from NeonStart (newest highest), else 0.
static int Boost(Entry const& e, std::vector<std::pair<std::wstring, uint64_t>> const& used) {
  for (size_t i = 0; i < used.size(); ++i)
    if (used[i].first == e.target) return int(used.size() - i);
  return 0;
}

std::vector<Result> Search(std::wstring_view query, Chip chip, std::vector<Entry> const& apps, std::vector<Result> const& files,
                           std::vector<std::pair<std::wstring, uint64_t>> const& used, bool withSettings, std::vector<Entry> const& tasks) {
  const size_t a = query.find_first_not_of(L' '), b = query.find_last_not_of(L' ');
  const std::wstring q(a == query.npos ? L"" : query.substr(a, b - a + 1)), lq = Lower(q);
  std::vector<Result> out;
  if (q.empty()) return out;
  bool commands, actions, folders;
  {
    std::lock_guard l(s_opt.lock);
    commands = s_opt.commands, actions = s_opt.actions, folders = s_opt.folders;
  }
  if (chip == ChipAll) {
    if (auto v = Calc(q)) out.push_back({Kind::Calc, Number(*v), L"Calculator \x2022 Enter copies the result", Number(*v)});
    else if (commands && (IsLocation(q) || IsCommand(q))) out.push_back({Kind::Run, q, L"Run command", q});
  }
  struct Candidate {
    int cls, kind;  // Match's class, -1 for the whole name; then apps before settings before files
    Result r;
    int boost = 0;  // within a class: apps opened from NeonStart first
  };
  std::vector<Candidate> found;
  size_t at = 0;
  auto rank = [&](std::wstring_view name, int m) { return m == 0 && name.size() == q.size() ? -1 : m; };
  auto marked = [&](int m) { return m == 0 || m == 1 ? q.size() : 0; };  // several word starts have no single span to highlight
  if (chip == ChipAll && actions)
    for (auto& w : kPower) {
      const bool off = (w.p != Power::Lock && w.p != Power::SignOut && PowerRestricted()) || (w.p == Power::Hibernate && !CanHibernate());
      const int m = off ? -1 : PowerMatch(w, lq);
      const bool named = Lower(w.name).starts_with(lq);
      Result r{Kind::Power, w.name, w.sub, std::to_wstring(int(w.p)), nullptr, 0, named ? q.size() : 0};
      if (m == 0) out.insert(out.begin(), std::move(r));  // first, above the run row for shutdown.exe or logoff.exe: Enter runs it
      else if (m == 1) found.push_back({1, 1, std::move(r)});
    }
  if (chip == ChipAll || chip == ChipApps)
    for (auto& e : apps)
      if (int m = Match(e.name, lq, &at); m >= 0 && !Hidden(e.name)) {
        found.push_back({rank(e.name, m), 0, {Kind::App, e.name, L"Application", e.target, e.icon, at, marked(m)}, Boost(e, used)});
      }
  if ((chip == ChipAll || chip == ChipSettings) && withSettings)
    for (auto& s : kSettings) {
      int m = Match(s.name, lq, &at);
      Result r{Kind::Setting, s.name, std::wstring_view(s.uri).starts_with(L"ms-settings:") ? L"Settings" : L"Control Panel", s.uri, nullptr, at, marked(m)};
      if (const int w = m == 0 || m == 1 ? m : Match(s.words, lq, &at); w == 0 || w == 1) m = std::max(m == 0 ? 0 : 1, w);
      if (m >= 0 && !Hidden(s.name)) found.push_back({rank(s.name, m), 1, r});
    }
  if ((chip == ChipAll || chip == ChipSettings) && withSettings)
    for (auto& t : tasks)  // after the named pages above, which sort first among equals
      if (int m = Match(t.name, lq, &at); (m == 0 || m == 1) && !Hidden(t.name)) found.push_back({m, 1, {Kind::Setting, t.name, L"Control Panel", t.target, nullptr, at, q.size()}});
  if (chip == ChipAll || chip == ChipFiles)
    for (auto& f : files) {
      if (Hidden(f.name) || (!folders && f.sub == L"Folder")) continue;
      Result r = f;
      int m = Match(f.name, lq, &at);
      r.hit = at;
      r.hitLen = marked(m);
      if (m >= 0 || chip == ChipFiles) found.push_back({m != 0, 2, r});  // index hits on folder or content only under Files
    }
  // Files come from a slower worker and arrive after the apps are already on screen. They sort below every app and setting,
  // so a late arrival only appends rows and never moves the ones the user is looking at.
  std::stable_sort(found.begin(), found.end(), [](auto& x, auto& y) {
    return std::make_tuple(x.kind == 2, x.cls, x.kind, y.boost) < std::make_tuple(y.kind == 2, y.cls, y.kind, x.boost);
  });
  const size_t cap = 60 - (chip == ChipAll);  // the list scrolls; the web row is the 60th
  for (size_t i = 0; i < found.size() && out.size() < cap; ++i) out.push_back(std::move(found[i].r));
  if (chip == ChipAll)
    out.push_back({Kind::Web, L"Search the web for \"" + q + L"\"", L"Opens your browser", q});
  return out;
}

static constexpr wchar_t kAllTasks[] = L"shell:::{ED7BA470-8E54-465E-825C-99712043E01C}";

// Calls f(item, parsing name) for each Control Panel task until it returns true.
template <class F> static void EachTask(F&& f) {
  winrt::com_ptr<IShellItem> folder;
  winrt::com_ptr<IEnumShellItems> items;
  if (FAILED(SHCreateItemFromParsingName(kAllTasks, nullptr, IID_PPV_ARGS(folder.put()))) ||
      FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(items.put()))))
    return;
  for (winrt::com_ptr<IShellItem> item; items->Next(1, item.put(), nullptr) == S_OK; item = nullptr) {
    PWSTR id = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &id))) continue;
    const bool stop = f(item.get(), std::wstring(id));
    CoTaskMemFree(id);
    if (stop) return;
  }
}

std::vector<Entry> LoadTasks() {
  std::vector<Entry> out;
  EachTask([&](IShellItem* item, std::wstring id) {
    PWSTR name = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name))) out.push_back({name, std::move(id)});
    CoTaskMemFree(name);
    return false;
  });
  return out;
}

static void RunTask(std::wstring const& id) {
  EachTask([&](IShellItem* item, std::wstring const& its) {
    if (its != id) return false;
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (SUCCEEDED(SHGetIDListFromObject(item, &pidl))) {
      SHELLEXECUTEINFOW sei{sizeof sei};
      sei.fMask = SEE_MASK_INVOKEIDLIST;
      sei.lpIDList = pidl;
      sei.nShow = SW_SHOWNORMAL;
      ShellExecuteExW(&sei);
      CoTaskMemFree(pidl);
    }
    return true;
  });
}

// One command line argument: CommandLineToArgvW's rules for quotes and the backslashes before them.
static std::wstring Quote(std::wstring_view s) {
  std::wstring out = L"\"";
  size_t slashes = 0;
  for (wchar_t c : s) {
    if (c == L'"') out.append(slashes + 1, L'\\');
    slashes = c == L'\\' ? slashes + 1 : 0;
    out += c;
  }
  return out.append(slashes, L'\\') + L'"';
}

// Searches with the default browser's own engine: "? query" in Chromium browsers, -search in Firefox ones. Windows has no
// API for the engine itself. Without a browser exe (a Store browser), a Google address goes to whatever opens https.
static void SearchWeb(std::wstring const& q) {
  int web;
  {
    std::lock_guard l(s_opt.lock);
    web = s_opt.web;
  }
  if (web > 0) return Launch(kWebEngines[web] + UrlEncode(q));  // a named engine: its address in the default browser
  wchar_t exe[MAX_PATH];
  DWORD n = MAX_PATH;
  if (FAILED(AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, L"https", L"open", exe, &n)))
    return Launch(L"https://www.google.com/search?q=" + UrlEncode(q));
  std::wstring name = Lower(exe);
  name = name.substr(name.find_last_of(L'\\') + 1);
  bool gecko = false;
  for (auto g : {L"firefox.exe", L"librewolf.exe", L"waterfox.exe", L"floorp.exe", L"zen.exe"}) gecko |= name == g;
  const std::wstring args = gecko ? L"-search " + Quote(q) : Quote(L"? " + q);
  ShellExecuteW(nullptr, nullptr, exe, args.c_str(), nullptr, SW_SHOWNORMAL);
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
  } else if (r.kind == Kind::Web) {
    SearchWeb(r.target);
  } else if (r.kind == Kind::Power) {
    DoPower(Power(std::stoi(r.target)));
  } else if (r.kind == Kind::Run && !IsLocation(r.target)) {
    auto [file, args] = SplitCommand(r.target);
    SHELLEXECUTEINFOW sei{sizeof sei};
    sei.lpFile = file.c_str();
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);
  } else if (r.kind == Kind::Setting && r.target.starts_with(L"::")) {
    RunTask(r.target);
  } else {
    Launch(r.target);
  }
}

// ---- files: one worker thread, latest query wins

static bool Superseded();

// Most files show their type's icon, so one per extension is enough; programs, shortcuts, icons and folders have their own.
static Bitmap FileIcon(std::wstring const& path, IWICImagingFactory* wic, int px) {
  static std::map<std::wstring, Bitmap> byType;  // worker thread only; one small bitmap per extension seen
  const size_t dot = path.rfind(L'.'), slash = path.find_last_of(L"\\/");
  std::wstring type;
  if (dot != path.npos && (slash == path.npos || dot > slash)) type = Lower(path.substr(dot));
  const DWORD attr = GetFileAttributesW(path.c_str());
  const bool shared = !type.empty() && attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY) &&
                      !wcsstr(L" .exe .lnk .url .ico .cur .ani .scr .msc .appref-ms ", (L" " + type + L" ").c_str());
  if (shared)
    if (auto it = byType.find(type); it != byType.end()) return it->second;
  winrt::com_ptr<IShellItem> item;
  Bitmap icon;
  if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(item.put())))) icon = IconOf(wic, item.get(), px);
  if (shared && icon) byType[type] = icon;
  return icon;
}

// Index-free search for PCs that turn the Windows Search service off to save memory.
// Walks the user's folders breadth first on each query, so nothing stays in memory between searches.
static std::vector<Result> Walk(std::wstring const& lq, IWICImagingFactory* wic, int px) {
  std::vector<std::wstring> dirs;
  {
    std::lock_guard l(s_opt.lock);
    dirs = s_opt.dirs;
  }
  if (dirs.empty())
    for (auto id : {&FOLDERID_Desktop, &FOLDERID_Documents, &FOLDERID_Downloads, &FOLDERID_Pictures, &FOLDERID_Videos, &FOLDERID_Music}) {
      PWSTR p = nullptr;
      if (SUCCEEDED(SHGetKnownFolderPath(*id, 0, nullptr, &p))) dirs.push_back(p);
      CoTaskMemFree(p);
    }
  for (auto& d : dirs)
    while (d.size() > 3 && d.back() == L'\\') d.pop_back();  // "D:\Videos\" walks as "D:\Videos"
  struct Hit {
    int cls;
    std::wstring name, dir;
  };
  std::vector<Hit> hits;
  int starts = 0;
  const ULONGLONG deadline = GetTickCount64() + 400;  // shortcut: big folders get cut off after 400 ms, add a name cache if users miss files
  for (size_t i = 0; i < dirs.size() && starts < 40 && GetTickCount64() < deadline && !Superseded(); ++i) {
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
      if ((m == 0 || m == 1) && !Hidden(fd.cFileName)) hits.push_back({m, fd.cFileName, dirs[i]}), starts += m == 0;  // "contains" matches flood the list
    } while (FindNextFileW(h, &fd) && GetTickCount64() < deadline && !Superseded());  // one huge folder keeps to the budget too
    FindClose(h);
  }
  std::stable_sort(hits.begin(), hits.end(), [](auto& a, auto& b) { return a.cls < b.cls; });
  std::vector<Result> out;
  for (size_t i = 0; i < hits.size() && i < 40 && !Superseded(); ++i) {  // a newer query does not wait for old icons
    Result r{Kind::File, hits[i].name, L"", hits[i].dir + L"\\" + hits[i].name};
    r.sub = TypeOf(r.target);
    if (r.name.size() > 4 && !_wcsicmp(r.name.c_str() + r.name.size() - 4, L".lnk")) r.name.resize(r.name.size() - 4);  // Explorer hides it too
    r.icon = FileIcon(r.target, wic, px);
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
  std::wstring scope = L"SCOPE='file:'";
  {
    std::lock_guard l(s_opt.lock);
    for (size_t i = 0; i < s_opt.dirs.size(); ++i) {  // the user's folders only: file:C:/Users/me/Music
      std::wstring d = s_opt.dirs[i];
      std::replace(d.begin(), d.end(), L'\\', L'/');
      for (size_t at = 0; (at = d.find(L'\'', at)) != d.npos; at += 2) d.insert(at, 1, L'\'');
      scope = (i ? scope + L" OR SCOPE='file:" : L"(SCOPE='file:") + d + L"'" + (i + 1 == s_opt.dirs.size() ? L")" : L"");
    }
  }
  helper->put_QueryWhereRestrictions((L"AND " + scope + L" AND NOT System.Shell.SFGAOFlagsStrings = SOME ARRAY['superhidden'] AND System.Shell.OmitFromView!='true'").c_str());
  helper->put_QuerySorting(L"System.Search.Rank DESC");
  helper->put_QueryMaxResults(6);  // the loop below keeps 6
  LPWSTR sql = nullptr;
  if (FAILED(helper->GenerateSQLFromUserQuery(q.c_str(), &sql))) return out;  // the helper escapes the user's text
  ATL::CCommand<ATL::CDynamicStringAccessorW, ATL::CRowset> rows;
  HRESULT hr = rows.Open(session, sql);
  CoTaskMemFree(sql);
  if (FAILED(hr)) return out;
  for (hr = rows.MoveFirst(); hr == S_OK && out.size() < 6; hr = rows.MoveNext()) {
    auto text = [&](DBORDINAL col) { auto s = rows.GetString(col); return std::wstring(s ? s : L""); };
    Result r{Kind::File, text(1), L"", text(2)};
    r.sub = TypeOf(r.target);
    r.icon = FileIcon(r.target, wic, px);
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

// ---- self-check: `NeonStart.exe -selftest` returns the number of failed checks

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
  check(r.size() == 2 && r[0].name == L"Code Writer" && r[1].name == L"Visual Studio Code");  // name start first, no mid-word "Xcode"
  check(r.size() == 2 && r[1].hit == 14 && r[1].hitLen == 4 && r[0].sub == L"Application");
  std::vector<Entry> s{{L"Samples Viewer", L"a"}, {L"Spotify", L"b"}, {L"Steam", L"c"}, {L"Sticky Notes", L"d"}};
  r = Search(L"s", ChipApps, s, {});
  check(r.size() == 4 && r[0].name == L"Samples Viewer" && r[1].name == L"Spotify");  // equal matches keep the A to Z order of the list
  r = Search(L"s", ChipApps, s, {}, {{L"d", 0}, {L"c", 0}});  // opened from NeonStart first, newest on top
  check(r.size() == 4 && r[0].name == L"Sticky Notes" && r[1].name == L"Steam" && r[2].name == L"Samples Viewer");
  for (auto q : {L"vsc", L"vs code", L"visual code", L"viscode"}) {
    r = Search(q, ChipApps, apps, {});
    check(r.size() == 1 && r[0].name == L"Visual Studio Code" && r[0].hitLen == 0);
  }
  for (auto q : {L"vc", L"code visual", L"vi sual", L"isc", L"vscx"}) check(Search(q, ChipApps, apps, {}).empty());
  r = Search(L"display", ChipAll, apps, {}, {{L"", 0}});  // the whole name beats an app that only starts with it
  check(r.size() > 2 && r[0].name == L"Display" && r[0].kind == Kind::Setting && r[1].name == L"Display Fusion");
  r = Search(L"disp", ChipAll, apps, {});
  check(r.size() >= 3 && r[0].kind == Kind::App && r[1].kind == Kind::Setting && r.back().kind == Kind::Web);
  r = Search(L"2*21", ChipAll, apps, {});
  check(!r.empty() && r[0].kind == Kind::Calc && r[0].name == L"42");
  r = Search(L"wifi", ChipSettings, apps, {});
  check(r.size() == 1 && r[0].name == L"Wi-Fi" && r[0].hitLen == 0);
  std::vector<Entry> many(20, Entry{L"Code"});
  check(Search(L"code", ChipAll, many, {}).size() == 21);  // every match, then web
  check(Search(L"code", ChipApps, std::vector<Entry>(99, Entry{L"Code"}), {}).size() == 60);
  check(NameMatches(L"My Report.pdf", L" rep ") && !NameMatches(L"Prepare.txt", L"rep"));
  check(UrlEncode(L"a b&c") == L"a%20b%26c");
  check(Quote(L"a \"b\" c\\") == L"\"a \\\"b\\\" c\\\\\"");
  check(TypeOf(L"x\\clip.MP4") == L"Video" && TypeOf(L"x\\a.png") == L"Image" && TypeOf(L"x\\noext") == L"File");
  check(TypeOf(L"x\\a.c") == L"Code" && TypeOf(L"x\\a.cs") == L"Code" && TypeOf(L"C:\\Windows") == L"Folder");
  std::vector<Result> fs(3, Result{Kind::File, L"Shot.png", L"Image", L"x"});
  r = Search(L"s", ChipAll, std::vector<Entry>(5, Entry{L"Steam"}), fs);
  check(r.size() > 9 && r[4].kind == Kind::App && r[5].kind == Kind::Setting && r[r.size() - 4].kind == Kind::File &&
        r[r.size() - 2].kind == Kind::File && r.back().kind == Kind::Web);  // apps, settings, files, then web
  std::vector<Entry> tasks{{L"Adjust the appearance and performance of Windows", L"::t"}};
  r = Search(L"appearance", ChipSettings, apps, {}, {}, true, tasks);
  check(r.size() >= 2 && r.back().name == tasks[0].name && r.back().sub == L"Control Panel" && r.back().hit == 11);
  check(Search(L"appearance", ChipSettings, apps, {}, {}, false, tasks).empty());
  if (!PowerRestricted()) {  // a whole command word comes first; a partial one never beats an app
    r = Search(L"Shutdown", ChipAll, apps, {});
    check(!r.empty() && r[0].kind == Kind::Power && r[0].target == std::to_wstring(int(Power::ShutDown)));
    r = Search(L"sign", ChipAll, {{L"Signal", L"s"}}, {});
    check(r.size() >= 2 && r[0].kind == Kind::App &&
          std::any_of(r.begin(), r.end(), [](Result const& x) { return x.kind == Kind::Power && x.name == L"Sign out"; }));
    check(Search(L"reboot", ChipApps, apps, {}).empty());
  }
  return failed;
}

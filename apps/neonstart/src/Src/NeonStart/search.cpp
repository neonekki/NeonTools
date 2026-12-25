// Search: calculator, run commands, apps, Windows settings, files (Windows Search index) and web.
#include "neonstart.h"
#include <map>
#include <atlbase.h>
#include <atldbcli.h>
#include <searchapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <userenv.h>
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "userenv.lib")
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
    double v = 0;
    if (Eat(L'(')) {
      v = Sum();
      ok = ok && Eat(L')');
    } else {
      Skip();
      size_t start = i;
      while (i < s.size() && (iswdigit(s[i]) || s[i] == L'.')) ++i;
      std::wstring num(s.substr(start, i - start));
      wchar_t* end = nullptr;
      v = num.empty() ? 0 : wcstod(num.c_str(), &end);
      ok = ok && !num.empty() && !*end;
    }
    while (Eat(L'%')) v *= 0.01;
    return v;
  }
  double Power() {
    double v = Atom();
    if (Eat(L'^')) v = std::pow(v, Power());
    return v;
  }
  double Product() {
    double v = Power();
    for (;;) {
      if (Eat(L'*')) v *= Power();
      else if (Eat(L'/')) v /= Power();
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

static std::optional<double> Calc(std::wstring_view q, bool explicitMode = false) {
  if (q.empty() || q.size() > 200 || q.find_first_not_of(L"0123456789+-*/^%(). ") != q.npos) return std::nullopt;
  bool digit = false, op = false;  // needs an operator after a digit unless explicit '=' mode, so "42" alone stays a search
  for (wchar_t c : q) {
    if (iswdigit(c)) digit = true;
    else if (digit && wcschr(L"+-*/^%", c)) op = true;
  }
  if (!digit || (!explicitMode && !op)) return std::nullopt;
  Parser p{q};
  double v = p.Sum();
  p.Skip();
  if (!p.ok || p.i != q.size() || !std::isfinite(v)) return std::nullopt;
  return v;
}

ParsedQuery ParsePrefix(std::wstring_view query) {
  const size_t a = query.find_first_not_of(L' '), b = query.find_last_not_of(L' ');
  if (a == query.npos) return {};
  std::wstring_view q = query.substr(a, b - a + 1);
  Prefix p = Prefix::None;
  if (q[0] == L'>') p = Prefix::Run;
  else if (q[0] == L'=') p = Prefix::Calc;
  else if (q[0] == L'?') p = Prefix::Web;
  else if (q[0] == L'/') p = Prefix::Files;
  else if (q[0] == L':') p = Prefix::Settings;
  else return {Prefix::None, q};
  q.remove_prefix(1);
  while (!q.empty() && q.front() == L' ') q.remove_prefix(1);
  return {p, q};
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

// Hashes of the program names on PATH, made by the load thread: SearchPathW took 3 ms of the UI thread for each letter typed.
static struct {
  std::mutex lock;
  std::vector<size_t> names;  // sorted
  size_t state = 0;           // hash of the PATH folders and their times when names was made
} s_commands;
static size_t Stem(std::wstring name) {
  CharLowerBuffW(name.data(), DWORD(name.size()));
  if (name.ends_with(L".exe") || name.ends_with(L".msc") || name.ends_with(L".cpl")) name.resize(name.size() - 4);
  return std::hash<std::wstring>{}(name);
}
// The PATH of a new sign-in: this process keeps the one it was started with, without the folders installers added since.
static void RefreshPath() {
  HANDLE token;
  void* block = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &token)) return;
  if (CreateEnvironmentBlock(&block, token, FALSE)) {
    for (auto e = static_cast<wchar_t const*>(block); *e; e += wcslen(e) + 1)
      if (!_wcsnicmp(e, L"PATH=", 5)) SetEnvironmentVariableW(L"PATH", e + 5);  // programs started from the menu get it too
    DestroyEnvironmentBlock(block);
  }
  CloseHandle(token);
}
void LoadCommands() {
  RefreshPath();
  std::wstring path(32767, L'\0');
  path.resize(GetEnvironmentVariableW(L"PATH", path.data(), DWORD(path.size())));
  wchar_t dir[MAX_PATH];
  if (GetSystemDirectoryW(dir, MAX_PATH)) path = std::wstring(dir) + L";" + path;
  if (GetWindowsDirectoryW(dir, MAX_PATH)) path = std::wstring(dir) + L";" + path;
  std::vector<std::wstring> dirs;
  std::wstring state = path;  // the folders and when each last changed
  for (size_t i = 0; i < path.size();) {
    const size_t end = std::min(path.find(L';', i), path.size());
    std::wstring in = path.substr(i, end - i);
    i = end + 1;
    std::erase(in, L'"');
    if (in.empty()) continue;
    FILETIME changed{};
    const HANDLE h = CreateFileW(in.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_BACKUP_SEMANTICS, nullptr);  // opened, so a link gives its target's time
    if (h == INVALID_HANDLE_VALUE) continue;
    GetFileTime(h, nullptr, nullptr, &changed);
    CloseHandle(h);
    state += L"|" + std::to_wstring(uint64_t(changed.dwHighDateTime) << 32 | changed.dwLowDateTime);
    dirs.push_back(std::move(in));
  }
  const size_t now = std::hash<std::wstring>{}(state);
  {
    std::lock_guard l(s_commands.lock);
    if (now == s_commands.state) return;
  }
  std::vector<size_t> names;
  for (auto& in : dirs) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((in + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) continue;
    do {
      const size_t n = wcslen(fd.cFileName);
      if (n > 4)
        for (auto ext : {L".exe", L".msc", L".cpl"})
          if (!_wcsicmp(fd.cFileName + n - 4, ext)) names.push_back(Stem(fd.cFileName));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  std::ranges::sort(names);
  names.erase(std::unique(names.begin(), names.end()), names.end());
  names.shrink_to_fit();
  std::lock_guard l(s_commands.lock);
  s_commands.names = std::move(names), s_commands.state = now;
}

static std::wstring Lower(std::wstring_view s);
enum class Cmd { None, Console, Program };  // Console: prints and exits when started alone (git, env, clip)
static Cmd IsCommand(std::wstring_view q) {  // first word is a program on PATH: cmd, regedit, services.msc
  static std::wstring last;  // main thread only
  static Cmd answer = Cmd::None;
  auto file = SplitCommand(q).first;
  if (file == last) return answer;
  last = std::move(file);
  answer = Cmd::None;
  const size_t dot = last.rfind(L'.');
  const std::wstring ext = dot == last.npos ? L"" : Lower(std::wstring_view(last).substr(dot));
  // A plain name: PATH is only walked when the list of its programs has it. The list lacks the likes of npm.cmd and more.com.
  if (last.find_first_of(L"\\/") == last.npos && (ext.empty() || ext == L".exe" || ext == L".msc" || ext == L".cpl")) {
    std::lock_guard l(s_commands.lock);
    if (!s_commands.names.empty() && !std::ranges::binary_search(s_commands.names, Stem(last))) return answer;
  }
  wchar_t found[MAX_PATH];
  for (wchar_t const* ext : {L".exe", L".msc", L".cpl"})
    if (const DWORD n = SearchPathW(nullptr, last.c_str(), ext, MAX_PATH, found, nullptr); n && n < MAX_PATH) {
      for (auto shell : {L"cmd", L"powershell", L"pwsh", L"wsl", L"diskpart"})  // console programs people do open alone
        if (!_wcsicmp(last.c_str(), shell)) return answer = Cmd::Program;
      const DWORD_PTR type = SHGetFileInfoW(found, 0, nullptr, 0, SHGFI_EXETYPE);  // the high word is 0 for a console program
      return answer = LOWORD(type) == 0x4550 && !HIWORD(type) ? Cmd::Console : Cmd::Program;
    }
  return Cmd::None;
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
  unsigned version = 0;  // raised by each change, so the file worker drops hits found under the old options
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
  ++s_opt.version;
  s_opt.hide = SplitList(s.hide), s_opt.dirs = SplitList(s.locations);
}

static bool Hidden(std::wstring_view name) {  // matches a hide pattern such as *.log; main thread and worker both call it
  std::lock_guard l(s_opt.lock);
  if (s_opt.hide.empty()) return false;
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
  bool ascii = true;  // nearly every name: skips the locale tables
  for (wchar_t& c : out) {
    if (c >= 128) ascii = false;
    else if (c >= L'A' && c <= L'Z') c += 32;
  }
  if (!ascii) LCMapStringEx(LOCALE_NAME_USER_DEFAULT, LCMAP_LOWERCASE, s.data(), int(s.size()), out.data(), int(out.size()), nullptr, nullptr, 0);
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

// One typo away from the start of a word: a wrong, missing, extra or swapped letter after the first ("discrod", "thorum").
static bool Typo(std::wstring_view name, std::wstring_view q) {
  if (q.size() < 4) return false;
  const std::wstring low = Lower(name);
  for (size_t w = 0; w < low.size(); ++w) {
    if (!iswalnum(low[w]) || (w && iswalnum(low[w - 1]))) continue;
    const std::wstring_view n = std::wstring_view(low).substr(w);
    size_t i = 0;
    while (i < q.size() && i < n.size() && q[i] == n[i]) ++i;
    if (!i || i == q.size() || i == n.size()) continue;
    const auto a = q.substr(i), b = n.substr(i);
    if (b.substr(1).starts_with(a)) return true;  // a letter is missing
    if (a.size() == 1 && q.size() < 6) continue;  // only the last letter is off: "docu" is not a mistyped "docker"
    if (b.substr(1).starts_with(a.substr(1)) || b.starts_with(a.substr(1)) ||
        (a.size() > 1 && b.size() > 1 && a[0] == b[1] && a[1] == b[0] && b.substr(2).starts_with(a.substr(2))))
      return true;
  }
  return false;
}

// Uninstallers, manuals and web links that installers leave in the Start menu. They rank low until their own word is typed.
static bool Clutter(Entry const& e, std::wstring_view lq) {
  const std::wstring n = Lower(e.name), file = Lower(e.target);
  for (auto ext : {L".html", L".htm", L".chm", L".txt", L".pdf"})
    if (file.ends_with(ext)) return true;
  for (std::wstring_view word : {L"uninstall", L"help", L"documentation", L"docs", L"manual", L"faq", L"readme", L"release notes", L"changelog",
                                 L"revision history", L"license", L"website", L"support", L"setup -"}) {
    const size_t at = n.find(word);
    if (at == n.npos || (at && iswalnum(n[at - 1]))) continue;
    if (lq.size() < 3 || lq.find(word.substr(0, std::min<size_t>(3, word.size()))) == lq.npos) return true;
  }
  return false;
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

// 0 to 300: opened from NeonStart (newest highest), or started often by any means.
static int Boost(Entry const& e, std::vector<std::pair<std::wstring, uint64_t>> const& used) {
  for (size_t i = 0; i < used.size(); ++i)
    if (used[i].first == e.target) return std::max(e.use, 250 - 5 * int(i));
  return e.use;
}

std::vector<Result> Search(std::wstring_view query, Chip chip, std::vector<Entry> const& apps, std::vector<Result> const& files,
                           std::vector<std::pair<std::wstring, uint64_t>> const& used, bool withSettings, std::vector<Entry> const& tasks) {
  const ParsedQuery parsed = ParsePrefix(query);
  const std::wstring q(parsed.body), lq = Lower(q);
  std::vector<Result> out;
  if (parsed.prefix == Prefix::None && q.empty()) return out;
  bool commands, actions, folders;
  {
    std::lock_guard l(s_opt.lock);
    commands = s_opt.commands, actions = s_opt.actions, folders = s_opt.folders;
  }
  // Command bar prefixes (> Run, = Calc, ? Web, / Files, : Settings & Power)
  if (parsed.prefix == Prefix::Run) {
    if (!q.empty()) out.push_back({Kind::Run, q, L"Run command", q});
    else {
      for (auto const& [cmd, desc] : {std::pair{L"wt", L"Windows Terminal"}, {L"powershell", L"Windows PowerShell"},
                                      {L"cmd", L"Command Prompt"}, {L"regedit", L"Registry Editor"}, {L"taskmgr", L"Task Manager"}})
        out.push_back({Kind::Run, cmd, desc, cmd});
    }
    return out;
  }
  if (parsed.prefix == Prefix::Calc) {
    if (auto v = Calc(q, true)) out.push_back({Kind::Calc, Number(*v), q, Number(*v)});
    return out;
  }
  if (parsed.prefix == Prefix::Web) {
    if (!q.empty()) out.push_back({Kind::Web, L"Search the web for \"" + q + L"\"", L"Opens your browser", q});
    return out;
  }
  if (parsed.prefix == Prefix::Files) chip = ChipFiles;
  if (parsed.prefix == Prefix::Settings) chip = ChipSettings;
  if (q.empty()) {
    if (parsed.prefix == Prefix::Settings) {
      if (actions)
        for (auto& w : kPower)
          if ((w.p == Power::Lock || w.p == Power::SignOut || !PowerRestricted()) && (w.p != Power::Hibernate || CanHibernate()))
            out.push_back({Kind::Power, w.name, w.sub, std::to_wstring(int(w.p))});
      if (withSettings)
        for (size_t i = 0; i < 6 && i < std::size(kSettings); ++i)
          out.push_back({Kind::Setting, kSettings[i].name, L"Settings", kSettings[i].uri});
    }
    return out;
  }
  if (chip == ChipAll) {
    if (auto v = Calc(q)) out.push_back({Kind::Calc, Number(*v), L"Calculator \x2022 Enter copies the result", Number(*v)});
    else if (commands && IsLocation(q)) out.push_back({Kind::Run, q, L"Run command", q});
  }
  // Apps: the whole name 1000, its start 600, a later word 450, the starts of several words 250, a typo 150, plus up to 300 for
  // use. So an app in daily use passes an unused one that only matches better, and nothing passes the whole name.
  // Settings sit a little below apps in each step. Files keep their own order below everything.
  struct Candidate {
    int score;
    Result r;
  };
  std::vector<Candidate> found;
  const bool all = chip == ChipAll;
  if (all && commands && out.empty())  // below an app whose name starts with it: "calc" is Calculator, "git" is Git Bash
    if (const Cmd c = IsCommand(q); c != Cmd::None) found.push_back({c == Cmd::Program || q.find(L' ') != q.npos ? 590 : 100, {Kind::Run, q, L"Run command", q}});
  size_t at = 0;
  auto score = [&](std::wstring_view name, int m) { return m == 0 ? name.size() == q.size() ? 1000 : 600 : m == 1 ? 450 : 250; };
  auto marked = [&](int m) { return m == 0 || m == 1 ? q.size() : 0; };  // several word starts have no single span to highlight
  if ((chip == ChipAll || parsed.prefix == Prefix::Settings) && actions)
    for (auto& w : kPower) {
      const int m = PowerMatch(w, lq);
      if (m < 0 || (w.p != Power::Lock && w.p != Power::SignOut && PowerRestricted()) || (w.p == Power::Hibernate && !CanHibernate())) continue;
      const bool named = Lower(w.name).starts_with(lq);
      Result r{Kind::Power, w.name, w.sub, std::to_wstring(int(w.p)), nullptr, 0, named ? q.size() : 0};
      if (m == 0) out.insert(out.begin(), std::move(r));  // first, above the run row for shutdown.exe or logoff.exe: Enter runs it
      else if (m == 1) found.push_back({parsed.prefix == Prefix::Settings ? 520 : 50, std::move(r)});  // under every app and setting unless in ':' system mode
    }
  if (chip == ChipAll || chip == ChipApps)
    for (auto& e : apps)
      if (int m = Match(e.name, lq, &at); m >= 0 && !Hidden(e.name)) {
        int base = score(e.name, m);
        // Windows' own tools (Services, Component Services): under the apps the user installed
        if (base < 1000 && (e.target.find(L"{1AC14E77-") != e.target.npos || e.target.find(L"{D65231B0-") != e.target.npos)) base -= 40;
        found.push_back({base == 1000 ? base : std::max(60, base + Boost(e, used) - (Clutter(e, lq) ? 250 : 0)), {Kind::App, e.name, L"Application", e.target, e.icon, at, marked(m)}});
      }
  if ((chip == ChipAll || chip == ChipSettings) && withSettings)
    for (auto& s : kSettings) {
      int m = Match(s.name, lq, &at);
      Result r{Kind::Setting, s.name, std::wstring_view(s.uri).starts_with(L"ms-settings:") ? L"Settings" : L"Control Panel", s.uri, nullptr, at, marked(m)};
      int points = m < 0 ? 0 : score(s.name, m) - (m == 0 && !s.name[q.size()] ? 10 : 50);
      if ((m < 0 || m == 2) && (!all || q.size() > 2))  // its other words: under All not for 1 or 2 letters, which match half the list
        if (const int w = Match(s.words, lq, &at); w == 0 || w == 1) m = 1, points = 300;
      if (m < 0 && lq.find(L' ') != lq.npos) {  // the words in any order, from its name and other words: "mouse speed"
        bool every = true;
        for (size_t i = 0; every && i < lq.size();) {
          const size_t end = std::min(lq.find(L' ', i), lq.size());
          size_t p;
          auto hit = [&](wchar_t const* in) { const int c = Match(in, lq.substr(i, end - i), &p); return c == 0 || c == 1; };
          every = end == i || hit(s.name) || hit(s.words);
          i = end + 1;
        }
        if (every) m = 1, points = 300, r.hitLen = 0;
      }
      if (all && m == 1 && q.size() < 2) continue;
      if (m >= 0 && !Hidden(s.name)) found.push_back({points, r});
    }
  if ((chip == ChipSettings || (all && q.size() > 2)) && withSettings)
    for (auto& t : tasks)  // long sentences, so 1 or 2 letters say nothing about them; skipped when an app or page has the same name
      if (int m = Match(t.name, lq, &at); (m == 0 || m == 1) && !Hidden(t.name) &&
                                          std::ranges::none_of(found, [&](Candidate const& c) { return !_wcsicmp(c.r.name.c_str(), t.name.c_str()); }))
        found.push_back({m == 0 ? 500 : 290, {Kind::Setting, t.name, L"Control Panel", t.target, nullptr, at, q.size()}});
  if (std::ranges::none_of(found, [](Candidate const& c) { return c.r.kind == Kind::App || c.r.kind == Kind::Setting || c.r.kind == Kind::Run; })) {  // nothing fits: allow a typo
    if (all || chip == ChipApps)
      for (auto& e : apps)
        if (!Hidden(e.name) && Typo(e.name, lq)) found.push_back({150 + Boost(e, used) - (Clutter(e, lq) ? 100 : 0), {Kind::App, e.name, L"Application", e.target, e.icon}});
    if ((all || chip == ChipSettings) && withSettings)
      for (auto& s : kSettings)
        if (!Hidden(s.name) && Typo(s.name, lq)) found.push_back({140, {Kind::Setting, s.name, std::wstring_view(s.uri).starts_with(L"ms-settings:") ? L"Settings" : L"Control Panel", s.uri}});
  }
  if (chip == ChipAll || chip == ChipFiles)
    for (auto& f : files) {
      if (Hidden(f.name) || (!folders && f.sub == L"Folder")) continue;
      Result r = f;
      int m = Match(f.name, lq, &at);
      r.hit = at;
      r.hitLen = marked(m);
      if (m >= 0 || chip == ChipFiles) found.push_back({m == 0, r});  // index hits on folder or content only under Files
    }
  // Files come from a slower worker and arrive after the apps are already on screen. They sort below every app and setting,
  // so a late arrival only appends rows and never moves the ones the user is looking at.
  std::stable_sort(found.begin(), found.end(), [](auto& x, auto& y) {
    const bool fx = x.r.kind == Kind::File, fy = y.r.kind == Kind::File;
    return fx != fy ? fy : x.score > y.score;
  });
  if (all) {  // the best 6 settings; the Settings filter lists the rest
    int settings = 0;
    std::erase_if(found, [&](Candidate const& c) { return c.r.kind == Kind::Setting && ++settings > 6; });
  }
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

void CopyClipboardText(std::wstring const& text) {
  if (!OpenClipboard(nullptr)) return;
  EmptyClipboard();
  const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
    memcpy(GlobalLock(mem), text.c_str(), bytes);
    GlobalUnlock(mem);
    if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
  }
  CloseClipboard();
}

void Run(Result const& r) {
  if (r.kind == Kind::Calc) {  // Enter copies the result
    CopyClipboardText(r.target);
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
  const DWORD attr = GetFileAttributesW(path.c_str());
  const bool dir = attr != INVALID_FILE_ATTRIBUTES && attr & FILE_ATTRIBUTE_DIRECTORY;
  if (dir) type = attr & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM) ? L"" : L"\\";  // those two mark a folder with its own icon
  else if (dot != path.npos && (slash == path.npos || dot > slash)) type = Lower(path.substr(dot));
  const bool shared = !type.empty() && attr != INVALID_FILE_ATTRIBUTES &&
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
// Walks the user's folders breadth first. A word that only gets longer filters the hits of a finished walk, as each of its
// matches also matched the shorter one. The hits go when the search box empties, so nothing stays in memory between searches.
struct Hit {
  int cls;
  std::wstring name, dir;
  uint64_t time;  // last write
};
static struct {
  std::wstring lq;
  std::vector<Hit> hits;
  bool whole = false;  // the walk saw every folder
  unsigned version = 0;
} s_last;  // worker thread only
static std::vector<Result> Walk(std::wstring const& lq, IWICImagingFactory* wic, int px) {
  std::vector<std::wstring> dirs;
  {
    std::lock_guard l(s_opt.lock);
    dirs = s_opt.dirs;
    if (s_last.version != s_opt.version) s_last = {.version = s_opt.version};
  }
  auto& hits = s_last.hits;
  if (s_last.whole && lq.starts_with(s_last.lq)) {
    std::erase_if(hits, [&](Hit& h) {
      size_t at;
      h.cls = Match(h.name, lq, &at);
      return h.cls != 0 && h.cls != 1;
    });
    dirs.clear();
  } else if (hits.clear(), s_last.whole = false; dirs.empty())
    for (auto id : {&FOLDERID_Desktop, &FOLDERID_Documents, &FOLDERID_Downloads, &FOLDERID_Pictures, &FOLDERID_Videos, &FOLDERID_Music}) {
      PWSTR p = nullptr;
      if (SUCCEEDED(SHGetKnownFolderPath(*id, 0, nullptr, &p))) dirs.push_back(p);
      CoTaskMemFree(p);
    }
  for (auto& d : dirs)
    while (d.size() > 3 && d.back() == L'\\') d.pop_back();  // "D:\Videos\" walks as "D:\Videos"
  int starts = 0;
  bool cut = false;
  const ULONGLONG deadline = GetTickCount64() + 400;  // shortcut: big folders get cut off after 400 ms, add a name cache if users miss files
  for (size_t i = 0; i < dirs.size() && !cut; ++i) {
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
      if ((m == 0 || m == 1) && !Hidden(fd.cFileName)) hits.push_back({m, fd.cFileName, dirs[i], uint64_t(fd.ftLastWriteTime.dwHighDateTime) << 32 | fd.ftLastWriteTime.dwLowDateTime}), starts += m == 0;  // "contains" matches flood the list
      cut = GetTickCount64() >= deadline || Superseded();  // one huge folder keeps to the budget too
    } while (!cut && FindNextFileW(h, &fd));
    FindClose(h);
    cut = cut || starts >= 40;
  }
  if (!dirs.empty()) s_last.whole = !cut;
  s_last.lq = lq;
  std::stable_sort(hits.begin(), hits.end(), [](auto& a, auto& b) { return std::tie(a.cls, b.time) < std::tie(b.cls, a.time); });  // newest first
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
  const ParsedQuery parsed = ParsePrefix(query);
  if (parsed.prefix != Prefix::None && parsed.prefix != Prefix::Files) query.clear();
  else query = std::wstring(parsed.body);
  {
    std::lock_guard l(s_files.lock);
    if (query.empty() && !s_files.started) return;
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
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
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
      if (q.empty()) {
        s_last = {};
        continue;
      }
      Sleep(60);  // lets fast typing replace the query before the index is asked
      if (Superseded()) continue;
      auto results = std::make_unique<std::vector<Result>>(QueryIndex(q, wic.get(), px));
      if (Superseded()) continue;
      if (PostMessageW(hwnd, msg, gen, LPARAM(results.get()))) results.release();
    }
  }).detach();
}

// ---- self-check: `NeonStart.exe -selftest` returns the number of failed checks

int SelfCheck() {
  int failed = 0;
  int n = 0;
  auto check = [&](bool ok) {
    ++n;
    if (!ok) ++failed, LOG(L"self-check %d failed", n);
  };
  auto calc = [](wchar_t const* q) { return Calc(q).value_or(-12345); };
  check(calc(L"2+3*4") == 14);
  const uint32_t folder[] = {0xffffcc00, 0xffffcc00, 0xffffcc00, 0xff0066ff, 0xff808080, 0x00000000}, gray[] = {0xff808080, 0xffffffff, 0x40400000};
  check(Dominant(folder, 6) == 0xffcc00);  // the larger color, not a mix
  check(Dominant(gray, 3) == 0 && Dominant(gray, 0) == 0);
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
  for (auto q : {L"vc", L"code visual", L"isc", L"vscx"}) check(Search(q, ChipApps, apps, {}).empty());
  r = Search(L"display", ChipAll, apps, {}, {{L"", 0}});  // the whole name beats an app that only starts with it
  check(r.size() > 2 && r[0].name == L"Display" && r[0].kind == Kind::Setting && r[1].name == L"Display Fusion");
  r = Search(L"disp", ChipAll, apps, {});
  check(r.size() >= 3 && r[0].kind == Kind::App && r[1].kind == Kind::Setting && r.back().kind == Kind::Web);
  s = {{L"Setup - Restore", L"a"}, {L"Steam", L"b"}, {L"Sunbird", L"c"}, {L"Uninstall Steam", L"d"}, {L"Calculator", L"e"}, {L"Git Bash", L"f"}, {L"Discord", L"g"}};
  s[2].use = 200;
  r = Search(L"s", ChipAll, s, {});  // used apps first, setup leftovers after the real ones
  check(r.size() > 3 && r[0].name == L"Sunbird" && r[1].name == L"Steam" && r[2].kind == Kind::Setting);
  r = Search(L"steam", ChipApps, s, {});
  check(r.size() == 2 && r[0].name == L"Steam");
  r = Search(L"uninst", ChipApps, s, {});
  check(r.size() == 1 && r[0].name == L"Uninstall Steam");
  r = Search(L"calc", ChipAll, s, {});  // the app before calc.exe
  check(r.size() > 1 && r[0].name == L"Calculator");
  r = Search(L"cmd", ChipAll, {{L"Git CMD", L"a"}}, {});
  check(r.size() > 1 && r[0].kind == Kind::Run && r[1].name == L"Git CMD");
  for (auto q : {L"discrod", L"dicord", L"discoord", L"disxord"}) {
    r = Search(q, ChipAll, s, {});
    check(r.size() == 2 && r[0].name == L"Discord" && r[0].hitLen == 0);
  }
  for (auto q : {L"disk", L"disx", L"discx"}) check(Search(q, ChipApps, {{L"Discord", L"a"}}, {}).empty());  // short, and only the last letter is off
  check(Search(L"ping", ChipAll, {{L"Pinta", L"a"}}, {})[0].kind == Kind::Run && IsCommand(L"more.com") != Cmd::None);
  SetEnvironmentVariableW(L"PATH", L"");
  LoadCommands();  // brings PATH back from the registry and lists its programs
  check(GetEnvironmentVariableW(L"PATH", nullptr, 0) > 1 && s_commands.names.size() > 100);
  check(IsCommand(L"cmd") == Cmd::Program && IsCommand(L"services.msc") == Cmd::Program && IsCommand(L"nosuchprogram") == Cmd::None);
  Settings hidden;
  hidden.hide = L"Disc*";
  SetSearchOptions(hidden);
  check(Search(L"disc", ChipApps, s, {}).empty());  // the hidden app is no typo match either
  SetSearchOptions({});
  check(Search(L"dxx", ChipApps, s, {}).empty() && Search(L"xiscord", ChipApps, s, {}).empty());
  r = Search(L"2*21", ChipAll, apps, {});
  check(!r.empty() && r[0].kind == Kind::Calc && r[0].name == L"42");
  r = Search(L"speed mouse", ChipSettings, apps, {});  // words in any order
  check(!r.empty() && r[0].name == L"Mouse");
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
  {  // file walk: newest first, a longer word filters the last walk's hits, a shorter one walks again
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    if (auto wic = winrt::try_create_instance<IWICImagingFactory>(CLSID_WICImagingFactory)) {
      wchar_t temp[MAX_PATH];
      GetTempPathW(MAX_PATH, temp);
      const std::wstring dir = std::wstring(temp) + L"NeonStartCheck" + std::to_wstring(GetCurrentProcessId()), files[] = {L"\\report old.txt", L"\\report new.txt", L"\\repair.txt", L"\\sub\\report deep.txt"};
      CreateDirectoryW(dir.c_str(), nullptr), CreateDirectoryW((dir + L"\\sub").c_str(), nullptr);
      for (int i = 0; i < 4; ++i) {
        HANDLE h = CreateFileW((dir + files[i]).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        const FILETIME ft{0, DWORD(31'000'000 + (i == 1 ? 9 : i))};
        SetFileTime(h, nullptr, nullptr, &ft);
        CloseHandle(h);
      }
      Settings only;
      only.locations = dir;
      SetSearchOptions(only);
      r = Walk(L"rep", wic.get(), 16);
      check(r.size() == 4 && r[0].name == L"report new.txt" && r[1].name == L"report deep.txt" && r[3].name == L"report old.txt" && s_last.whole);
      DeleteFileW((dir + files[0]).c_str());
      check(Walk(L"repo", wic.get(), 16).size() == 3 && Walk(L"report d", wic.get(), 16).size() == 1);
      check(Walk(L"rep", wic.get(), 16).size() == 3);
      only.hide = L"*deep*";
      SetSearchOptions(only);
      check(Walk(L"repo", wic.get(), 16).size() == 1);  // changed options: walked again
      for (auto& f : files) DeleteFileW((dir + f).c_str());
      RemoveDirectoryW((dir + L"\\sub").c_str()), RemoveDirectoryW(dir.c_str());
      SetSearchOptions({});
      s_last = {};
    }
    if (com) CoUninitialize();
  }
  if (!PowerRestricted()) {  // a whole command word comes first; a partial one never beats an app
    r = Search(L"Shutdown", ChipAll, apps, {});
    check(!r.empty() && r[0].kind == Kind::Power && r[0].target == std::to_wstring(int(Power::ShutDown)));
    r = Search(L"sign", ChipAll, {{L"Signal", L"s"}}, {});
    check(r.size() >= 2 && r[0].kind == Kind::App &&
          std::any_of(r.begin(), r.end(), [](Result const& x) { return x.kind == Kind::Power && x.name == L"Sign out"; }));
    check(Search(L"reboot", ChipApps, apps, {}).empty());
  }
  // Command bar prefixes and extended calculator operators
  check(calc(L"2^10") == 1024 && calc(L"200*15%") == 30);
  check(ParsePrefix(L">ipconfig /all").prefix == Prefix::Run && ParsePrefix(L">ipconfig /all").body == L"ipconfig /all");
  check(ParsePrefix(L"=42").prefix == Prefix::Calc && ParsePrefix(L"?rust").prefix == Prefix::Web);
  r = Search(L"=42", ChipAll, apps, {});
  check(r.size() == 1 && r[0].kind == Kind::Calc && r[0].name == L"42");
  r = Search(L">echo hi", ChipAll, apps, {});
  check(r.size() == 1 && r[0].kind == Kind::Run && r[0].target == L"echo hi");
  r = Search(L"?neon", ChipAll, apps, {});
  check(r.size() == 1 && r[0].kind == Kind::Web && r[0].target == L"neon");
  r = Search(L":display", ChipAll, apps, {});
  check(!r.empty() && r[0].kind == Kind::Setting && r[0].name == L"Display");
  return failed;
}

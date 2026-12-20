// Settings, pins and folders in %LOCALAPPDATA%\PicoStart\settings.json.
#include "picostart.h"
#include <shlobj.h>
#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>

using json = nlohmann::json;
constexpr int kVersion = 4;  // 2: search bar on top became the default; 3: 3 animation styles

static std::string Utf8(std::wstring const& s) {
  std::string out(WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr), '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), out.data(), int(out.size()), nullptr, nullptr);
  return out;
}
static std::wstring Wide(std::string const& s) {
  std::wstring out(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), int(out.size()));
  return out;
}

static std::wstring Folder() {
  PWSTR p = nullptr;
  std::wstring dir;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) dir = std::wstring(p) + L"\\PicoStart";
  CoTaskMemFree(p);
  return dir;
}

Settings LoadSettings() {
  Settings s;
  const std::wstring dir = Folder(), file = dir + L"\\settings.json";
  std::ifstream in(file, std::ios::binary);
  if (dir.empty() || !in) return s;  // first run
  try {
    const json j = json::parse(in);
    in.close();
    s.theme = std::clamp(j.value("theme", 0), 0, 4);
    s.accent = j.value("accent", s.accent) & 0xffffff;
    s.winAccent = j.value("windowsAccent", false);
    s.custom = j.value("customColor", s.custom) & 0xffffff;
    if (s.accent == 0x60cdff) s.accent = 0x3dc4ff;  // the old "Windows blue", now the Start logo's blue
    s.backdrop = std::clamp(j.value("backdrop", j.value("transparency", true) ? 0 : 3), 0, 3);
    // older settings: an Animations switch and Calm (0) or Bouncy (1)
    const int old = !j.value("animations", true) ? 0 : j.value("animationStyle", 0) + 1;
    s.anim = std::clamp(j.value("motion", old), 0, 5);
    if (j.value("version", 1) < 3) {  // Calm is now Snappy; Bouncy, Pop and Jelly are Springy
      static constexpr int kNow[] = {0, 1, 2, 2, 3, 2};
      s.anim = kNow[s.anim];
    }
    s.anim = std::min(s.anim, 3);
    s.mostUsed = j.value("version", 1) >= 4 && j.value("mostUsed", false);  // off by default since 4, also over a saved on
    s.compact = j.value("compact", false);
    s.underline = j.value("searchLine", true);
    s.layout = std::clamp(j.value("layout", 0), 0, 1);
    s.zoom = std::clamp(j.value("menuSize", 100), 80, 125);
    s.recent = j.value("showRecent", true);
    s.top = j.value("version", 1) < 2 || j.value("searchOnTop", true);  // version 1 saved the old bottom default: move it to the top once
    const bool all = j.value("allPowerButtons", false);  // older settings: all or one menu button
    const json pw = j.value("powerButtons", json::object());
    s.pLock = pw.value("lock", all), s.pSignOut = pw.value("signOut", all), s.pSleep = pw.value("sleep", all);
    s.pHibernate = pw.value("hibernate", false), s.pRestart = pw.value("restart", all), s.pShutDown = pw.value("shutDown", all);
    s.files = j.value("searchFiles", true);
    s.settings = j.value("searchSettings", true);
    s.enabled = j.value("enabled", false);
    if (j.contains("used"))
      for (auto const& u : j.at("used")) s.used.push_back({Wide(u.at("app").get<std::string>()), u.at("at").get<uint64_t>()});
    if (j.contains("pins")) {
      s.hasPins = true;
      for (auto const& p : j.at("pins")) {
        Pin pin{Wide(p.value("folder", std::string()))};
        for (auto const& a : p.at("apps")) pin.apps.push_back(Wide(a.get<std::string>()));
        if (!pin.apps.empty()) s.pins.push_back(std::move(pin));
      }
    }
  } catch (std::exception const&) {  // damaged: keep a copy for the user, start again from defaults
    in.close();
    MoveFileExW(file.c_str(), (dir + L"\\settings.json.bak").c_str(), MOVEFILE_REPLACE_EXISTING);
    return Settings{};
  }
  return s;
}

void SaveSettings(Settings const& s) {
  json pins = json::array();
  for (auto const& p : s.pins) {
    json apps = json::array();
    for (auto const& a : p.apps) apps.push_back(Utf8(a));
    json pin{{"apps", apps}};
    if (!p.folder.empty()) pin["folder"] = Utf8(p.folder);
    pins.push_back(pin);
  }
  json j{{"version", kVersion},          {"theme", s.theme},           {"accent", s.accent},
               {"customColor", s.custom},      {"backdrop", s.backdrop},    {"motion", s.anim}, {"windowsAccent", s.winAccent}, {"compact", s.compact}, {"layout", s.layout}, {"menuSize", s.zoom},
               {"showRecent", s.recent},       {"searchOnTop", s.top},       {"powerButtons", {{"lock", s.pLock}, {"signOut", s.pSignOut}, {"sleep", s.pSleep}, {"hibernate", s.pHibernate}, {"restart", s.pRestart}, {"shutDown", s.pShutDown}}},
               {"searchFiles", s.files},       {"searchSettings", s.settings}, {"enabled", s.enabled},
               {"searchLine", s.underline}, {"mostUsed", s.mostUsed}};
  if (s.hasPins) j["pins"] = pins;  // no "pins" key: the first start adds the first-run pins (the installer saves before that)
  json used = json::array();
  for (auto const& [app, at] : s.used) used.push_back({{"app", Utf8(app)}, {"at", at}});
  j["used"] = used;
  const std::wstring dir = Folder();
  if (dir.empty()) return;
  CreateDirectoryW(dir.c_str(), nullptr);
  const std::wstring file = dir + L"\\settings.json", tmp = file + L".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << j.dump(2);
    if (!out.flush()) return;
  }
  // Atomic replace: a crash mid-write leaves the old file intact.
  MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

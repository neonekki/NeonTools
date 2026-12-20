// Settings in %APPDATA%\PicoStart\settings.ini (people and the Pico Hub edit it), pins and the
// most used list in state.json beside it (only PicoStart writes it). Older versions kept everything
// in %LOCALAPPDATA%\PicoStart\settings.json: it is read once when settings.ini does not exist yet,
// and left in place.
#include "picostart.h"
#include <shlobj.h>
#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>
#include "ini_values.h"

using json = nlohmann::json;
constexpr int kLegacyVersion = 4;  // settings.json: 2 search bar on top by default, 3 three animation styles, 4 most used off

static const wchar_t* const kThemes[] = {L"black", L"gray", L"light", L"custom", L"windows"};
static const wchar_t* const kBackdrops[] = {L"acrylic", L"mica", L"mica_alt", L"solid"};
static const wchar_t* const kMotions[] = {L"instant", L"snappy", L"springy", L"cascade"};
static const wchar_t* const kLayouts[] = {L"modern", L"classic", L"bar"};
static const wchar_t* const kWebs[] = {L"browser", L"google", L"bing", L"duckduckgo", L"brave", L"ecosia"};

static const wchar_t kTemplate[] =
    L"; PicoStart settings\r\n"
    L"; Every key is optional. A missing or invalid value falls back to the default.\r\n"
    L"; Pins and the most used list are in state.json beside this file.\r\n"
    L"; theme: black|gray|light|custom|windows. backdrop: acrylic|mica|mica_alt|solid.\r\n"
    L"; motion: instant|snappy|springy|cascade. layout: modern|classic|bar. menu_size: 80 to 125. bar_rows: 4 to 12.\r\n"
    L"; [search] web_engine: browser|google|bing|duckduckgo|brave|ecosia. hide: name patterns to leave out, ';' between them (*.log;temp*).\r\n"
    L"; [search] locations: folders to search for files, ';' between them. Empty: Desktop, Documents, Downloads, Pictures, Videos, Music.\r\n"
    L"; Colors are #RRGGBB. Power buttons: with none on, one button opens the power menu.\r\n"
    L"\r\n[meta]\r\nschema_version=1\r\n";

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

static std::wstring Folder(KNOWNFOLDERID const& id) {
  PWSTR p = nullptr;
  std::wstring dir;
  if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) dir = std::wstring(p) + L"\\PicoStart";
  CoTaskMemFree(p);
  return dir;
}

// Pins and the most used list: the same shape in state.json and the old settings.json.
static void ReadState(json const& j, Settings& s) {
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
}

// Parses a JSON file; a damaged one is kept as <file>.bak for the user and reads as empty.
static bool ReadJson(std::wstring const& file, json& j) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return false;
  try {
    j = json::parse(in);
    return true;
  } catch (std::exception const&) {
    in.close();
    MoveFileExW(file.c_str(), (file + L".bak").c_str(), MOVEFILE_REPLACE_EXISTING);
    return false;
  }
}

// settings.json from PicoStart 0.7 and older, with its own upgrades between versions.
static bool LoadLegacy(Settings& s) {
  const std::wstring dir = Folder(FOLDERID_LocalAppData);
  json j;
  if (dir.empty() || !ReadJson(dir + L"\\settings.json", j)) return false;
  try {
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
    s.mostUsed = j.value("version", 1) >= kLegacyVersion && j.value("mostUsed", false);  // off by default since 4, also over a saved on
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
    ReadState(j, s);
  } catch (std::exception const&) {  // a value of the wrong type: start again from defaults
    s = Settings{};
    return false;
  }
  return true;
}

static void Choice(IniDoc const* d, wchar_t const* sec, wchar_t const* key, wchar_t const* const* names, int count, int& v) {
  IniGetChoice(d, sec, key, names, count, &v);
}

Settings LoadSettings() {
  Settings s;
  const std::wstring dir = Folder(FOLDERID_RoamingAppData);
  if (dir.empty()) return s;
  IniDoc d;
  IniInit(&d);
  const IniLoadResult r = IniLoadFile(&d, (dir + L"\\settings.ini").c_str());
  if (r == INI_MISSING) {
    IniFree(&d);
    if (LoadLegacy(s)) SaveSettings(s);  // move it to the new files once
    return s;
  }
  // An unreadable settings.ini (bad encoding, too big) reads as defaults; SaveSettings keeps a copy of it.
  Choice(&d, L"look", L"theme", kThemes, 5, s.theme);
  Choice(&d, L"look", L"backdrop", kBackdrops, 4, s.backdrop);
  Choice(&d, L"look", L"motion", kMotions, 4, s.anim);
  Choice(&d, L"look", L"layout", kLayouts, 3, s.layout);
  IniGetInt(&d, L"look", L"bar_rows", 4, 12, &s.rows);
  IniGetInt(&d, L"look", L"menu_size", 80, 125, &s.zoom);
  IniGetColor(&d, L"look", L"accent", &s.accent);
  IniGetBool(&d, L"look", L"use_windows_accent", &s.winAccent);
  IniGetColor(&d, L"look", L"custom_color", &s.custom);
  IniGetBool(&d, L"look", L"compact", &s.compact);
  IniGetBool(&d, L"look", L"search_underline", &s.underline);
  IniGetBool(&d, L"general", L"enabled", &s.enabled);
  IniGetBool(&d, L"menu", L"search_on_top", &s.top);
  IniGetBool(&d, L"menu", L"show_recent", &s.recent);
  IniGetBool(&d, L"menu", L"most_used", &s.mostUsed);
  IniGetBool(&d, L"search", L"files", &s.files);
  IniGetBool(&d, L"search", L"settings", &s.settings);
  IniGetBool(&d, L"search", L"include_folders", &s.folders);
  IniGetBool(&d, L"search", L"commands", &s.commands);
  IniGetBool(&d, L"search", L"actions", &s.actions);
  Choice(&d, L"search", L"web_engine", kWebs, 6, s.web);
  wchar_t list[2048];
  if (IniGet(&d, L"search", L"hide", list, 2048)) s.hide = list;
  if (IniGet(&d, L"search", L"locations", list, 2048)) s.locations = list;
  IniGetBool(&d, L"power", L"lock", &s.pLock);
  IniGetBool(&d, L"power", L"sign_out", &s.pSignOut);
  IniGetBool(&d, L"power", L"sleep", &s.pSleep);
  IniGetBool(&d, L"power", L"hibernate", &s.pHibernate);
  IniGetBool(&d, L"power", L"restart", &s.pRestart);
  IniGetBool(&d, L"power", L"shut_down", &s.pShutDown);
  IniFree(&d);
  json j;
  if (ReadJson(dir + L"\\state.json", j)) {
    try {
      ReadState(j, s);
    } catch (std::exception const&) {  // wrong shape: no pins, so the first-run pins come back
      s.pins.clear(), s.used.clear(), s.hasPins = false;
    }
  }
  return s;
}

static bool SaveIni(std::wstring const& file, Settings const& s) {
  IniDoc d;
  IniInit(&d);
  // Start from the file as it is, so comments and unknown keys survive; a damaged one is kept as .bak.
  const IniLoadResult r = IniLoadFile(&d, file.c_str());
  if (r != INI_OK) {
    if (r != INI_MISSING) MoveFileExW(file.c_str(), (file + L".bak").c_str(), MOVEFILE_REPLACE_EXISTING);
    IniLoadText(&d, kTemplate);
  }
  bool ok = IniSetBool(&d, L"general", L"enabled", s.enabled);
  ok = IniSet(&d, L"look", L"theme", kThemes[std::clamp(s.theme, 0, 4)]) && ok;
  ok = IniSet(&d, L"look", L"backdrop", kBackdrops[std::clamp(s.backdrop, 0, 3)]) && ok;
  ok = IniSet(&d, L"look", L"motion", kMotions[std::clamp(s.anim, 0, 3)]) && ok;
  ok = IniSet(&d, L"look", L"layout", kLayouts[std::clamp(s.layout, 0, 2)]) && ok;
  ok = IniSetInt(&d, L"look", L"bar_rows", s.rows) && ok;
  ok = IniSetInt(&d, L"look", L"menu_size", s.zoom) && ok;
  ok = IniSetColor(&d, L"look", L"accent", s.accent) && ok;
  ok = IniSetBool(&d, L"look", L"use_windows_accent", s.winAccent) && ok;
  ok = IniSetColor(&d, L"look", L"custom_color", s.custom) && ok;
  ok = IniSetBool(&d, L"look", L"compact", s.compact) && ok;
  ok = IniSetBool(&d, L"look", L"search_underline", s.underline) && ok;
  ok = IniSetBool(&d, L"menu", L"search_on_top", s.top) && ok;
  ok = IniSetBool(&d, L"menu", L"show_recent", s.recent) && ok;
  ok = IniSetBool(&d, L"menu", L"most_used", s.mostUsed) && ok;
  ok = IniSetBool(&d, L"search", L"files", s.files) && ok;
  ok = IniSetBool(&d, L"search", L"settings", s.settings) && ok;
  ok = IniSetBool(&d, L"search", L"include_folders", s.folders) && ok;
  ok = IniSetBool(&d, L"search", L"commands", s.commands) && ok;
  ok = IniSetBool(&d, L"search", L"actions", s.actions) && ok;
  ok = IniSet(&d, L"search", L"web_engine", kWebs[std::clamp(s.web, 0, 5)]) && ok;
  ok = IniSet(&d, L"search", L"hide", s.hide.c_str()) && ok;
  ok = IniSet(&d, L"search", L"locations", s.locations.c_str()) && ok;
  ok = IniSetBool(&d, L"power", L"lock", s.pLock) && ok;
  ok = IniSetBool(&d, L"power", L"sign_out", s.pSignOut) && ok;
  ok = IniSetBool(&d, L"power", L"sleep", s.pSleep) && ok;
  ok = IniSetBool(&d, L"power", L"hibernate", s.pHibernate) && ok;
  ok = IniSetBool(&d, L"power", L"restart", s.pRestart) && ok;
  ok = IniSetBool(&d, L"power", L"shut_down", s.pShutDown) && ok;
  ok = ok && IniSaveFile(&d, file.c_str());
  IniFree(&d);
  return ok;
}

void SaveSettings(Settings const& s) {
  const std::wstring dir = Folder(FOLDERID_RoamingAppData);
  if (dir.empty()) return;
  CreateDirectoryW(dir.c_str(), nullptr);
  SaveIni(dir + L"\\settings.ini", s);

  json j{{"version", 1}};
  if (s.hasPins) {  // no "pins" key: the first start adds the first-run pins (the installer saves before that)
    json pins = json::array();
    for (auto const& p : s.pins) {
      json apps = json::array();
      for (auto const& a : p.apps) apps.push_back(Utf8(a));
      json pin{{"apps", apps}};
      if (!p.folder.empty()) pin["folder"] = Utf8(p.folder);
      pins.push_back(pin);
    }
    j["pins"] = pins;
  }
  json used = json::array();
  for (auto const& [app, at] : s.used) used.push_back({{"app", Utf8(app)}, {"at", at}});
  j["used"] = used;
  const std::wstring file = dir + L"\\state.json", tmp = file + L".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << j.dump(2);
    if (!out.flush()) return;
  }
  // Atomic replace: a crash mid-write leaves the old file intact.
  MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

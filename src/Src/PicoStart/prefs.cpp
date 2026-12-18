// Settings, pins and folders in %LOCALAPPDATA%\PicoStart\settings.json.
#include "picostart.h"
#include <shlobj.h>
#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>

using json = nlohmann::json;
constexpr int kVersion = 1;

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
    s.theme = std::clamp(j.value("theme", 0), 0, 3);
    s.accent = j.value("accent", s.accent) & 0xffffff;
    s.custom = j.value("customColor", s.custom) & 0xffffff;
    s.glass = j.value("transparency", true);
    s.motion = j.value("animations", true);
    s.recent = j.value("showRecent", true);
    s.top = j.value("searchOnTop", false);
    s.allPower = j.value("allPowerButtons", true);
    s.files = j.value("searchFiles", true);
    s.settings = j.value("searchSettings", true);
    s.enabled = j.value("enabled", false);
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
  const json j{{"version", kVersion},          {"theme", s.theme},           {"accent", s.accent},
               {"customColor", s.custom},      {"transparency", s.glass},    {"animations", s.motion},
               {"showRecent", s.recent},       {"searchOnTop", s.top},       {"allPowerButtons", s.allPower},
               {"searchFiles", s.files},       {"searchSettings", s.settings}, {"enabled", s.enabled},
               {"pins", pins}};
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

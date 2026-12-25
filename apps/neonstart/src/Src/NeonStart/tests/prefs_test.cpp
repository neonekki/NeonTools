// NeonStart settings test: saves to settings.ini + state.json and reads them back.
// Known folders are redirected to a scratch folder, so the real settings are never touched.
// Build and run from this folder's parent (x64 tools prompt):
//   cl /nologo /std:c++20 /EHsc /DUNICODE /D_UNICODE /DSHGetKnownFolderPath=TestKnownFolder /Ithird_party /I..\..\..\..\..\libs\neonlib
//      tests\prefs_test.cpp prefs.cpp ..\..\..\..\..\libs\neonlib\ini.cpp ole32.lib && prefs_test.exe <empty scratch folder>
#include "../neonstart.h"
#include <shlobj.h>
#include <stdio.h>
#include <fstream>
#include <string>

static std::wstring g_root;
extern "C" HRESULT __stdcall TestKnownFolder(REFKNOWNFOLDERID id, DWORD, HANDLE, PWSTR* out) {
  const std::wstring p = g_root + (id == FOLDERID_LocalAppData ? L"\\Local" : L"\\Roaming");
  *out = (PWSTR)CoTaskMemAlloc((p.size() + 1) * sizeof(wchar_t));
  wcscpy_s(*out, p.size() + 1, p.c_str());
  return S_OK;
}

static int g_fail = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); g_fail++; } } while (0)

static bool Same(Settings const& a, Settings const& b) {
  bool pins = a.pins.size() == b.pins.size();
  for (size_t i = 0; pins && i < a.pins.size(); i++) pins = a.pins[i].folder == b.pins[i].folder && a.pins[i].apps == b.pins[i].apps;
  return pins && a.used == b.used && a.hasPins == b.hasPins && a.theme == b.theme && a.backdrop == b.backdrop && a.anim == b.anim && a.speed == b.speed &&
         a.zoom == b.zoom && a.layout == b.layout && a.accent == b.accent && a.custom == b.custom && a.winAccent == b.winAccent &&
         a.compact == b.compact && a.lessPadding == b.lessPadding && a.underline == b.underline && a.recent == b.recent && a.top == b.top && a.files == b.files &&
         a.settings == b.settings && a.mostUsed == b.mostUsed && a.pLock == b.pLock && a.pSignOut == b.pSignOut &&
         a.pSleep == b.pSleep && a.pHibernate == b.pHibernate && a.pRestart == b.pRestart && a.pShutDown == b.pShutDown &&
         a.enabled == b.enabled;
}

static std::string ReadAll(std::wstring const& f) {
  std::ifstream in(f, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), {});
}

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) return printf("usage: prefs_test <empty scratch folder>\n"), 2;
  g_root = argv[1];
  const std::wstring roam = g_root + L"\\Roaming\\NeonStart";
  CreateDirectoryW(g_root.c_str(), nullptr);
  CreateDirectoryW((g_root + L"\\Roaming").c_str(), nullptr);

  // 1. no settings.ini: defaults; a save writes both files
  CHECK(Same(LoadSettings(), Settings{}));
  Settings first;
  first.enabled = first.hasPins = true;
  first.layout = 2;
  first.anim = kMotionCount - 1, first.speed = 150;
  first.pins = {{L"", {L"C:\\Windows\\notepad.exe"}}, {L"Tools", {L"a", L"b"}}};
  first.used = {{L"calc", 42}};
  SaveSettings(first);
  CHECK(GetFileAttributesW((roam + L"\\state.json").c_str()) != INVALID_FILE_ATTRIBUTES);

  // 2. the files read back the same values
  CHECK(Same(first, LoadSettings()));

  // 3. a comment and an unknown key a person added survive a save
  {
    std::ofstream(roam + L"\\settings.ini", std::ios::binary | std::ios::app) << "\r\n; my note\r\n[extra]\r\nmine=1\r\n";
  }
  Settings changed = first;
  changed.compact = !first.compact;
  changed.theme = 2;
  SaveSettings(changed);
  const std::string text = ReadAll(roam + L"\\settings.ini");
  CHECK(text.find("; my note") != std::string::npos && text.find("mine=1") != std::string::npos);
  CHECK(text.find("theme=light") != std::string::npos);
  CHECK(Same(changed, LoadSettings()));

  // a launch saves the used list and leaves a settings.ini edited meanwhile alone
  changed.used = {{L"new", 7}, {L"calc", 42}};
  Settings stale = changed;
  stale.theme = 0;
  SaveState(stale);
  CHECK(ReadAll(roam + L"\\settings.ini") == text);
  CHECK(Same(changed, LoadSettings()));

  // 4. a hand edit with a bad value keeps the default for that key only
  {
    std::string t = ReadAll(roam + L"\\settings.ini");
    const size_t at = t.find("menu_size=");
    t.replace(at, t.find_first_of("\r\n", at) - at, "menu_size=huge");
    std::ofstream(roam + L"\\settings.ini", std::ios::binary | std::ios::trunc) << t;
  }
  const Settings bad = LoadSettings();
  CHECK(bad.zoom == Settings{}.zoom && bad.theme == 2);

  // 5. a removed animation style reads as the closest one left
  {
    std::string t = ReadAll(roam + L"\\settings.ini");
    const size_t at = t.find("motion=");
    t.replace(at, t.find_first_of("\r\n", at) - at, "motion=jelly");
    std::ofstream(roam + L"\\settings.ini", std::ios::binary | std::ios::trunc) << t;
  }
  CHECK(LoadSettings().anim == 2);

  // 6. a state.json without the used list keeps its pins
  std::ofstream(roam + L"\\state.json", std::ios::trunc) << R"({"version":1,"pins":[{"apps":["a"]}]})";
  CHECK(LoadSettings().pins.size() == 1);

  printf(g_fail ? "%d FAILED\n" : "ALL PASSED\n", g_fail);
  return g_fail;
}

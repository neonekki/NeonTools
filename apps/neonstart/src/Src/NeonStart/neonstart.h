// NeonStart: shared declarations for the resident Start menu process.
#pragma once
#define NOMINMAX
#include <windows.h>
#include <d2d1_3.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <shobjidl_core.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Composition.h>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include "neonlog.h"

#define LOG(...) NeonLog(L"app", __VA_ARGS__)

namespace wuc = winrt::Windows::UI::Composition;
using winrt::Windows::Foundation::Numerics::float2;
using winrt::Windows::Foundation::Numerics::float3;
using Bitmap = winrt::com_ptr<IWICBitmapSource>;
using DC = ID2D1DeviceContext;
using Draw = std::function<void(DC*)>;

// gfx.cpp: Direct2D drawing into Composition surfaces. All sizes are DIPs.
void GfxInit(wuc::Compositor const& comp, std::function<void()> onDeviceReplaced);
wuc::SpriteVisual Paint(float w, float h, float scale, Draw const& draw);  // new w × h sprite, rasterized at scale
void Repaint(wuc::SpriteVisual const& sprite, float scale, Draw const& draw);
void GfxTrim();  // frees what the drawing devices keep for the next paint
D2D1_COLOR_F Rgb(uint32_t rgb, float alpha = 1);
enum class Font { Text, Semibold, Icon };
void Fill(DC* dc, D2D1_RECT_F r, float radius, D2D1_COLOR_F color);
void Outline(DC* dc, D2D1_RECT_F r, float radius, D2D1_COLOR_F color, float width);  // rounded border inside r
void Text(DC* dc, std::wstring_view s, float size, Font font, D2D1_RECT_F r, D2D1_COLOR_F color,
          DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);
float TextWidth(std::wstring_view s, float size, Font font);
size_t TextCharAt(std::wstring_view s, float size, Font font, float x);  // nearest character boundary to x
// Text with characters [hit, hit + hitLen) in semibold and hitColor, for search matches.
void TextHit(DC* dc, std::wstring_view s, float size, D2D1_RECT_F r, D2D1_COLOR_F color, size_t hit, size_t hitLen, D2D1_COLOR_F hitColor);
void Image(DC* dc, IWICBitmapSource* bmp, D2D1_RECT_F r);
void CircleImage(DC* dc, IWICBitmapSource* bmp, D2D1_RECT_F r);
Bitmap IconOf(IWICImagingFactory* wic, IShellItem* item, int px);
Bitmap LoadImageFile(std::wstring const& path);
uint32_t Dominant(uint32_t const* px, size_t n);  // the most vivid hue among premultiplied BGRA pixels; 0 when they are all gray
uint32_t IconColor(IWICBitmapSource* bmp);         // the same for an icon

// shell.cpp: apps, recent files, launching, power and the signed-in user.
struct Entry {
  std::wstring name, target, when;  // target goes to ShellExecuteEx
  Bitmap icon;
  uint64_t time = 0;  // FILETIME of the last use, for Recent
  int use = 0;        // 0 to 300: how often and how lately Windows saw the app started, for search
};
std::vector<Entry> LoadApps(std::vector<Entry> const& old, int iconPx, uint64_t since, bool full);  // reuses old icons by target. since: see Settings::since. Not full: old with new run counts
std::vector<Entry> LoadRecent(size_t count, int iconPx);
// Classic's first page, as in Windows 7: the Start menu's Programs folders (the user's and all users', merged), shortcuts
// before folders, each A to Z, with Store apps (packaged `apps`) among the top-level shortcuts. Reuses old names and icons by target.
struct Node {
  Entry e;  // a folder's target is its path
  std::vector<Node> kids;
  bool folder = false, open = false;
};
std::vector<Node> LoadPrograms(std::vector<Node> const& old, std::vector<Entry> const& apps, int iconPx);
// How often each app was started, from the UserAssist registry key Windows 7's most used list reads. Empty when Windows'
// "Track app launches" is off. id: an AppsFolder parsing name (app ID, or {known folder}\path.exe).
struct Usage {
  std::wstring id;
  uint32_t count;
  uint64_t time;  // FILETIME of the last start
};
std::vector<Usage> LoadUsage();
void Launch(std::wstring const& target, bool admin = false);
void Used(std::wstring const& target);  // main.cpp: Launch reports each start so Recent can list apps
std::wstring Ago(FILETIME ft);  // "5 minutes ago"
bool IsPackaged(std::wstring const& target);  // Store app: no "Run as administrator"
void OpenLocation(std::wstring const& target);  // opens Explorer with the app's file or the file selected
enum class Power { Lock, SignOut, Sleep, Restart, ShutDown, Hibernate };
void DoPower(Power p);
bool PowerRestricted();  // group policy "Remove Shut Down, Restart, Sleep and Hibernate"
bool CanHibernate();     // hibernation turned on (powercfg /hibernate on)
std::wstring UserName();
Bitmap UserPicture();

// search.cpp: the 6 search sources, command prefixes, and their ranking.
enum class Kind { Calc, Run, App, Setting, File, Web, Power, Prefix };  // Power: target is the Power value; Prefix: Bar quick-command starter
enum class Prefix { None, Run, Calc, Web, Files, Settings };
struct ParsedQuery {
  Prefix prefix = Prefix::None;
  std::wstring_view body;  // trimmed text after the prefix
};
ParsedQuery ParsePrefix(std::wstring_view query);
struct Result {
  Kind kind;
  std::wstring name, sub, target;
  Bitmap icon;
  size_t hit = 0, hitLen = 0;  // matched characters in name
};
enum Chip { ChipAll, ChipApps, ChipFiles, ChipSettings };
// Calculator or path row, then matches by score, then files, then web. `files` come from FileSearch.
std::vector<Result> Search(std::wstring_view query, Chip chip, std::vector<Entry> const& apps, std::vector<Result> const& files,
                           std::vector<std::pair<std::wstring, uint64_t>> const& used = {},
                           bool withSettings = true, std::vector<Entry> const& tasks = {});
bool NameMatches(std::wstring_view name, std::wstring_view query);  // a word of name starts with query
// Every Control Panel task ("Adjust the appearance and performance of Windows"), from the shell's All Tasks folder: no
// Windows Search needed. target: the task's parsing name, which Run looks up again, as task items do not parse back.
std::vector<Entry> LoadTasks();
// Queries the Windows Search index on a worker thread. Posts msg with wParam = gen, lParam = new std::vector<Result>.
void FileSearch(HWND hwnd, UINT msg, std::wstring query, unsigned gen, int iconPx);
void Run(Result const& r);
void CopyClipboardText(std::wstring const& text);
void LoadCommands();  // any thread: lists the programs on PATH for the run row
int SelfCheck();  // failed checks; `NeonStart.exe -selftest` returns it

// prefs.cpp: %APPDATA%\NeonStart\settings.ini (schema version 1) and state.json (pins, most used).
struct Pin {
  std::wstring folder;             // empty: a single app
  std::vector<std::wstring> apps;  // app targets, as in Entry
};
constexpr int kMotionCount = 6;
struct Settings {
  int theme = 0;     // 0 black, 1 gray, 2 light, 3 custom color, 4 Windows mode (gray or light)
  int backdrop = 0;  // 0 acrylic, 1 Mica, 2 Mica Alt, 3 solid
  int anim = 1;      // animation style, an index into kStyles in motion.h
  int speed = 100;   // animation speed in percent, 25 to 400
  int zoom = 100;    // menu size in percent of the Windows scale, one of kZooms in main.cpp
  int layout = 1;    // 0 Modern (pinned grid), 1 Classic (two-column list, like Windows 7), 2 Bar (search bar in mid screen)
  int rows = 8;      // Bar: result rows shown before the list scrolls, 4 to 12
  uint32_t accent = 0x3dc4ff, custom = 0x808080;
  bool winAccent = false;  // the accent follows Windows' accent color
  bool compact = false;    // Compact view: less padding, like File Explorer's compact mode
  bool lessPadding = false;  // Less padding: tighter outer & inner margins uniformly across all styles
  bool underline = false;  // the accent line under the search box
  bool recent = true, top = true, files = true, settings = true;
  bool folders = true, commands = true, actions = true;  // Search: folders among the files, run rows, power and lock rows
  int web = 0;                                           // Search: 0 the default browser's engine, then kWebEngines in search.cpp
  std::wstring hide, locations;                          // Search: ';' separated name patterns to leave out (*.log), folders to search
  bool mostUsed = false;   // Classic: most used apps lead the first page, above the folders
  // Footer power buttons; with none on (the default, in both layouts), one button opens the power menu.
  bool pLock = false, pSignOut = false, pSleep = false, pHibernate = false, pRestart = false, pShutDown = false;
  bool enabled = false;  // NeonStart replaces the Windows Start menu; off until the user turns it on from the tray
  bool hasPins = false;  // false until the user's pins are saved once
  std::vector<Pin> pins;
  uint64_t since = 0;      // FILETIME of the last Ranking reset: search ignores Windows' run counts of apps not started after it
  std::vector<std::pair<std::wstring, uint64_t>> used;  // apps opened from NeonStart, newest first: target, FILETIME
};
Settings LoadSettings();  // defaults when missing
void SaveSettings(Settings const& s);
void SaveState(Settings const& s);  // state.json alone: pins and most used
void SetSearchOptions(Settings const& s);  // search.cpp: what Search and FileSearch read from the settings; call after each change

// install.cpp
// Blocks (on = false) or restores the stock Start and Search hosts. Needs admin: run as `NeonStart.exe -stock off|on|defer`.
// kill: also stop the running hosts (off). `defer` blocks without stopping them, so Windows' menu works until the restart.
int Stock(bool on, bool kill = true);
bool StockBlocked();                    // NeonStart's block on the stock Start host is in place
bool RunElevated(wchar_t const* args);  // runs this exe as admin and waits; false if refused or failed
bool StockMenuPresent();                // Windows' own Start menu files exist (debloat tools often delete them)
void Unhook();                          // asks NeonHook.dll to leave explorer.exe

// NeonStart: the resident Start menu process.
// With the tray's Enabled on, NeonStart puts its small hook, NeonHook.dll (neonhook.cpp), into explorer.exe, which then sends the
// Win key and Start button here. `-enable`: turn Enabled on at start (the installer uses it). `-hooked`: the DLL is already there (it
// started this copy). `-show`: open once loaded. While Enabled is off, Ctrl+Alt+Z opens the menu for testing.
// `NeonStart.exe -quit` closes the running copy.
#include "neonstart.h"
#include "appid.h"
#include "motion.h"
#include <commdlg.h>
#include <dwmapi.h>
#include <oleacc.h>
#include <psapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <DispatcherQueue.h>
#include <windows.graphics.effects.interop.h>
#include <windows.ui.composition.interop.h>
#include <winrt/Windows.Graphics.Effects.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <format>
#include <thread>
#include <tuple>

using namespace std::chrono_literals;
using ms = std::chrono::milliseconds;

constexpr UINT WM_APP_LOADED = WM_APP + 1, WM_APP_REBUILD = WM_APP + 2, WM_APP_FILES = WM_APP + 3, WM_APP_TRAY = WM_APP + 4, WM_APP_APPS = WM_APP + 5;
// Sizes in DIPs: panel, padding, corner radius, content area beside the search bar (and above the footer in Modern).
// SetLayout() fills them for the Modern or Classic layout and the Compact view at each Build().
static float W, H, PAD, R, CW, CH, LIST_Y, LIST_H, TILE_W, RES_H;
// Spacing that Compact view tightens, like File Explorer's compact mode: gaps between the search bar, content and footer;
// search bar and footer heights; pinned tile, card (search rows, Recent, settings rows), list row and popup row heights.
static float GAP, BAR, FOOT, TILE_H, CARD, LROW, POPROW;
static float ICON;  // Modern: pinned icon
static int PROWS;   // Modern: rows of pinned tiles, 1 or 2
constexpr float INNER = 16, ROW_R = 12;  // corners: surfaces a padding inside the panel (R - PAD in every layout), and rows inside those
static float RROW;  // search result row: CARD, or Bar's command rows
static float LW;   // Classic: the left column (All apps); Modern: the whole content width
static float SBW;  // search bar width: Modern the content width; Classic what the footer's cog and power buttons leave
constexpr float EDGE = 12;
constexpr float ROOM = 36;  // free window space around the panel, so elastic springs can overshoot without clipping
constexpr size_t MAX_PINS = 12;  // Modern: 2 rows of 6
constexpr float POP_ROOM = 290;  // Bar: window space under the panel, where popups drop down

struct Theme {
  uint32_t base, card, pop, text, sub, accent, onAccent;
  float alpha;
  bool light;
  uint32_t tint = 0xffffff;  // hue of the translucent layers and rims
  bool operator==(Theme const&) const = default;
};
// shortcut: first-run pins matched by English display name; other languages start with fewer pins until the user pins.
constexpr wchar_t const* kDefaultPins[] = {L"File Explorer", L"Microsoft Edge", L"Settings",        L"Terminal",
                                           L"Notepad",       L"Calculator",     L"Photos",          L"Microsoft Store",
                                           L"Paint",         L"Snipping Tool",  L"Task Manager",    L"Control Panel"};
constexpr std::pair<wchar_t const*, uint32_t> kAccents[] = {
    {L"Windows blue", 0x3dc4ff}, {L"Violet", 0xb79bff}, {L"Mint", 0x4fe0b0}, {L"Rose", 0xff8fb1}, {L"Amber", 0xffb35c}};
constexpr int kZooms[] = {80, 90, 100, 110, 125};  // Menu size choices, percent of the Windows scale
constexpr wchar_t const* kBackdrops[] = {L"Acrylic", L"Mica", L"Mica Alt", L"Solid"};
constexpr std::pair<wchar_t const*, uint32_t> kSurfaces[] = {{L"Black", 0x000000}, {L"Gray", 0x2a2a2a}, {L"Light", 0xf3f3f3}};
constexpr int kSpeeds[] = {50, 75, 100, 150, 200};    // Animation speed choices, percent
constexpr UINT kTrimAfter = 1000;  // ms closed before the memory goes back to Windows

enum Page { Home, All, Find, Prefs };  // Find: search results, Prefs: the settings page
constexpr int POP = 10;                // page id of popup menu items
constexpr int SIDE = 11;               // page id of Classic's right column: live on Home and All
constexpr wchar_t const* kChips[] = {L"All", L"Apps", L"Files", L"Settings"};
// What moves when an item is hovered, pressed or lands on open. Either visual may be missing.
struct Live {
  wuc::ContainerVisual body{nullptr};
  wuc::Visual icon{nullptr};
  float3 base{};      // body's resting offset
  float turn = 0;     // the settings cog: degrees it turns while hovered
  Bitmap art;         // its color tints the highlight
};
struct Hot {
  D2D1_RECT_F r;  // panel DIPs; settings rows before scrolling
  float radius;
  int page;  // -1: on every page
  std::function<void()> act, menu;
  int slot = -1;  // pinned tile number
  bool scrolls = false;                      // moves with the settings list
  std::wstring name;                         // for screen readers
  long role = ROLE_SYSTEM_PUSHBUTTON;
  int checked = -1;  // toggles and swatches: 0 or 1
  Live live;
};
struct Row {
  D2D1_RECT_F r;    // All apps list coordinates, before scrolling
  Entry const* e;   // in g.apps; the rows are rebuilt whenever that is
  Live live;
};
struct Loaded {
  std::vector<Entry> apps, recent;
  std::vector<Node> tree;  // Classic only
  std::vector<Usage> usage;
  std::vector<Entry> tasks;  // Control Panel tasks, for search
  bool full = false;         // the app list was read again, not only run counts and recent files
};
struct PopItem {
  wchar_t const* glyph;
  Bitmap icon;
  std::wstring label;
  std::function<void()> act, menu;
};

static struct {
  HWND hwnd{};
  wuc::Compositor comp{nullptr};
  wuc::Desktop::DesktopWindowTarget target{nullptr};
  wuc::ContainerVisual panel{nullptr}, pages[4]{nullptr, nullptr, nullptr, nullptr};
  wuc::SpriteVisual thumb{nullptr}, recentCards{nullptr}, cog{nullptr}, lens{nullptr};  // cog: its highlight; lens: the search glyph
  wuc::ContainerVisual list{nullptr}, side{nullptr}, root{nullptr};  // side: Classic's right column
  bool built[4] = {};  // pages painted since the last Build()
  bool sideOn = true;
  wuc::ShapeVisual hover{nullptr};
  wuc::CompositionRoundedRectangleGeometry hoverShape{nullptr};
  wuc::CompositionColorBrush hoverFill{nullptr};
  bool hoverLow = false;  // the highlight is behind the contents
  std::vector<std::pair<wuc::Visual, float3>> tiles;  // visual and resting offset, for the open spring
  float3 recentBase{};
  std::vector<Hot> hots;
  std::vector<Row> rows;
  std::vector<std::pair<float, wchar_t>> letters;
  float listH = 0, scroll = 0, scale = 1;
  int iconPx = 32, hot = -1, row = -1;
  bool glass = true, motion = true, dirty = true, loading = false, shown = false;
  Page page = Home;
  Settings set;
  Theme t;
  std::vector<Entry> apps, recent;
  std::vector<Node> tree;    // Classic's All programs
  std::vector<Usage> usage;  // Classic's most used programs
  std::vector<Entry> tasks;  // Control Panel tasks, for search
  wuc::ContainerVisual listClip{nullptr};  // holds the All apps list surface, refilled when a Classic folder opens
  std::vector<size_t> slots;  // pinned tile number -> index in set.pins
  std::wstring user;
  Bitmap avatar;
  // Search: a hidden real EDIT control handles typing, IME, clipboard and undo; the menu draws its text.
  HWND edit{};
  WNDPROC editProc{};
  std::wstring query, rename;
  int renaming = -1;  // index in set.pins of the folder being renamed in the search box
  Chip chip = ChipAll;
  std::vector<Result> results, files;
  std::vector<D2D1_RECT_F> chipRects;  // search page coordinates
  unsigned gen = 0;                    // matches file results to the query that asked for them
  int sel = 0;
  float queryShift = 0;  // scrolls long text left so the caret stays visible
  bool ring = false;     // keyboard focus ring shown
  POINT mouse{-1, -1};
  D2D1_POINT_2F anchor{};  // where the next popup opens
  wuc::SpriteVisual searchBar{nullptr}, underline{nullptr}, chips{nullptr}, pill{nullptr}, caret{nullptr}, popup{nullptr}, dropBar{nullptr};
  wuc::ContainerVisual resList{nullptr};  // result rows and the pill, moved by scrolling
  wuc::ContainerVisual resultsView{nullptr};
  // Bar: what Refit() resizes when the result count changes, without a rebuild.
  std::vector<wuc::Visual> frame;  // the panel, its backdrop layers and border
  wuc::CompositionRoundedRectangleGeometry outline{nullptr}, edge{nullptr};
  float edgePx = 1;
  int fitGen = 0;  // the latest resize animation; only it narrows the window region when done
  wuc::ContainerVisual content{nullptr}, resClip{nullptr};
  wuc::SpriteVisual divider{nullptr}, barFoot{nullptr}, barAction{nullptr}, resThumb{nullptr};  // Bar: hairline, bottom action bar, clear/quick icon; search scrollbar
  bool barQuick = false, barFootOn = false;
  D2D1_RECT_F footChips[4]{}, footPrimary{}, footActions{};  // Bar bottom action bar hit targets (panel DIPs relative to barFoot)
  std::vector<wuc::SpriteVisual> resRows;  // one surface per result row, reused between searches; resLive shows it
  std::vector<float> resRowH;              // height each resRows[i] surface was created at (for Hero calc card transitions)
  std::vector<std::wstring> resSig;        // what each of those surfaces shows, so an unchanged row is not painted again
  float pillH = 0;                         // current height of g.pill surface
  std::vector<Live> resLive;
  std::vector<Live> prefLive;                      // settings rows
  std::vector<std::pair<Node*, Live>> treeLive;    // Classic's folder tree rows, top to bottom
  Node* toggled = nullptr;                         // the folder that just opened or closed: its arrow turns
  bool Settings::*flip = nullptr;                  // the setting that just changed: its switch slides
  Live excited, squeezedLive;                      // the hovered item and the pressed one
  wuc::CompositionRoundedRectangleGeometry chipShape{nullptr};
  Page at = Home;                                  // the page on screen, for the change to the next
  wuc::Visual cogIcon{nullptr};
  float slide = 0;                                 // the next results come from this side (a filter change)
  int backdrop = 0;                                // the backdrop of the last Build()
  bool left = false;                               // left-aligned taskbar
  size_t resPainted = 0;                   // rows painted for the current results, from the top
  float resScroll = 0;
  wuc::ShapeVisual focusRing{nullptr};
  wuc::CompositionRoundedRectangleGeometry ringShape{nullptr};
  size_t popFirst = 0;  // first popup hot
  // Settings page: one tall surface moved by scrolling.
  wuc::ContainerVisual prefView{nullptr};
  float prefH = 0, prefScroll = 0;
  wuc::ContainerVisual homeList{nullptr};
  wuc::SpriteVisual homeThumb{nullptr};  // Classic's scrolling program list on the first page
  float homeH = 0, homeScroll = 0;
  bool picking = false;  // a color dialog is open; losing focus to it keeps the menu open
  ULONGLONG openTime = 0;  // tick count when Show() was called; suppresses immediate deactivation
  HWND prev{};             // the foreground window before the menu opened
  bool focused = false;    // the menu got the foreground since it opened
  // Mouse: text selection in the search box, tile dragging.
  bool selecting = false, pressed = false, dragging = false, merge = false, squeezed = false;  // squeezed: press feedback shown
  bool showOnLoad = false, hc = false;  // hc: Windows high contrast is on
  bool child = false;  // -child: run by Neond, which owns the tray icon, startup and on/off
  bool saveUsed = false;   // set.used changed and is not on disk yet
  ULONGLONG loadedAt = 0, listedAt = 0;  // tick counts of the last load and the last full one
  bool stale = false, again = false;     // Windows reported an app change since; a load was asked for during another
  bool closing = false, hoverOn = false;  // close animation running; the window is still on screen
  int closeGen = 0;
  SIZE panelPx{};  // window region: the panel in pixels and its corner radius
  int panelR = 0;
  HMODULE dll{};  // NeonHook.dll while it is being injected
  HHOOK inject{};
  HWND hookWnd{};  // the window NeonHook.dll reports to; exists while Enabled is on
  int pressSlot = -1, dropAt = -1;
  size_t selAnchor = 0;
  D2D1_POINT_2F press{};
} g;

static void Hide(bool back = false);  // back: closed by a key or the Start button (focus is left alone either way)
static void ShowPage(Page p, bool animate = true);
static void Enter(bool reopening);
static bool AnimationsOn();
static void UnderCursor();
static void Need(Page p);
static void Fit(HMONITOR mon, bool gap);
static void SetRegion(bool open);
static void OpenRow(size_t i);
// Pixels per DIP: the monitor's Windows scale times the Menu size setting. Every size scales together, so the layout stays aligned.
static float ScaleFor(HMONITOR mon) {
  UINT dpi = 96, dpiY;
  GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dpiY);
  return dpi / 96.f * g.set.zoom / 100.f;
}
static int Room() { return int(std::lround(ROOM * g.scale)); }  // window pixels left and above the panel
static void Build();
static void UpdateResults();
static void UpdateSearchBar(bool typed = false);
static void UpdatePill();
static void PaintLens(DC* dc);
static void PaintBarFoot(DC* dc);
static void PaintBarAction(DC* dc);
static void UpdateBarFoot();
static int AppIndex(std::wstring const& target);
static std::vector<Entry> RecentItems();
static bool Classic() { return g.set.layout == 1; }
static bool Bar() { return g.set.layout == 2; }
static Page Visible() { return (!g.query.empty() || (Bar() && g.barQuick && g.page == Home)) ? Find : g.page; }
static bool Top() { return Bar() || (g.set.top && !Classic()); }  // Classic keeps Windows 7's search box at the bottom
static float QS() { return Bar() ? (g.set.compact ? 15.f : 16.f) : 14.f; }  // search text size
static float QX() { return Bar() ? 58.f : 45.f; }  // search text left: aligned with the result names
static float ChipsH() { return Bar() ? 0.f : 38.f; }  // Bar puts filter pills in its bottom command bar
static bool BarHero() { return Bar() && Visible() == Find && !g.results.empty() && g.results[0].kind == Kind::Calc; }
static float HeroH() { return g.set.compact ? 76.f : 88.f; }
static float RowH(size_t i) { return (i == 0 && BarHero()) ? HeroH() : RROW; }
static float RowY(size_t i) { return i == 0 ? 0.f : RowH(0) + 2.f + float(i - 1) * (RROW + 2.f); }
static float TotalResH() { return g.results.empty() ? RROW : RowY(g.results.size() - 1) + RowH(g.results.size() - 1); }
static float BarFootH() { return Bar() && Visible() == Find ? (g.set.compact ? 32.f : 36.f) : 0.f; }
// Bar's content height: none on compact Home, dynamic rows (including Hero calc card) on Find/Quick Access, or Settings.
static float BarCH() {
  if (Visible() == Home) return 0;
  if (Visible() != Find) return 480;
  if (g.results.empty()) return RROW;
  const size_t show = std::min<size_t>(g.results.size(), g.set.rows);
  if (BarHero()) return HeroH() + (show > 1 ? float(show - 1) * (RROW + 2.f) : 0.f);
  return float(show) * (RROW + 2.f) - 2.f;
}
static float BarH() {
  if (CH <= 0) return 2 * PAD + BAR;
  return PAD + BAR + GAP + CH + PAD + BarFootH();
}
static float BarMaxH() {
  return PAD + BAR + GAP + std::max(480.f, HeroH() + 11 * (RROW + 2.f) + 36.f) + PAD;
}
static void SetLayout() {  // Classic keeps Modern's padding, radii, footer and headers; it is narrower and taller, in two columns
  const bool c = Classic(), k = g.set.compact, lp = g.set.lessPadding;
  PAD = lp ? (k ? 8.f : 10.f) : (k ? 12.f : 18.f);
  GAP = lp ? (k ? 4.f : 6.f) : (k ? 6.f : 10.f);
  BAR = k ? 38.f : 46.f, FOOT = k ? 40.f : 48.f;
  TILE_H = k ? 78.f : 94.f, ICON = k ? 32.f : 36.f, CARD = k ? 44.f : 54.f, LROW = k ? 32.f : 40.f, POPROW = k ? 28.f : 34.f;
  W = c ? (k ? 450.f : 480.f) : (k ? 580.f : 620.f), H = c ? (k ? 500.f : 560.f) : (k ? 466.f : 560.f), R = PAD + INNER;
  CW = W - 2 * PAD, CH = c ? H - 2 * PAD - FOOT - GAP : H - 2 * PAD - BAR - FOOT - 2 * GAP;  // Classic: the search bar sits in the footer row
  SBW = CW;  // BuildChrome narrows it in Classic
  LW = c ? (k ? 260.f : 274.f) : CW;
  if (!c && !Bar()) {  // Modern is as tall as its pins and recent items, but keeps room for search results
    const auto found = std::ranges::count_if(g.set.pins, [](Pin const& p) { return std::ranges::any_of(p.apps, [](auto const& t) { return AppIndex(t) >= 0; }); });
    const float recent = g.set.recent ? float((RecentItems().size() + 1) / 2) : 0;
    PROWS = found > 6 ? 2 : 1;
    CH = std::max(k ? 280.f : 320.f, 38 + PROWS * (TILE_H + 4) + (recent ? 8 + 34 + recent * CARD + 8 : 0));
    H = PAD + BAR + GAP + CH + GAP + FOOT + 16;
  }
  RROW = CARD;
  if (Bar()) {  // Uniform nested corners (R = PAD + INNER) and symmetric padding (GAP = 2 * PAD)
    W = k ? 620.f : 680.f, RROW = k ? 40.f : 46.f;
    PAD = lp ? (k ? 6.f : 8.f) : (k ? 10.f : 12.f);
    BAR = k ? 44.f : 52.f;
    R = PAD + INNER;
    GAP = 2 * PAD;  // hairline sits dead-center with equal PAD above row 0 and below the last row
    CW = SBW = LW = W - 2 * PAD;
    CH = BarCH();
    H = BarH();
  }
  LIST_Y = 38, LIST_H = CH - 38, TILE_W = (CW - 5 * 4) / 6, RES_H = CH - ChipsH();  // search rows scroll below the chips
  if (!Bar()) RES_H = std::floor((RES_H + 2) / (RROW + 2)) * (RROW + 2) - 2;  // whole rows
}

static float ContentY() { return Top() ? PAD + BAR + GAP : PAD; }  // content top
static float FooterY() { return Classic() ? H - PAD - FOOT : H - 8 - FOOT; }  // Modern: in the middle of its strip
static float SearchY() { return Top() ? PAD : Classic() ? FooterY() + (FOOT - BAR) / 2 : PAD + CH + GAP; }  // search bar top
static float PrefTop() { return ContentY() + 38; }                   // settings list top
static float HomeViewH() { return CH - LROW - 10; }                 // Classic's program list, above the All apps row

// ---- colors

static uint32_t Mix(uint32_t a, uint32_t b, float t) {
  uint32_t out = 0;
  for (int sh : {16, 8, 0}) {
    const float x = float((a >> sh) & 255), y = float((b >> sh) & 255);
    out |= uint32_t(std::lround(x + (y - x) * t)) << sh;
  }
  return out;
}
static float Luminance(uint32_t c) {
  float sum = 0;
  int i = 0;
  for (int sh : {16, 8, 0}) {
    float v = ((c >> sh) & 255) / 255.f;
    v = v <= .03928f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f);
    sum += v * (i == 0 ? .2126f : i == 1 ? .7152f : .0722f);
    ++i;
  }
  return sum;
}
static float Contrast(uint32_t a, uint32_t b) {
  const float x = Luminance(a), y = Luminance(b);
  return (std::max(x, y) + .05f) / (std::min(x, y) + .05f);
}
static uint32_t Readable(uint32_t color, uint32_t on, uint32_t toward) {  // mixes toward black or white until 4.5:1
  uint32_t out = color;
  for (int i = 1; i <= 10 && Contrast(out, on) < 4.5f; ++i) out = Mix(color, toward, i / 10.f);
  return out;
}
static bool HighContrast() {
  HIGHCONTRASTW hc{sizeof hc};
  return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}
static uint32_t SysColor(int index) {  // COLORREF is 0x00BBGGRR
  const COLORREF c = GetSysColor(index);
  return (GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c);
}
static DWORD RegDword(HKEY root, wchar_t const* key, wchar_t const* name, DWORD fallback);
static bool WindowsLight() {  // Windows mode, which the taskbar and Windows' own Start menu follow
  return RegDword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", 0);
}
// Windows' accent color in the shade Windows 11 uses on dark or light surfaces (#60cdff and #005fb8 for the default blue).
static uint32_t WindowsAccent(bool light) {
  using winrt::Windows::UI::ViewManagement::UIColorType;
  try {
    const auto c = winrt::Windows::UI::ViewManagement::UISettings().GetColorValue(light ? UIColorType::AccentDark1 : UIColorType::AccentLight2);
    return uint32_t(c.R) << 16 | uint32_t(c.G) << 8 | c.B;
  } catch (...) {
    return light ? 0x005fb8 : 0x60cdff;
  }
}
static Theme MakeTheme(Settings const& s) {
  if (HighContrast()) {  // Windows contrast themes override the menu's colors; Show() also turns the blur off
    const uint32_t bg = SysColor(COLOR_WINDOW);
    return {bg, bg, bg, SysColor(COLOR_WINDOWTEXT), SysColor(COLOR_WINDOWTEXT), SysColor(COLOR_HIGHLIGHT), SysColor(COLOR_HIGHLIGHTTEXT), 1,
            Luminance(bg) > .5f};
  }
  static constexpr Theme kBase[] = {
      {0x000000, 0x1c1c1c, 0x141414, 0xffffff, 0xc5c5c5, 0, 0, .6f, false},  // black, pure white text
      {0x1a1a1a, 0x2a2a2a, 0x232323, 0xffffff, 0xc5c5c5, 0, 0, .5f, false},  // gray: neutral, like Windows 11 acrylic menus
      {0xf3f3f3, 0xffffff, 0xf9f9f9, 0x1b1b1b, 0x575757, 0, 0, .84f, true},   // light
  };
  const uint32_t c = s.custom;  // a custom color tints a dark theme so white text stays readable
  const int theme = s.theme == 4 ? (WindowsLight() ? 2 : 1) : s.theme;  // 4: Windows mode picks gray or light
  Theme t = theme < 3 ? kBase[theme]
                        : Theme{Mix(c, 0x0c0c0c, .9f), Mix(c, 0x1c1c1c, .86f), Mix(c, 0x161616, .88f), 0xffffff, Mix(c, 0xffffff, .86f),
                                0, 0, .6f, false};
  t.accent = s.winAccent ? WindowsAccent(t.light) : !t.light ? s.accent : s.accent == 0x3dc4ff ? 0x0067c0 : Readable(s.accent, 0xffffff, 0);
  t.onAccent = Contrast(t.accent, 0) > Contrast(t.accent, 0xffffff) ? 0 : 0xffffff;
  return t;
}

// ---- helpers

static Theme const& T() { return g.t; }
// Idle memory: under 10 MB from a second after closing, and no cold start on the next open.
// Task Manager's Memory column is the private working set. Trim() cuts it to kIdleFloor with a short hard maximum: Windows
// drops the least recently used pages first, so what the last rebuild touched (surfaces, drawing code) stays and the next
// open finds it in RAM. The cap counts shared system DLL pages too, so it is set from the private figure, not a fixed size.
// The floor then becomes the soft minimum working set: Windows keeps it resident unless memory runs short.
// A check a minute later trims again if something grew it back, until it stays down.
constexpr SIZE_T kIdleFloor = 8 << 20;
static SIZE_T PrivateMemory(SIZE_T* total = nullptr) {
  PROCESS_MEMORY_COUNTERS_EX2 m{sizeof m};
  if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m)) return 0;
  if (total) *total = m.WorkingSetSize;
  return m.PrivateWorkingSetSize;
}
static void Trim() {
  const HANDLE self = GetCurrentProcess();
  SIZE_T total = 0, mine = PrivateMemory(&total), keep = mine ? total : 24 << 20;  // no private figure (older Windows): 24 MB in all
  // The cap evicts shared pages too, so one pass leaves private memory above the floor: cap again, at most 4 times.
  for (int pass = 0; pass < 4 && (!mine || mine > kIdleFloor + (1 << 20)); ++pass) {
    if (mine) keep = total - (mine - kIdleFloor);
    SetProcessWorkingSetSizeEx(self, 1 << 20, keep, QUOTA_LIMITS_HARDWS_MAX_ENABLE | QUOTA_LIMITS_HARDWS_MIN_DISABLE);
    if (!mine) break;
    mine = PrivateMemory(&total);
    keep = total;
  }
  if (!SetProcessWorkingSetSizeEx(self, keep, 512 << 20, QUOTA_LIMITS_HARDWS_MAX_DISABLE | QUOTA_LIMITS_HARDWS_MIN_DISABLE))
    SetProcessWorkingSetSizeEx(self, 1 << 20, keep, QUOTA_LIMITS_HARDWS_MAX_DISABLE | QUOTA_LIMITS_HARDWS_MIN_DISABLE);  // no minimum allowed
  SetTimer(g.hwnd, 12, 60 * 1000, nullptr);
}
static D2D1_COLOR_F Ink() { return Rgb(T().text); }
static D2D1_COLOR_F Sub() { return Rgb(T().sub); }
static D2D1_COLOR_F Accent() { return Rgb(T().accent); }
static D2D1_COLOR_F OnAccent() { return Rgb(T().onAccent); }
static D2D1_COLOR_F Layer() { return !g.glass ? Rgb(T().card) : T().light ? Rgb(0xffffff, .5f) : Rgb(T().tint, .055f); }
static D2D1_COLOR_F Stroke() { return g.hc ? Rgb(T().text) : T().light ? Rgb(0, .09f) : Rgb(T().tint, .11f); }
static D2D1_COLOR_F Raised() { return T().light ? Rgb(0, .06f) : Rgb(T().tint, .09f); }  // on a Layer(), which is opaque without glass
static D2D1_COLOR_F HoverColor() { return g.hc || T().light ? Rgb(0x808080, .17f) : Rgb(T().tint, .1f); }
static D2D1_COLOR_F Lit(Bitmap const& art, D2D1_COLOR_F plain) {  // a highlight in the color of the app under it
  const uint32_t c = g.hc ? 0 : IconColor(art.get());
  return !c ? plain : T().light ? Rgb(c, .2f) : Rgb(Mix(c, 0xffffff, .2f), .22f);
}

static winrt::Windows::UI::Color WinColor(D2D1_COLOR_F c) {
  auto b = [](float v) { return uint8_t(std::lround(v * 255)); };
  return {b(c.a), b(c.r), b(c.g), b(c.b)};
}
static DWORD RegDword(HKEY root, wchar_t const* key, wchar_t const* name, DWORD fallback) {
  DWORD v = fallback, size = sizeof v;
  return RegGetValueW(root, key, name, RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS ? v : fallback;
}
static bool In(D2D1_RECT_F r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
static D2D1_RECT_F Move(D2D1_RECT_F r, float dx, float dy) { return {r.left + dx, r.top + dy, r.right + dx, r.bottom + dy}; }
// Offsets snap to whole screen pixels so text stays sharp at 125% and 150%.
static float3 Snap(float x, float y) { return {std::round(x * g.scale) / g.scale, std::round(y * g.scale) / g.scale, 0}; }
static void Place(wuc::ContainerVisual const& parent, wuc::Visual const& v, float x, float y) {
  v.Offset(Snap(x, y));
  parent.Children().InsertAtTop(v);
}
static int AppIndex(std::wstring const& target) {
  for (size_t i = 0; i < g.apps.size(); ++i)
    if (g.apps[i].target == target) return int(i);
  return -1;
}

// For the search ranking, and Recent and most used when shown: debloated PCs often turn Windows' recent files off. Kept local.
void Used(std::wstring const& target) {
  if (!target.starts_with(L"shell:AppsFolder\\")) return;
  FILETIME now;
  GetSystemTimeAsFileTime(&now);
  auto& used = g.set.used;
  std::erase_if(used, [&](auto const& u) { return u.first == target; });
  used.insert(used.begin(), {target, uint64_t(now.dwHighDateTime) << 32 | now.dwLowDateTime});
  if (used.size() > 40) used.resize(40);  // search ranks by it
  if (g.shown || g.closing) g.saveUsed = true;  // written once the menu has closed, so the disk never delays a launch
  else SaveState(g.set);
  if (!Bar() && (Classic() ? g.set.mostUsed : g.set.recent)) g.dirty = true;  // rebuilt while hidden, see WM_TIMER
}

static std::vector<Entry> RecentItems() {  // used apps and Windows' recent files, newest first, 4 at most
  std::vector<Entry> all = g.recent;
  for (auto const& [target, time] : g.set.used)
    if (int i = AppIndex(target); i >= 0) {
      Entry e = g.apps[i];
      e.time = time;
      e.when = Ago({DWORD(time), DWORD(time >> 32)});
      all.push_back(std::move(e));
    }
  std::stable_sort(all.begin(), all.end(), [](Entry const& a, Entry const& b) { return a.time > b.time; });
  if (all.size() > 4) all.resize(4);
  return all;
}

// ---- motion

// D2D Gaussian blur as a Composition effect: Windows' host backdrop is lightly blurred; this smooths it further.
namespace abi_fx = ABI::Windows::Graphics::Effects;
struct Blur : winrt::implements<Blur, winrt::Windows::Graphics::Effects::IGraphicsEffect,
                                winrt::Windows::Graphics::Effects::IGraphicsEffectSource, abi_fx::IGraphicsEffectD2D1Interop> {
  float sigma = 0;
  winrt::Windows::Graphics::Effects::IGraphicsEffectSource source{nullptr};
  winrt::hstring name;
  winrt::hstring Name() { return name; }
  void Name(winrt::hstring const& n) { name = n; }
  HRESULT __stdcall GetEffectId(GUID* id) override { return *id = CLSID_D2D1GaussianBlur, S_OK; }
  HRESULT __stdcall GetNamedPropertyMapping(LPCWSTR, UINT*, abi_fx::GRAPHICS_EFFECT_PROPERTY_MAPPING*) override { return E_INVALIDARG; }
  HRESULT __stdcall GetPropertyCount(UINT* n) override { return *n = 3, S_OK; }
  HRESULT __stdcall GetProperty(UINT i, ABI::Windows::Foundation::IPropertyValue** v) override {
    using winrt::Windows::Foundation::PropertyValue;
    // 0 standard deviation, 1 optimization, 2 border mode: hard edges keep the panel rim from darkening
    auto p = i == 0 ? PropertyValue::CreateSingle(sigma)
                    : PropertyValue::CreateUInt32(i == 1 ? D2D1_GAUSSIANBLUR_OPTIMIZATION_QUALITY : D2D1_BORDER_MODE_HARD);
    winrt::copy_to_abi(p, *reinterpret_cast<void**>(v));
    return S_OK;
  }
  HRESULT __stdcall GetSource(UINT, abi_fx::IGraphicsEffectSource** out) override {
    winrt::copy_to_abi(source, *reinterpret_cast<void**>(out));
    return S_OK;
  }
  HRESULT __stdcall GetSourceCount(UINT* n) override { return *n = 1, S_OK; }
};

static wuc::CompositionEasingFunction Ease(float x1, float y1, float x2, float y2) {
  return g.comp.CreateCubicBezierEasingFunction({x1, y1}, {x2, y2});
}
static ms Paced(ms t) { return t > 0ms ? std::max(1ms, t * 100 / std::clamp(g.set.speed, 25, 400)) : t; }  // Animation speed
template <class A>
static void Start(wuc::CompositionObject const& v, wchar_t const* prop, A const& a, ms dur, ms delay) {
  // Windows' spring Period is 1/omega, not a full oscillation (measured: 300 ms at damping 1 took 3.6 s), so divide by 2 pi.
  if constexpr (requires { a.Period(dur); }) a.Period(std::chrono::duration_cast<winrt::Windows::Foundation::TimeSpan>(Paced(dur) / 6.2832));
  else a.Duration(Paced(dur));
  delay = Paced(delay);
  if (delay > 0ms) {
    a.DelayTime(delay);
    a.DelayBehavior(wuc::AnimationDelayBehavior::SetInitialValueBeforeDelay);
  }
  v.StartAnimation(prop, a);
}
// Without a `from` value the animation starts at the current value.
static void Animate(wuc::CompositionObject const& v, wchar_t const* prop, std::optional<float3> from, float3 to, ms dur,
                    wuc::CompositionEasingFunction const& ease, ms delay = 0ms) {
  auto a = g.comp.CreateVector3KeyFrameAnimation();
  if (from) a.InsertKeyFrame(0, *from);
  a.InsertKeyFrame(1, to, ease);
  Start(v, prop, a, dur, delay);
}
static void Animate(wuc::CompositionObject const& v, wchar_t const* prop, std::optional<float2> from, float2 to, ms dur,
                    wuc::CompositionEasingFunction const& ease, ms delay = 0ms) {
  auto a = g.comp.CreateVector2KeyFrameAnimation();
  if (from) a.InsertKeyFrame(0, *from);
  a.InsertKeyFrame(1, to, ease);
  Start(v, prop, a, dur, delay);
}
static void Animate(wuc::CompositionObject const& v, wchar_t const* prop, std::optional<float> from, float to, ms dur,
                    wuc::CompositionEasingFunction const& ease, ms delay = 0ms) {
  auto a = g.comp.CreateScalarKeyFrameAnimation();
  if (from) a.InsertKeyFrame(0, *from);
  a.InsertKeyFrame(1, to, ease);
  Start(v, prop, a, dur, delay);
}

static Style const& Look() { return kStyles[std::clamp(g.set.anim, 0, kMotionCount - 1)]; }
// Plays a style's spring. Without `from` it starts at the current value, so a change of mind mid-motion never jumps.
template <class T>
static void Go(wuc::CompositionObject const& v, wchar_t const* prop, std::type_identity_t<std::optional<T>> from, T to, Spring const& c, ms delay = 0ms) {
  auto a = [] {
    if constexpr (std::is_same_v<T, float>) return g.comp.CreateSpringScalarAnimation();
    else if constexpr (std::is_same_v<T, float2>) return g.comp.CreateSpringVector2Animation();
    else return g.comp.CreateSpringVector3Animation();
  }();
  a.DampingRatio(c.zeta);
  if (from) a.InitialValue(*from);
  a.FinalValue(to);
  Start(v, prop, a, ms(c.period), delay);
}
// Replaces any running SpringNaturalMotionAnimation in DWM without freezing mid-flight
// (WinRT drops direct property writes that match its client-side cache, leaving DWM stuck at the stopped mid-flight value).
static void SetNow(wuc::CompositionObject const& v, wchar_t const* prop, float3 to) {
  auto a = g.comp.CreateVector3KeyFrameAnimation();
  a.InsertKeyFrame(1.f, to);
  a.Duration(1ms);
  v.StartAnimation(prop, a);
}
static void SetNow(wuc::CompositionObject const& v, wchar_t const* prop, float2 to) {
  auto a = g.comp.CreateVector2KeyFrameAnimation();
  a.InsertKeyFrame(1.f, to);
  a.Duration(1ms);
  v.StartAnimation(prop, a);
}
static void SetNow(wuc::CompositionObject const& v, wchar_t const* prop, float to) {
  auto a = g.comp.CreateScalarKeyFrameAnimation();
  a.InsertKeyFrame(1.f, to);
  a.Duration(1ms);
  v.StartAnimation(prop, a);
}
static void Shake(wuc::Visual const& v, float3 base) {  // "no": nothing found
  if (!g.motion || !v) return;
  auto a = g.comp.CreateVector3KeyFrameAnimation();
  float k = 0;
  for (float dx : {-5.f, 5.f, -3.f, 3.f, 0.f}) a.InsertKeyFrame(std::min(1.f, k += .2f), base + float3{dx, 0, 0});
  Start(v, L"Offset", a, 260ms, 0ms);
}

// Part of a painted surface as its own visual, so rows of one surface can move apart without more memory.
static wuc::SpriteVisual Slice(wuc::SpriteVisual const& src, D2D1_RECT_F r) {
  auto brush = g.comp.CreateSurfaceBrush(src.Brush().as<wuc::CompositionSurfaceBrush>().Surface());
  brush.Stretch(wuc::CompositionStretch::None);
  brush.HorizontalAlignmentRatio(0);
  brush.VerticalAlignmentRatio(0);
  brush.Scale({1 / g.scale, 1 / g.scale});
  brush.Offset({-r.left, -r.top});
  auto v = g.comp.CreateSpriteVisual();
  v.Size({r.right - r.left, r.bottom - r.top});
  v.CenterPoint({v.Size().x / 2, v.Size().y / 2, 0});
  v.Brush(brush);
  return v;
}
// Row r of src as a Live; its icon spans iconL to iconR. The cuts are on whole pixels, so the text stays sharp.
static Live Lift(wuc::SpriteVisual const& src, wuc::ContainerVisual const& parent, D2D1_RECT_F r, float iconL = 0, float iconR = 0) {
  const float3 a = Snap(r.left, r.top), b = Snap(r.right, r.bottom), il = Snap(iconL, 0), ir = Snap(iconR, 0);
  Live l;
  l.body = g.comp.CreateContainerVisual();
  l.body.Size({b.x - a.x, b.y - a.y});
  l.body.CenterPoint({(b.x - a.x) / 2, (b.y - a.y) / 2, 0});
  float x = a.x;
  if (iconR > iconL) {
    l.icon = Slice(src, {il.x, a.y, ir.x, b.y});
    x = ir.x;
  }
  Place(l.body, Slice(src, {x, a.y, b.x, b.y}), x - a.x, 0);
  if (l.icon) Place(l.body, l.icon, il.x - a.x, 0);
  Place(parent, l.body, a.x, a.y);
  l.base = a;
  return l;
}
static Live IconSprite(wuc::ContainerVisual const& parent, float x, float y, float size, Draw const& draw) {  // a square that is all icon
  Live l;
  auto v = Paint(size, size, g.scale, draw);
  v.CenterPoint({size / 2, size / 2, 0});
  Place(parent, v, x, y);
  l.icon = v;
  return l;
}

static float CogAngle() { return g.page == Prefs ? 90.f : 0.f; }
static void Excite(Live const& l, bool on) {  // the hovered item's icon grows
  if (!g.motion || !l.icon) return;
  Style const& s = Look();
  Go(l.icon, L"Scale", std::nullopt, on ? float3{s.pop, s.pop, 1} : float3{1, 1, 1}, s.move);
  if (l.turn) Go(l.icon, L"RotationAngleInDegrees", std::nullopt, CogAngle() + (on ? l.turn : 0), s.page);
}
static void Press(Live const& l, bool on) {  // sinks at once, comes back on the style's spring
  auto to = [&](wuc::Visual const& v, float k) {
    if (on) Animate(v, L"Scale", std::nullopt, float3{k, k, 1}, 70ms, Ease(.3f, 0, .5f, 1));
    else Go(v, L"Scale", std::nullopt, float3{k, k, 1}, Look().page);
  };
  const bool grown = l.icon && (l.icon == g.excited.icon || (size_t(g.sel) < g.resLive.size() && l.icon == g.resLive[g.sel].icon));
  if (l.body) to(l.body, on ? .98f : 1);
  if (l.icon) to(l.icon, on ? .9f : grown ? Look().pop : 1);
}
// One item of the entrance.
static void Land(Live const& l, int nth, ms after = 0ms) {
  Style const& s = Look();
  const wuc::Visual v = l.body ? wuc::Visual(l.body) : l.icon;
  if (!v) return;
  const ms at = after + ms(std::min(nth, 12) * s.step);
  if (l.body) Go(v, L"Offset", l.base + float3{0, s.dy, 0}, l.base, s.item, at);
  const float from = l.body ? s.size : .8f;
  if (from < 1) Go(v, L"Scale", float3{from, from, 1}, float3{1, 1, 1}, s.item, at);
  Animate(v, L"Opacity", 0.f, 1.f, 80ms, Ease(0, 0, .2f, 1), at);
}
// Bar: fits the panel to its content: compact command bar, results + bottom action bar, or settings.
static void Refit() {
  if (!Bar() || !g.panel) return;
  const float oldH = H, newCH = BarCH();
  const bool footOn = Visible() == Find;
  const float newH = newCH > 0 ? PAD + BAR + GAP + newCH + PAD + (footOn ? BarFootH() : 0.f) : 2 * PAD + BAR;
  if (CH == newCH && H == newH && g.barFootOn == footOn) return;
  CH = newCH, H = newH, RES_H = CH, LIST_H = CH - 38;
  g.barFootOn = footOn;
  for (auto& p : g.pages) p.Size({CW, CH});
  g.panelPx.cy = std::lround(H * g.scale);
  const float2 size{W, H}, edge{W - g.edgePx, H - g.edgePx};
  const float line = CH > 0 ? 1.f : 0.f, footH = g.set.compact ? 32.f : 36.f;
  const float3 footAt = Snap(0, footOn ? H - footH : H);
  if (!g.motion || !g.shown || g.closing) {
    for (auto& v : g.frame) v.Size(size), SetNow(v, L"Size", size);
    g.outline.Size(size), SetNow(g.outline, L"Size", size);
    g.edge.Size(edge), SetNow(g.edge, L"Size", edge);
    g.divider.StopAnimation(L"Opacity"), g.divider.Opacity(line);
    g.content.Size({CW, CH}), SetNow(g.content, L"Size", float2{CW, CH});
    if (g.resClip) g.resClip.Size({CW, RES_H}), SetNow(g.resClip, L"Size", float2{CW, RES_H});
    if (g.barFoot) g.barFoot.Offset(footAt), SetNow(g.barFoot, L"Offset", footAt), g.barFoot.StopAnimation(L"Opacity"), g.barFoot.Opacity(footOn ? 1.f : 0.f);
    if (g.shown && !g.closing && !g.popup) SetRegion(false);
    return;
  }
  // Elastic Vain Start spring when expanding; critically-damped silk when collapsing so Size never dips negative.
  SetRegion(true);
  const bool growing = H > oldH;
  const Spring fit = growing ? Look().fit : Spring{.96f, std::max(95, Look().fit.period - 25)};
  auto batch = g.comp.CreateScopedBatch(wuc::CompositionBatchTypes::Animation);
  for (auto& v : g.frame) Go(v, L"Size", std::nullopt, size, fit);
  Go(g.outline, L"Size", std::nullopt, size, fit);
  Go(g.edge, L"Size", std::nullopt, edge, fit);
  Go(g.content, L"Size", std::nullopt, float2{CW, CH}, fit);
  if (g.resClip) Go(g.resClip, L"Size", std::nullopt, float2{CW, RES_H}, fit);
  Animate(g.divider, L"Opacity", std::nullopt, line, 95ms, Ease(0, 0, .2f, 1));
  if (g.barFoot) {
    Go(g.barFoot, L"Offset", std::nullopt, footAt, fit);
    Animate(g.barFoot, L"Opacity", std::nullopt, footOn ? 1.f : 0.f, footOn ? 110ms : 70ms, Ease(0, 0, .2f, 1));
  }
  batch.End();
  batch.Completed([gen = ++g.fitGen](auto&&, auto&&) {
    if (gen == g.fitGen && g.shown && !g.closing && !g.popup) SetRegion(false);
  });
}

// ---- hover and input

static float ScrollOf(Hot const& h) { return !h.scrolls ? 0 : h.page == Prefs ? g.prefScroll : g.homeScroll; }
static std::pair<float, float> Band(Hot const& h) {  // top and bottom of the list a scrolling hot shows in
  if (h.page == Prefs) return {PrefTop(), ContentY() + CH};
  return {ContentY(), ContentY() + HomeViewH()};
}
static D2D1_RECT_F HotRect(size_t i) { return Move(g.hots[i].r, 0, -ScrollOf(g.hots[i])); }
// A hot is live on the visible page; while a popup is open only its items are. `inView`: scrolling rows must be on screen.
static bool HotLive(size_t i, bool inView = true) {
  Hot const& h = g.hots[i];
  if (g.popup) return h.page == POP;
  if (Bar() && g.page == Prefs && g.barAction && h.live.icon == g.barAction) return false;
  if (h.page == SIDE ? Visible() != Home && Visible() != All : h.page != -1 && h.page != Visible()) return false;
  if (!h.scrolls || !inView) return true;
  const auto r = HotRect(i);
  const auto [top, bottom] = Band(h);
  return r.bottom > top && r.top < bottom;
}

// Rectangle of the hovered or focused element, in panel DIPs. Scrolled elements are clipped to their list.
static bool FocusRect(D2D1_RECT_F& r, float& radius) {
  if (g.hot >= 0) {
    r = HotRect(g.hot);
    radius = g.hots[g.hot].radius;
    if (g.hots[g.hot].scrolls) {
      const auto [top, bottom] = Band(g.hots[g.hot]);
      r.top = std::max(r.top, top), r.bottom = std::min(r.bottom, bottom);
    }
  } else if (g.row >= 0) {
    r = Move(g.rows[g.row].r, PAD, ContentY() + LIST_Y - g.scroll);
    r.top = std::max(r.top, ContentY() + LIST_Y);
    r.bottom = std::min(r.bottom, ContentY() + LIST_Y + LIST_H);
    radius = ROW_R;
  } else {
    return false;
  }
  return true;
}

static void SetRing(bool on) {
  if (!on && !g.ring) return;  // every mouse move asks
  D2D1_RECT_F r;
  float radius;
  const bool was = g.ring;
  g.ring = on && FocusRect(r, radius);
  if (g.motion) Animate(g.focusRing, L"Opacity", std::nullopt, g.ring ? 1.f : 0.f, 80ms, Ease(0, 0, .2f, 1));
  else g.focusRing.Opacity(g.ring ? 1.f : 0.f);
  if (!g.ring) return;
  // Screen readers: children 1..hots are hots, then All apps rows (see Access below).
  NotifyWinEvent(EVENT_OBJECT_FOCUS, g.hwnd, OBJID_CLIENT, g.hot >= 0 ? g.hot + 1 : LONG(g.hots.size() + g.row + 1));
  const float2 at{r.left - 2, r.top - 2}, size{r.right - r.left + 4, r.bottom - r.top + 4};
  g.ringShape.CornerRadius({radius + 2, radius + 2});
  if (g.motion) {  // closes in on its first item, then slides
    Go(g.ringShape, L"Offset", was ? std::nullopt : std::optional(at - float2{6, 6}), at, Look().move);
    Go(g.ringShape, L"Size", was ? std::nullopt : std::optional(size + float2{12, 12}), size, Look().move);
  } else {
    g.ringShape.Offset(at);
    g.ringShape.Size(size);
  }
}

// An app's color glows from behind its icon and name. Neutral highlights stay on top: cards, opaque without glass, and popups would hide them.
static void LayerHover(bool low) {
  if (low == g.hoverLow) return;
  g.hoverLow = low;
  g.hover.Parent().Children().Remove(g.hover);
  if (low) g.panel.Children().InsertAbove(g.hover, g.frame.back());
  else g.focusRing.Parent().Children().InsertBelow(g.hover, g.focusRing);
}

// The hover highlight fades in where it first appears, then slides from item to item.
static void ShowHover(D2D1_RECT_F r, float radius) {
  const float2 at{r.left, r.top}, size{r.right - r.left, r.bottom - r.top};
  g.hoverShape.CornerRadius({radius, radius});
  LayerHover(g.excited.art && g.glass);
  const auto color = WinColor(Lit(g.excited.art, HoverColor()));
  if (g.motion && g.hoverOn) {  // melts from one app's color to the next as it slides
    auto a = g.comp.CreateColorKeyFrameAnimation();
    a.InsertKeyFrame(1, color, Ease(0, 0, .2f, 1));
    Start(g.hoverFill, L"Color", a, 140ms, 0ms);
  } else {
    g.hoverFill.StopAnimation(L"Color"), g.hoverFill.Color(color);
  }
  if (!g.motion) {
    g.hoverShape.Offset(at);
    g.hoverShape.Size(size);
    g.hover.Opacity(1);
  } else if (g.hoverOn) {
    Go(g.hoverShape, L"Offset", std::nullopt, at, Look().move);
    Go(g.hoverShape, L"Size", std::nullopt, size, Look().move);
  } else {
    g.hoverShape.Offset(at);
    g.hoverShape.Size(size);
    SetNow(g.hoverShape, L"Offset", at);
    SetNow(g.hoverShape, L"Size", size);
    Animate(g.hover, L"Opacity", std::nullopt, 1.f, 80ms, Ease(0, 0, .2f, 1));
  }
  g.hoverOn = true;
}

static void HideHover() {
  if (!g.hoverOn) return;
  g.hoverOn = false;
  if (g.motion) Animate(g.hover, L"Opacity", std::nullopt, 0.f, 120ms, Ease(.4f, 0, .6f, 1));
  else g.hover.Opacity(0);
}

static void SetHover(int hot, int row) {
  if (hot == g.hot && row == g.row) return;
  g.hot = hot;
  g.row = row;
  Excite(g.excited, false);
  g.excited = hot >= 0 ? g.hots[hot].live : row >= 0 ? g.rows[row].live : Live{};
  Excite(g.excited, true);
  D2D1_RECT_F r;
  float radius;
  if (!FocusRect(r, radius)) {
    HideHover();
    SetRing(false);
    return;
  }
  ShowHover(r, radius);
  if (g.ring) SetRing(true);
}

// Press feedback: the item and its highlight sink in while the mouse button is down, then come back on release.
static void Squeeze(bool on) {
  if (on == g.squeezed || !g.motion) return;
  D2D1_RECT_F r;
  float radius;
  const bool lit = FocusRect(r, radius);  // search rows have the pill in place of the highlight
  const bool result = !lit && !g.popup && Visible() == Find && size_t(g.sel) < g.resLive.size() && !g.results.empty();
  if (on && !lit && !result) return;
  g.squeezed = on;
  if (on) g.squeezedLive = lit ? g.excited : g.resLive[g.sel];
  Press(g.squeezedLive, on);
  if (!lit) return;
  const float k = on ? std::min(2.f, (r.bottom - r.top) * .05f) : 0;  // sinks 5%, at most 2 DIPs, on each side
  const float2 at{r.left + k, r.top + k}, size{r.right - r.left - 2 * k, r.bottom - r.top - 2 * k};
  if (!on) return Go(g.hoverShape, L"Offset", std::nullopt, at, Look().move), Go(g.hoverShape, L"Size", std::nullopt, size, Look().move);
  Animate(g.hoverShape, L"Offset", std::nullopt, at, 70ms, Ease(.3f, 0, .5f, 1));
  Animate(g.hoverShape, L"Size", std::nullopt, size, 70ms, Ease(.3f, 0, .5f, 1));
}

static int ResultAt(float x, float y) {  // search row under a panel point, or -1
  const float top = y - ContentY() - ChipsH();
  if (g.popup || Visible() != Find || x < PAD || x >= PAD + CW || top < 0 || top >= RES_H) return -1;
  const float t = top + g.resScroll;
  for (size_t i = 0; i < g.results.size(); ++i) {
    const float ry = RowY(i), rh = RowH(i);
    if (t >= ry && t < ry + rh) return int(i);
    if (ry > t) break;
  }
  return -1;
}

static void PaintResRow(size_t i);
static void Select(int i) {  // moves the selection pill to search row i
  if (i == g.sel || i < 0 || i >= int(g.results.size())) return;
  const int old = g.sel;
  g.sel = i;
  for (int k : {old, i})
    if (size_t(k) < g.resLive.size()) Excite(g.resLive[k], k == i);
  UpdatePill();
  UpdateBarFoot();
  for (int k : {old, i})  // the text makes room for the buttons on the new row and goes back on the old one
    if (size_t(k) < g.resPainted) PaintResRow(k);
  const float3 to = Snap(0, RowY(size_t(i)));
  if (g.motion)
    Go(g.pill, L"Offset", std::nullopt, to, Look().move);
  else
    g.pill.Offset(to), SetNow(g.pill, L"Offset", to);
}

static void OnMouse(float x, float y) {  // panel DIPs
  const Page page = Visible();
  for (size_t i = g.hots.size(); i-- > 0;) {  // last added is on top: popup items first
    if (!HotLive(i) || !In(HotRect(i), x, y)) continue;
    if (g.hots[i].scrolls && (y < Band(g.hots[i]).first || y >= Band(g.hots[i]).second)) continue;  // the clipped part of a row
    return SetHover(int(i), -1);
  }
  if (!g.popup && page == All && In({PAD, ContentY() + LIST_Y, PAD + LW, ContentY() + LIST_Y + LIST_H}, x, y))
    for (size_t i = 0; i < g.rows.size(); ++i)
      if (In(g.rows[i].r, x - PAD, y - ContentY() - LIST_Y + g.scroll)) return SetHover(-1, int(i));
  SetHover(-1, -1);
  if (!g.popup && Bar() && g.barFootOn && y >= H - BarFootH() && y <= H) {
    const float top = H - BarFootH(), fy = y - top;
    if (!g.query.empty() && ParsePrefix(g.query).prefix == Prefix::None)
      for (int c = 0; c < 4; ++c)
        if (In(g.footChips[c], x, fy)) return ShowHover(Move(g.footChips[c], 0, top), 6.f);
    if (!g.results.empty() && In(g.footPrimary, x, fy)) return ShowHover(Move(g.footPrimary, 0, top), 6.f);
    if (!g.results.empty() && In(g.footActions, x, fy)) return ShowHover(Move(g.footActions, 0, top), 6.f);
    return HideHover();
  }
  HideHover();
  Select(ResultAt(x, y));
}

// ---- popup menus: right-click menus, folders and the single power button

static void ClosePopup() {
  if (!g.popup) return;
  SetHover(-1, -1);
  auto pop = g.popup;
  g.popup = nullptr;
  g.hots.resize(g.popFirst);
  if (Bar() && g.shown && !g.closing) SetRegion(false);
  auto remove = [pop] {
    if (auto parent = pop.Parent()) parent.Children().Remove(pop);
  };
  if (!g.motion || !g.shown) return remove();
  auto batch = g.comp.CreateScopedBatch(wuc::CompositionBatchTypes::Animation);
  Animate(pop, L"Opacity", std::nullopt, 0.f, 80ms, Ease(.4f, 0, 1, 1));
  Animate(pop, L"Scale", std::nullopt, float3{.95f, .95f, 1}, 80ms, Ease(.4f, 0, 1, 1));
  batch.End();
  batch.Completed([remove](auto&&, auto&&) { remove(); });
}

// Opens at g.anchor (its left edge, or its right edge when `right`); when there is no room below, it ends at
// `above` instead (default: the anchor). As wide as its longest label, so short menus have no empty right side.
static void OpenPopup(std::vector<PopItem> items, bool keyboard, float above = -1, bool right = false) {
  ClosePopup();
  SetHover(-1, -1);
  if (items.empty()) return;
  float text = 0;
  for (auto& it : items) text = std::max(text, TextWidth(it.label, 13, Font::Text));
  const float w = std::clamp(std::ceil(44 + text + 24), 140.f, 320.f), h = 12 + items.size() * (POPROW + 2) - 2;
  const float x = std::clamp(right ? g.anchor.x - w : g.anchor.x, PAD, W - PAD - w);
  const float bottom = H - PAD + (Bar() ? POP_ROOM : 0);  // Bar's popups may hang below its short panel
  const float y = std::clamp(g.anchor.y + h > bottom ? (above >= 0 ? above : g.anchor.y) - h : g.anchor.y, PAD, bottom - h);
  g.popup = Paint(w, h, g.scale, [&](DC* dc) {
    Fill(dc, {0, 0, w, h}, 22, Rgb(T().pop));
    Outline(dc, {0, 0, w, h}, 22, Stroke(), 1);
  });
  const auto labels = Paint(w, h, g.scale, [&](DC* dc) {
    for (size_t i = 0; i < items.size(); ++i) {
      const float top = 6 + i * (POPROW + 2), mid = top + POPROW / 2;
      if (items[i].icon)
        Image(dc, items[i].icon.get(), {16, mid - 8, 32, mid + 8});
      else
        Text(dc, items[i].glyph, 15, Font::Icon, {16, top, 32, top + POPROW}, Ink(), DWRITE_TEXT_ALIGNMENT_CENTER);
      Text(dc, items[i].label, 13, Font::Text, {44, top, w - 12, top + POPROW}, Ink());
    }
  });
  auto shadow = g.comp.CreateDropShadow();  // separates the popup from the panel, as in the mockup
  shadow.Mask(g.popup.Brush());
  shadow.BlurRadius(24);
  shadow.Offset({0, 8, 0});
  shadow.Color(WinColor(Rgb(0, .45f)));
  g.popup.Shadow(shadow);
  g.popup.Offset(Snap(x, y));
  LayerHover(false);
  g.hover.Parent().Children().InsertBelow(g.popup, g.hover);
  if (Bar()) SetRegion(true);  // the popup may be outside the panel's region
  g.popFirst = g.hots.size();
  for (size_t i = 0; i < items.size(); ++i) {
    const float top = y + 6 + i * (POPROW + 2);
    g.hots.push_back({{x + 6, top, x + w - 6, top + POPROW}, 16, POP, [act = items[i].act] {
                        ClosePopup();
                        act();
                      }});
    g.hots.back().live = Lift(labels, g.popup, {6, top - y, w - 6, top - y + POPROW}, 12, 36);
    g.hots.back().menu = items[i].menu;
    g.hots.back().name = items[i].label;
    g.hots.back().role = ROLE_SYSTEM_MENUITEM;
  }
  if (keyboard) {
    SetHover(int(g.popFirst), -1);
    SetRing(true);
  }
  if (!g.motion) return;
  Animate(g.popup, L"Opacity", 0.f, 1.f, 90ms, Ease(.1f, .9f, .2f, 1));
  g.popup.CenterPoint({right ? w : 0, y < g.anchor.y ? h : 0, 0});  // grows out of the corner it opened from
  Go(g.popup, L"Scale", float3{.94f, .94f, 1}, float3{1, 1, 1}, Look().page);
}

// ---- pins

static bool WantGlass() {  // Windows' "Transparency effects" switch wins over the backdrop setting
  return !g.hc && g.set.backdrop != 3 &&
         RegDword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"EnableTransparency", 1);
}

static void UnderCursor() {  // hovers what is under the mouse now
  POINT p;
  GetCursorPos(&p);
  ScreenToClient(g.hwnd, &p);
  OnMouse((p.x - Room()) / g.scale, (p.y - Room()) / g.scale);
}

// New colors fade in over the old menu.
static void Melt(wuc::ContainerVisual const& old) {
  if (!old) return;
  const auto now = g.root, both = g.comp.CreateContainerVisual();
  g.target.Root(nullptr);
  if (auto parent = old.Parent()) parent.Children().Remove(old);  // from a fade that is still running
  both.Children().InsertAtTop(old);
  both.Children().InsertAtTop(now);
  g.target.Root(both);
  auto batch = g.comp.CreateScopedBatch(wuc::CompositionBatchTypes::Animation);
  Animate(now, L"Opacity", 0.f, 1.f, 220ms, Ease(.3f, 0, .3f, 1));
  batch.End();
  batch.Completed([both, old](auto&&, auto&&) {
    if (old.Parent() == both) both.Children().Remove(old);
  });
}

static void Changed() {  // saves and redraws; keyboard focus stays on the same control
  SaveSettings(g.set);
  g.glass = WantGlass();
  int page = 0, nth = -1;  // the focused control: the nth hot of its page
  if (g.ring && g.hot >= 0) {
    page = g.hots[g.hot].page;
    for (int i = 0; i <= g.hot; ++i) nth += g.hots[i].page == page;
  }
  const Theme was = std::exchange(g.t, MakeTheme(g.set));
  const bool melt = !(was == g.t) || g.backdrop != g.set.backdrop;
  SetSearchOptions(g.set);
  const auto old = g.root;
  Build();
  g.flip = nullptr;
  if (melt && g.motion && g.shown) Melt(old);
  if (nth < 0 && g.shown) UnderCursor();  // the mouse is still on what it clicked
  for (size_t i = 0; nth >= 0 && i < g.hots.size(); ++i)
    if (g.hots[i].page == page && nth-- == 0 && HotLive(i)) SetHover(int(i), -1), SetRing(true);
}

static bool Pinned(std::wstring const& target) {
  for (auto& p : g.set.pins)
    if (std::find(p.apps.begin(), p.apps.end(), target) != p.apps.end()) return true;
  return false;
}

static void Unpin(std::wstring const& target) {  // also takes an app out of its folder; a folder of 1 becomes a plain pin
  for (auto& p : g.set.pins) std::erase(p.apps, target);
  std::erase_if(g.set.pins, [](Pin const& p) { return p.apps.empty(); });
  for (auto& p : g.set.pins)
    if (p.apps.size() == 1) p.folder.clear();
  Changed();
}

static void AppMenu(std::wstring const& target, bool keyboard) {
  std::vector<PopItem> items{{L"\xE768", {}, L"Open", [target] {
                                Launch(target);
                                Hide();
                              }}};
  if (!IsPackaged(target))
    items.push_back({L"\xE7EF", {}, L"Run as administrator", [target] {
                       Launch(target, true);
                       Hide();
                     }});
  items.push_back({L"\xE838", {}, L"Open file location", [target] {
                     OpenLocation(target);
                     Hide();
                   }});
  if (AppIndex(target) < 0) {
    // a Start menu shortcut that is not an app cannot be pinned
  } else if (Pinned(target)) {
    items.push_back({L"\xE77A", {}, L"Unpin from Start", [target] { Unpin(target); }});
  } else if (g.set.pins.size() < MAX_PINS) {
    items.push_back({L"\xE718", {}, L"Pin to Start", [target] {
                       g.set.pins.push_back({L"", {target}});
                       g.set.hasPins = true;
                       Changed();
                     }});
  }
  OpenPopup(std::move(items), keyboard);
}

static void FileMenu(std::wstring const& target, bool keyboard) {
  OpenPopup({{L"\xE768", {}, L"Open", [target] {
                Launch(target);
                Hide();
              }},
             {L"\xE838", {}, L"Open file location", [target] {
                OpenLocation(target);
                Hide();
              }},
             {L"\xE8C8", {}, L"Copy path", [target] { CopyClipboardText(target); }}},
            keyboard);
}

static void StartRename(size_t pin) {
  g.renaming = int(pin);
  g.rename = g.set.pins[pin].folder;
  Repaint(g.lens, g.scale, PaintLens);
  SetWindowTextW(g.edit, g.rename.c_str());
  SendMessageW(g.edit, EM_SETSEL, 0, -1);
  SetFocus(g.edit);
  UpdateSearchBar();
}

static void EndRename(bool keep) {
  if (g.renaming < 0) return;
  const int pin = g.renaming;
  g.renaming = -1;
  Repaint(g.lens, g.scale, PaintLens);
  SetWindowTextW(g.edit, L"");
  const size_t a = g.rename.find_first_not_of(L' '), b = g.rename.find_last_not_of(L' ');
  if (keep && a != g.rename.npos && pin < int(g.set.pins.size())) {
    g.set.pins[pin].folder = g.rename.substr(a, b - a + 1);
    Changed();
  } else {
    UpdateSearchBar();
  }
}

static void OpenFolder(size_t pin, bool keyboard) {
  std::vector<PopItem> items;
  for (auto& target : g.set.pins[pin].apps)
    if (int i = AppIndex(target); i >= 0)
      items.push_back({nullptr, g.apps[i].icon, g.apps[i].name, [target] {
                         Launch(target);
                         Hide();
                       },
                       [target] { AppMenu(target, false); }});
  OpenPopup(std::move(items), keyboard);
}

static void FolderMenu(size_t pin, bool keyboard) {
  OpenPopup({{L"\xE8DA", {}, L"Open", [pin] { OpenFolder(pin, false); }},
             {L"\xE8AC", {}, L"Rename", [pin] { StartRename(pin); }},
             {L"\xE8C6", {}, L"Ungroup", [pin] {  // the folder's apps become pins where the folder was
                Pin folder = std::move(g.set.pins[pin]);
                g.set.pins.erase(g.set.pins.begin() + pin);
                for (size_t i = 0; i < folder.apps.size(); ++i) g.set.pins.insert(g.set.pins.begin() + pin + i, {L"", {folder.apps[i]}});
                Changed();
              }}},
            keyboard);
}

// ---- actions

static void RunResult(size_t i, bool admin = false) {
  const Result r = g.results[i];  // Hide() clears the query and the results
  if (r.kind == Kind::Prefix) {  // Bar quick-command starter: fills the prefix and keeps the bar ready to type
    g.barQuick = false;
    SetWindowTextW(g.edit, r.target.c_str());
    SendMessageW(g.edit, EM_SETSEL, r.target.size(), r.target.size());
    SetFocus(g.edit);
    return;
  }
  if (admin && r.kind == Kind::App && !IsPackaged(r.target)) Launch(r.target, true);
  else Run(r);
  Hide();
}

static void ResultMenu(size_t i, bool keyboard) {
  Result const& r = g.results[i];
  if (r.kind == Kind::App) AppMenu(r.target, keyboard);
  else if (r.kind == Kind::File) FileMenu(r.target, keyboard);
  else if (r.kind == Kind::Calc) OpenPopup({{L"\xE8C8", {}, L"Copy answer", [t = r.target] { CopyClipboardText(t); Hide(); }}}, keyboard);
  else if (r.kind == Kind::Run) OpenPopup({{L"\xE768", {}, L"Run", [r] { Run(r); Hide(); }},
                                           {L"\xE8C8", {}, L"Copy command", [t = r.target] { CopyClipboardText(t); }}}, keyboard);
}

static void Activate() {
  if (g.hot >= 0) {
    auto act = g.hots[g.hot].act;  // the action may rebuild the menu and clear hots
    act();
  } else if (g.row >= 0) {
    OpenRow(size_t(g.row));
  }
}

static void Context(bool keyboard) {  // right-click, Ctrl+K, the Menu key or Shift+F10
  D2D1_RECT_F r;
  float radius;
  if (keyboard) {
    if (Visible() == Find && !g.results.empty() && g.hot < 0) {
      if (Bar()) g.anchor = {W - 14, H - BarFootH() - 4};
      else g.anchor = {PAD + 58, ContentY() + ChipsH() + RowY(size_t(g.sel)) + RowH(size_t(g.sel)) - g.resScroll - 4};
      return ResultMenu(g.sel, true);
    }
    if (!FocusRect(r, radius)) return;
    g.anchor = {r.left + 8, r.bottom + 4};
  }
  if (g.hot >= 0 && g.hots[g.hot].menu) {
    auto menu = g.hots[g.hot].menu;
    menu();
  } else if (g.row >= 0) {
    AppMenu(g.rows[g.row].e->target, keyboard);
  }
}

static void Click(float x, float y) {
  OnMouse(x, y);
  if (g.hot >= 0 || g.row >= 0) return Activate();
  if (g.popup) return ClosePopup();  // click outside the popup closes it
  // Bar bottom action footer: mini scope filter pills, Primary Action, and Actions (Ctrl+K)
  if (Bar() && g.barFootOn && y >= H - BarFootH() && y <= H) {
    const float fy = y - (H - BarFootH());
    if (!g.query.empty() && ParsePrefix(g.query).prefix == Prefix::None) {
      for (int c = 0; c < 4; ++c) {
        if (In(g.footChips[c], x, fy)) {
          g.slide = c < g.chip ? -24.f : 24.f;
          g.chip = Chip(c);
          g.sel = 0, g.resScroll = 0;
          UpdateResults();
          UpdateSearchBar();
          return;
        }
      }
    }
    if (!g.results.empty() && In(g.footPrimary, x, fy)) return RunResult(g.sel);
    if (!g.results.empty() && In(g.footActions, x, fy)) {
      g.anchor = {g.footActions.right, H - BarFootH() - 4};
      return ResultMenu(g.sel, false);
    }
    return;
  }
  if (int i = ResultAt(x, y); i >= 0) {
    g.anchor = {x, y};
    const Kind kind = g.results[i].kind;  // only apps and files have inline "More"
    if (!Bar() && (kind == Kind::App || kind == Kind::File) && x >= PAD + CW - 84 && x < PAD + CW - 50) return ResultMenu(i, false);
    if (Bar() && (kind == Kind::App || kind == Kind::File) && x >= PAD + CW - 40 && x < PAD + CW - 8) return ResultMenu(i, false);
    RunResult(i);
  }
}

static void RightClick(float x, float y) {
  OnMouse(x, y);
  g.anchor = {x, y};
  if (g.hot >= 0 && g.hots[g.hot].page == POP && !g.hots[g.hot].menu) return;
  if (g.hot < 0 && g.row < 0) {
    if (g.popup) return ClosePopup();
    if (int i = ResultAt(x, y); i >= 0) ResultMenu(i, false);
    return;
  }
  Context(false);
}

// ---- All apps list

static void PaintList(DC* dc) {  // the whole list; scrolling moves the surface
  for (auto& [y, letter] : g.letters)
    Text(dc, {&letter, 1}, 14, Font::Semibold, {0, y, 30, y + LROW}, Accent(), DWRITE_TEXT_ALIGNMENT_CENTER);
  for (auto& row : g.rows) {
    const auto r = row.r;
    const float mid = (r.top + r.bottom) / 2;
    Image(dc, row.e->icon.get(), {r.left + 11, mid - 10, r.left + 31, mid + 10});
    Text(dc, row.e->name, 13, Font::Text, {r.left + 46, r.top, r.right - 8, r.bottom}, Ink());
  }
}

// Scrolling moves a tall surface on a velocity-preserving spring (360Hz momentum scrolling).
static void Glide(wuc::Visual const& v, float3 to, bool glide) {
  if (glide && g.motion) return Go(v, L"Offset", std::nullopt, to, Look().scroll);
  v.Offset(to);
  SetNow(v, L"Offset", to);
}

static void SetPrefScroll(float y, bool glide = false) {
  g.prefScroll = std::clamp(y, 0.f, std::max(0.f, g.prefH - (CH - 38)));
  Glide(g.prefView, Snap(0, -g.prefScroll), glide);
}

static float HomeThumbH() { return std::max(24.f, HomeViewH() * HomeViewH() / g.homeH); }

static void SetHomeScroll(float y, bool glide = false) {
  if (!g.homeList) return;
  const float view = HomeViewH(), most = std::max(0.f, g.homeH - view);
  g.homeScroll = std::clamp(y, 0.f, most);
  Glide(g.homeList, Snap(0, -g.homeScroll), glide);
  if (g.homeThumb) Glide(g.homeThumb, Snap(LW - 4, g.homeScroll / most * (view - HomeThumbH())), glide);
}

static float ThumbH() { return std::max(24.f, LIST_H * LIST_H / g.listH); }

static void ListScroll(float to, bool glide = true) {
  if (!g.list) {  // not built yet
    g.scroll = 0;
    return;
  }
  g.scroll = std::clamp(to, 0.f, std::max(0.f, g.listH - LIST_H));
  Glide(g.list, Snap(0, -g.scroll), glide);
  if (g.thumb) Glide(g.thumb, Snap(LW - 4, g.scroll / (g.listH - LIST_H) * (LIST_H - ThumbH())), glide);
}

static void PaintRows(bool snap = true);
static void UpdateResThumb(bool show) {
  if (!g.resThumb) return;
  const float total = TotalResH();
  if (total <= RES_H + 1.f) {
    g.resThumb.StopAnimation(L"Opacity");
    g.resThumb.Opacity(0);
    return;
  }
  const float th = std::max(24.f, RES_H * RES_H / total);
  const float y = g.resScroll / (total - RES_H) * (RES_H - th);
  g.resThumb.Size({3.f, th});
  Glide(g.resThumb, Snap(CW - 4, y), show);
  if (show && g.shown) {
    if (g.motion) Animate(g.resThumb, L"Opacity", std::nullopt, .65f, 80ms, Ease(0, 0, .2f, 1));
    else g.resThumb.Opacity(.65f);
    SetTimer(g.hwnd, 15, 650, nullptr);
  }
}

static void ResScroll(float to, bool glide = true, bool snap = true) {
  g.resScroll = std::clamp(to, 0.f, std::max(0.f, TotalResH() - RES_H));
  PaintRows(snap);
  Glide(g.resList, Snap(0, -g.resScroll), glide);
  UpdateResThumb(glide);
}

static void ResIntoView(int i) {
  if (i < 0 || i >= int(g.results.size())) return;
  const float top = RowY(size_t(i)), bottom = top + RowH(size_t(i));
  if (top < g.resScroll) ResScroll(top);
  else if (bottom > g.resScroll + RES_H) ResScroll(bottom - RES_H);
}

static void Scroll(float dy) {
  if (g.popup) return;
  const Page page = Visible();
  auto at = [&] { return page == All ? g.scroll : page == Find ? g.resScroll : page == Home ? g.homeScroll : g.prefScroll; };
  const float before = at();
  if (page == Prefs) SetPrefScroll(g.prefScroll + dy, true);
  else if (page == All) ListScroll(g.scroll + dy);
  else if (page == Find) ResScroll(g.resScroll + dy);
  else if (page == Home) SetHomeScroll(g.homeScroll + dy, true);
  if (at() == before) return;
  SetHover(-1, -1);
  UnderCursor();
}

// ---- keyboard navigation: arrows pick the nearest element in that direction

static void ScrollIntoView(int row) {
  const D2D1_RECT_F r = g.rows[row].r;
  float next = g.scroll;
  if (r.top < next) next = r.top - 2;
  if (r.bottom > next + LIST_H) next = r.bottom - LIST_H + 2;
  if (next != g.scroll) ListScroll(next);
}

static void Navigate(float dx, float dy) {
  D2D1_RECT_F cur{PAD, ContentY() + 38, PAD, ContentY() + 38};  // nothing focused yet: start at the top left of the page
  float radius, best = FLT_MAX;
  if (g.popup && (g.hot < 0 || g.hots[g.hot].page != POP)) cur = Move(g.hots[g.popFirst].r, 0, -20);
  if (!(g.hot >= 0 && g.hots[g.hot].scrolls)) FocusRect(cur, radius);
  else cur = HotRect(g.hot);  // unclipped, so moving down from a half-visible row works
  const float cx = (cur.left + cur.right) / 2, cy = (cur.top + cur.bottom) / 2;
  int bestHot = -1, bestRow = -1;
  auto consider = [&](D2D1_RECT_F r, int hot, int row) {
    const float vx = (r.left + r.right) / 2 - cx, vy = (r.top + r.bottom) / 2 - cy;
    const float along = vx * dx + vy * dy, score = along + 2 * std::fabs(vx * dy - vy * dx);
    if (along > 1 && score < best) best = score, bestHot = hot, bestRow = row;
  };
  for (size_t i = 0; i < g.hots.size(); ++i)
    if (HotLive(i, false)) consider(HotRect(i), int(i), -1);
  if (!g.popup && Visible() == All)
    for (size_t i = 0; i < g.rows.size(); ++i) consider(Move(g.rows[i].r, PAD, ContentY() + LIST_Y - g.scroll), -1, int(i));
  if (bestHot < 0 && bestRow < 0) return;
  if (bestRow >= 0) ScrollIntoView(bestRow);
  if (bestHot >= 0 && g.hots[bestHot].scrolls) {  // keep a scrolling row on screen
    Hot const& h = g.hots[bestHot];
    const auto [top, bottom] = Band(h);
    const float now = ScrollOf(h);
    float to = now;
    if (h.r.top - to < top) to = h.r.top - top - 4;
    if (h.r.bottom - to > bottom) to = h.r.bottom - bottom + 4;
    if (to != now) h.page == Prefs ? SetPrefScroll(to, true) : SetHomeScroll(to, true);
  }
  SetHover(-1, -1);
  SetHover(bestHot, bestRow);
  SetRing(true);
}

// ---- search box and results

static std::wstring const& Field() { return g.renaming >= 0 ? g.rename : g.query; }  // text shown in the search box

static std::wstring ShortFolder(std::wstring_view path) {  // Bar file breadcrumb: "Documents › Projects"
  const size_t slash = path.find_last_of(L"\\/");
  if (slash == path.npos || slash == 0) return L"";
  std::wstring_view dir = path.substr(0, slash);
  const size_t prev = dir.find_last_of(L"\\/");
  if (prev == dir.npos) return std::wstring(dir);
  std::wstring_view leaf = dir.substr(prev + 1);
  const size_t prev2 = prev > 0 ? dir.rfind(L'\\', prev - 1) : dir.npos;
  std::wstring_view parent = prev2 == dir.npos ? dir.substr(0, prev) : dir.substr(prev2 + 1, prev - prev2 - 1);
  if (parent.empty() || parent.ends_with(L':') || !_wcsicmp(std::wstring(parent).c_str(), L"Users")) return std::wstring(leaf);
  return std::wstring(parent) + L" \x203A " + std::wstring(leaf);
}

static wchar_t const* BarTagLabel() {  // active prefix or filter chip pill shown inside Bar's command input
  if (!Bar()) return nullptr;
  switch (ParsePrefix(g.query).prefix) {
    case Prefix::Run: return L"Run";
    case Prefix::Calc: return L"Calc";
    case Prefix::Web: return L"Web";
    case Prefix::Files: return L"Files";
    case Prefix::Settings: return L"System";
    case Prefix::None: return g.chip != ChipAll ? kChips[g.chip] : nullptr;
  }
  return nullptr;
}
static float TagW() {
  const wchar_t* tag = BarTagLabel();
  return tag ? 22.f + TextWidth(tag, 11.5f, Font::Semibold) + 8.f : 0.f;
}
static void PaintLens(DC* dc) {
  if (g.renaming >= 0) return Text(dc, L"\xE8AC", 15, Font::Icon, {0, 0, 24, 24}, Sub(), DWRITE_TEXT_ALIGNMENT_CENTER);
  wchar_t const* glyph = L"\xE721";
  if (Bar()) {
    const Prefix p = ParsePrefix(g.query).prefix;
    if (p == Prefix::Run) glyph = L"\xE756";
    else if (p == Prefix::Calc) glyph = L"\xE8EF";
    else if (p == Prefix::Web) glyph = L"\xE774";
    else if (p == Prefix::Files) glyph = L"\xE8B7";
    else if (p == Prefix::Settings) glyph = L"\xE713";
  }
  Text(dc, glyph, 15, Font::Icon, {0, 0, 24, 24}, Sub(), DWRITE_TEXT_ALIGNMENT_CENTER);
}
static void PaintBarAction(DC* dc) {
  if (!Bar() || g.page == Prefs) return;
  const wchar_t* glyph = !g.query.empty() ? L"\xE711" : g.barQuick ? L"\xE70E" : L"\xE70D";
  Text(dc, glyph, !g.query.empty() ? 13.f : 11.f, Font::Icon, {0, 0, 40, 40}, Sub(), DWRITE_TEXT_ALIGNMENT_CENTER);
}
static void PaintSearchBar(DC* dc) {
  if (!Bar()) Fill(dc, {0, 0, SBW, BAR}, INNER, Layer());  // Bar: the text sits on the panel, as in Raycast
  if (const wchar_t* label = BarTagLabel()) {  // Bar: clean uniform mode/scope badge at the right end of the input
    const float w = 22.f + TextWidth(label, 11.5f, Font::Text);
    const D2D1_RECT_F tag{SBW - w - 6.f, BAR / 2 - 12.f, SBW - 6.f, BAR / 2 + 12.f};
    Fill(dc, tag, 12.f, Raised());
    if (g.hc) Outline(dc, tag, 12.f, Stroke(), 1.f);
    Text(dc, label, 11.5f, Font::Text, tag, Ink(), DWRITE_TEXT_ALIGNMENT_CENTER);
  }
  std::wstring_view q = Field();
  if (q.empty()) {
    auto hint = Ink();
    hint.a = .54f;
    wchar_t const* prompt = g.renaming >= 0 ? L"Folder name, then press Enter"
                          : Bar()           ? L"Type a command or search apps, math, files..."
                          : !Classic()      ? L"Search for apps, settings, and files"
                          : SBW >= 230      ? L"Search programs and files"
                                            : L"Search";
    Text(dc, prompt, QS(), Font::Text, {QX() + 3, 0, SBW - 14 - TagW(), BAR}, hint);  // clear of the caret
  } else {
    DWORD a = 0, b = 0;
    SendMessageW(g.edit, EM_GETSEL, WPARAM(&a), LPARAM(&b));
    const float x = QX() + g.queryShift;
    dc->PushAxisAlignedClip({QX(), 0, SBW - 14 - TagW(), BAR}, D2D1_ANTIALIAS_MODE_ALIASED);
    if (a != b) {
      auto sel = Accent();
      sel.a = .35f;
      Fill(dc, {x + TextWidth(q.substr(0, a), QS(), Font::Text), BAR / 2 - 12, x + TextWidth(q.substr(0, b), QS(), Font::Text), BAR / 2 + 12}, 4, sel);
    }
    Text(dc, q, QS(), Font::Text, {x, 0, x + 10000, BAR}, Ink());
    dc->PopAxisAlignedClip();
  }
  if (!Bar() && g.hc) Outline(dc, {0, 0, SBW, BAR}, INNER, Stroke(), 1);
}

static void DrawKeycap(DC* dc, std::wstring_view label, D2D1_RECT_F r, bool icon = false) {
  Fill(dc, r, 6.f, Raised());
  if (g.hc) Outline(dc, r, 6.f, Stroke(), 1.f);
  Text(dc, label, 10.5f, icon ? Font::Icon : Font::Text, r, Sub(), DWRITE_TEXT_ALIGNMENT_CENTER);
}

static void PaintBarFoot(DC* dc) {
  const float fh = g.set.compact ? 32.f : 36.f, mid = (1.f + fh) / 2.f;
  Fill(dc, {0, 0, W, fh}, 0, T().light ? Rgb(0, .035f) : Rgb(T().tint, .035f));
  Fill(dc, {0, 0, W, 1}, 0, Stroke());
  for (auto& r : g.footChips) r = {};
  g.footPrimary = {}, g.footActions = {};

  // Left: interactive scope pills (All · Apps · Files · Settings) or active prefix/Quick Access status
  const Prefix pref = ParsePrefix(g.query).prefix;
  if (!g.query.empty() && pref == Prefix::None) {
    float x = PAD + 4.f;
    for (int c = 0; c < 4; ++c) {
      const bool on = c == g.chip;
      const float tw = TextWidth(kChips[c], 11.5f, Font::Text) + 16.f;
      const D2D1_RECT_F pill{x, mid - 10.f, x + tw, mid + 10.f};
      g.footChips[c] = pill;
      if (on) Fill(dc, pill, 10.f, Raised());
      if (on && g.hc) Outline(dc, pill, 10.f, Stroke(), 1.f);
      Text(dc, kChips[c], 11.5f, on ? Font::Semibold : Font::Text, pill, on ? Ink() : Sub(), DWRITE_TEXT_ALIGNMENT_CENTER);
      x += tw + 4.f;
    }
    const D2D1_RECT_F tabCap{x + 4.f, mid - 9.f, x + 32.f, mid + 9.f};
    DrawKeycap(dc, L"Tab", tabCap);
  } else {
    std::wstring status;
    if (g.query.empty()) status = L"Quick Access  \x2022  / Run   = Calc   ? Web   : System";
    else if (pref == Prefix::Run) status = L"Run Command";
    else if (pref == Prefix::Calc) status = L"Calculator";
    else if (pref == Prefix::Web) status = L"Web Search";
    else if (pref == Prefix::Files) status = L"File Search";
    else status = L"System & Settings";
    if (!g.query.empty() && !g.results.empty())
      status += std::format(L"  \x2022  {} {}", g.results.size(), g.results.size() == 1 ? L"result" : L"results");
    Text(dc, status, 11.5f, Font::Text, {PAD + 8.f, mid - 10.f, W - 220.f, mid + 10.f}, Sub());
  }

  // Right: dynamic Primary Action + Enter keycap, and Actions + Ctrl+K keycaps
  if (g.results.empty()) return;
  Result const& sel = g.results[std::clamp<size_t>(g.sel, 0, g.results.size() - 1)];
  float rx = W - PAD - 4.f;
  const bool hasActions = sel.kind == Kind::App || sel.kind == Kind::File || sel.kind == Kind::Calc || sel.kind == Kind::Run;
  if (hasActions) {
    const D2D1_RECT_F kCap{rx - 18.f, mid - 9.f, rx, mid + 9.f};
    const D2D1_RECT_F ctrlCap{kCap.left - 30.f, mid - 9.f, kCap.left - 3.f, mid + 9.f};
    const float lw = TextWidth(L"Actions", 11.5f, Font::Text);
    const float left = ctrlCap.left - lw - 6.f;
    g.footActions = {left - 4.f, mid - 11.f, rx + 2.f, mid + 11.f};
    Text(dc, L"Actions", 11.5f, Font::Text, {left, mid - 10.f, ctrlCap.left - 4.f, mid + 10.f}, Sub());
    DrawKeycap(dc, L"Ctrl", ctrlCap);
    DrawKeycap(dc, L"K", kCap);
    rx = left - 12.f;
    Fill(dc, {rx, mid - 6.f, rx + 1.f, mid + 6.f}, 0, Stroke());
    rx -= 10.f;
  }
  wchar_t const* verb = sel.kind == Kind::Calc   ? L"Copy Answer"
                      : sel.kind == Kind::Run    ? L"Run"
                      : sel.kind == Kind::Web    ? L"Search"
                      : sel.kind == Kind::Prefix ? L"Use"
                                                 : L"Open";
  const D2D1_RECT_F enterCap{rx - 22.f, mid - 9.f, rx, mid + 9.f};
  const float vw = TextWidth(verb, 11.5f, Font::Text);
  const float vLeft = enterCap.left - vw - 6.f;
  g.footPrimary = {vLeft - 4.f, mid - 11.f, rx + 2.f, mid + 11.f};
  Text(dc, verb, 11.5f, Font::Text, {vLeft, mid - 10.f, enterCap.left - 4.f, mid + 10.f}, Ink());
  DrawKeycap(dc, L"\xE751", enterCap, true);
}

static void UpdateBarFoot() {
  if (Bar() && g.barFoot) Repaint(g.barFoot, g.scale, PaintBarFoot);
  if (Bar() && g.barAction) Repaint(g.barAction, g.scale, PaintBarAction);
}

static void Blink() {  // caret blink runs on the compositor; stopped in Hide()
  g.caret.StopAnimation(L"Opacity");
  g.caret.Opacity(1);
  const UINT t = GetCaretBlinkTime();
  if (!g.shown || !g.motion || t == INFINITE) return;
  auto a = g.comp.CreateScalarKeyFrameAnimation();
  a.InsertKeyFrame(0, 1);
  a.InsertKeyFrame(.5f, 1);
  a.InsertKeyFrame(.501f, 0);
  a.InsertKeyFrame(1, 0);
  a.Duration(ms(2 * t));
  a.IterationBehavior(wuc::AnimationIterationBehavior::Forever);
  g.caret.StartAnimation(L"Opacity", a);
}

static size_t Caret() {  // caret position: the end of the selection the user is moving
  DWORD a = 0, b = 0;
  SendMessageW(g.edit, EM_GETSEL, WPARAM(&a), LPARAM(&b));
  return g.selecting && b == g.selAnchor ? a : b;
}

static void UpdateSearchBar(bool typed) {  // typed: the caret keeps up with the text instead of gliding after it
  const size_t caret = std::min(Caret(), Field().size());
  const float box = SBW - 14 - TagW() - QX() - 2, caretX = TextWidth(std::wstring_view(Field()).substr(0, caret), QS(), Font::Text);
  g.queryShift = std::min(0.f, box - caretX);
  Repaint(g.searchBar, g.scale, PaintSearchBar);
  if (Bar()) {
    if (g.lens) Repaint(g.lens, g.scale, PaintLens);
    if (g.barAction) Repaint(g.barAction, g.scale, PaintBarAction);
  }
  const float3 at = Snap(PAD + QX() + g.queryShift + caretX, SearchY() + BAR / 2 - 10);
  if (g.motion && g.shown && !typed) Animate(g.caret, L"Offset", std::nullopt, at, 55ms, Ease(.2f, .8f, .3f, 1));
  else g.caret.StopAnimation(L"Offset"), g.caret.Offset(at);
  Blink();
}

static D2D1_RECT_F TextBox() { return {PAD + 40, SearchY(), PAD + SBW - 8, SearchY() + BAR}; }  // mouse area of the search text

static size_t CharAt(float x) {  // nearest character boundary to a panel x
  return TextCharAt(Field(), QS(), Font::Text, x - (PAD + QX() + g.queryShift));
}


static void PaintChips(DC* dc) {
  for (int c = 0; c < 4; ++c) {
    const bool on = c == g.chip;
    Text(dc, kChips[c], 12, Font::Text, g.chipRects[c], on ? OnAccent() : Ink(), DWRITE_TEXT_ALIGNMENT_CENTER);
  }
}

static void PaintRow(DC* dc, size_t i) {  // one result, at 0
  if (g.results.empty()) return Text(dc, L"No matches", 14, Font::Text, {18, 0, CW, RROW}, Sub());
  Result const& r = g.results[i];
  const float rh = RowH(i), mid = rh / 2.f;
  // Bar: clean Raycast-style split Calculator Hero Card when row 0 is a math evaluation
  if (Bar() && i == 0 && r.kind == Kind::Calc) {
    const std::wstring expr(ParsePrefix(g.query).body);
    const float halfW = CW / 2.f;
    auto exprCol = Ink();
    exprCol.a = .8f;
    Text(dc, expr, 17, Font::Text, {24, mid - 22, halfW - 26, mid + 4}, exprCol, DWRITE_TEXT_ALIGNMENT_CENTER);
    Text(dc, L"Expression", 11.5f, Font::Text, {24, mid + 8, halfW - 26, mid + 26}, Sub(), DWRITE_TEXT_ALIGNMENT_CENTER);
    const D2D1_RECT_F badge{halfW - 13, mid - 13, halfW + 13, mid + 13};
    Fill(dc, badge, 13, Raised());
    Text(dc, L"\xE72A", 11, Font::Icon, badge, Sub(), DWRITE_TEXT_ALIGNMENT_CENTER);
    Text(dc, r.name, 25, Font::Semibold, {halfW + 24, mid - 26, CW - 20, mid + 6}, Ink(), DWRITE_TEXT_ALIGNMENT_CENTER);
    Text(dc, L"Answer  \x2022  Enter to copy", 11.5f, Font::Text, {halfW + 24, mid + 8, CW - 20, mid + 26}, Sub(), DWRITE_TEXT_ALIGNMENT_CENTER);
    return;
  }
  const float half = Bar() ? 11.f : g.set.compact ? 12.f : 14.f;
  const D2D1_RECT_F tile{30.f - half, mid - half, 30.f + half, mid + half};
  if (r.icon) {
    Image(dc, r.icon.get(), tile);
  } else {
    Fill(dc, tile, half * .6f, Raised());  // uniform neutral icon tile matching Modern & Classic
    static constexpr wchar_t const* kGlyphs[] = {L"\xE8EF", L"\xE756", L"\xE71D", L"\xE713", L"\xE8A5", L"\xE774", L"\xE7E8", L"\xE756"};
    const wchar_t* glyph = r.kind == Kind::Prefix ? (r.target.starts_with(L"/") ? L"\xE756" : r.target.starts_with(L"=") ? L"\xE8EF" : r.target.starts_with(L"?") ? L"\xE774" : L"\xE713")
                                                  : kGlyphs[int(r.kind)];
    Text(dc, glyph, half + 2, Font::Icon, tile, Ink(), DWRITE_TEXT_ALIGNMENT_CENTER);
  }
  if (Bar()) {  // Uniform clean one-line command row: name, muted inline detail/breadcrumb, plain kind label on the right
    const bool hasMore = int(i) == g.sel && (r.kind == Kind::App || r.kind == Kind::File);
    const float right = hasMore ? CW - 44.f : CW - 14.f;
    static constexpr wchar_t const* kKinds[] = {L"Copy result", L"Command", L"Application", L"Settings", L"File", L"Web", L"System", L"Shortcut"};
    std::wstring kindLabel = r.kind == Kind::File && !r.sub.empty() ? r.sub : kKinds[int(r.kind)];
    const float kindX = right - TextWidth(kindLabel, 12, Font::Text);
    const float nameR = std::min(58.f + TextWidth(r.name, 14, Font::Semibold) + 3.f, kindX - 16.f);
    TextHit(dc, r.name, 14, {58.f, 0, nameR, rh}, Ink(), r.hit, r.hitLen, Ink());
    std::wstring detail;
    if (r.kind == Kind::File) detail = ShortFolder(r.target);
    else if (!r.sub.empty() && r.kind != Kind::Calc && r.kind != Kind::Web && r.sub != kindLabel) detail = r.sub;
    if (!detail.empty() && nameR + 10.f < kindX - 16.f)
      Text(dc, detail, 12, Font::Text, {nameR + 10.f, 0, kindX - 16.f, rh}, Sub());
    Text(dc, kindLabel, 12, Font::Text, {kindX, 0, right, rh}, Sub());
    if (hasMore)
      Text(dc, L"\xE712", 15, Font::Icon, {CW - 40.f, 0, CW - 10.f, rh}, Ink(), DWRITE_TEXT_ALIGNMENT_CENTER);
    return;
  }
  // Modern & Classic: selected row's More and Enter buttons (PaintPill) sit at the right end.
  const float right = int(i) != g.sel ? CW - 14 : r.kind == Kind::App || r.kind == Kind::File ? CW - 90 : CW - 50;
  if (r.sub.empty()) {
    TextHit(dc, r.name, 14, {58, 0, right, rh}, Ink(), r.hit, r.hitLen, Ink());
  } else {
    TextHit(dc, r.name, 14, {58, mid - 19, right, mid + 1}, Ink(), r.hit, r.hitLen, Ink());
    Text(dc, r.sub, 12, Font::Text, {58, mid + 2, right, mid + 19}, Sub());
  }
}

// Paints row i into its surface unless it shows the same already: most of a keystroke's time is painting rows.
static void PaintResRow(size_t i) {
  const float rh = RowH(i);
  std::wstring sig;
  if (i < g.results.size()) {
    Result const& r = g.results[i];
    sig = std::format(L"{}\n{}\n{}\n{} {} {} {} {} {} {} {} {}", r.name, r.sub, r.target, int(r.kind), r.hitLen ? r.hit : 0, r.hitLen,
                      static_cast<void const*>(r.icon.get()), T().text, T().sub, T().accent, int(rh), BarHero() ? g.query : L"") +
          (int(i) == g.sel ? L"*" : L"");
  }
  const Draw draw = [i](DC* dc) { PaintRow(dc, i); };
  if (i == g.resRows.size()) {
    g.resRows.push_back(Paint(CW, rh, g.scale, draw));
    g.resRowH.resize(i);
    g.resRowH.push_back(rh);
    g.resSig.resize(i);  // a rebuild dropped the surfaces: their texts go too
    g.resSig.push_back(std::move(sig));
  } else if (g.resRowH[i] != rh) {
    // Surface height changed (entering/leaving Bar Calculator Hero Card): replace surface & Live visual cleanly.
    g.resultsView.Children().Remove(g.resLive[i].body);
    g.resRows[i] = Paint(CW, rh, g.scale, draw);
    g.resRowH[i] = rh;
    g.resSig[i] = std::move(sig);
    const bool hero = Bar() && i == 0 && BarHero();
    g.resLive[i] = Lift(g.resRows[i], g.resultsView, {0, 0, CW, rh}, hero ? 0.f : 14.f, hero ? 0.f : 46.f);
    g.resLive[i].base = Snap(0, RowY(i));
    g.resLive[i].body.Offset(g.resLive[i].base);
  } else if (g.resSig[i] != sig) {
    Repaint(g.resRows[i], g.scale, draw);
    g.resSig[i] = std::move(sig);
  }
}

// A keystroke paints the rows in view, not all 60; scrolling paints the next ones as they come up.
static void PaintRows(bool snap) {
  size_t n = 1;
  if (!g.results.empty()) {
    n = 0;
    while (n < g.results.size() && RowY(n) < g.resScroll + RES_H + RROW) ++n;
    if (!n) n = 1;
  }
  for (; g.resPainted < n; ++g.resPainted) {
    const size_t i = g.resPainted;
    const bool fresh = i == g.resRows.size();
    PaintResRow(i);
    const float rh = RowH(i);
    if (fresh) {
      const bool hero = Bar() && i == 0 && BarHero();
      g.resLive.push_back(Lift(g.resRows[i], g.resultsView, {0, 0, CW, rh}, hero ? 0.f : 14.f, hero ? 0.f : 46.f));
      g.resLive[i].base = Snap(0, RowY(i));
      g.resLive[i].body.Offset(g.resLive[i].base);
    } else {
      g.resLive[i].base = Snap(0, RowY(i));
      g.resLive[i].body.IsVisible(true);
      if (snap) {
        g.resLive[i].body.Offset(g.resLive[i].base);
        SetNow(g.resLive[i].body, L"Offset", g.resLive[i].base);
        g.resLive[i].body.StopAnimation(L"Opacity");
        g.resLive[i].body.Opacity(1.f);
      }
    }
  }
}

static void PaintPill(DC* dc) {
  const size_t i = g.results.empty() ? 0 : std::min<size_t>(g.sel, g.results.size() - 1);
  const float ph = RowH(i), mid = ph / 2.f;
  // Uniform clean borderless highlight pill across Modern, Classic, and Bar (matches Classic hover)
  Fill(dc, {0, 0, CW, ph}, INNER, g.results.empty() ? Layer() : Lit(g.results[i].icon, Layer()));
  if (g.hc) Outline(dc, {0, 0, CW, ph}, INNER, Stroke(), 1);
  if (Bar()) return;  // Bar shows Enter & Actions cleanly in its bottom command bar
  if (!g.results.empty() && (g.results[i].kind == Kind::App || g.results[i].kind == Kind::File))
    Text(dc, L"\xE712", 16, Font::Icon, {CW - 84, mid - 17, CW - 50, mid + 17}, Ink(), DWRITE_TEXT_ALIGNMENT_CENTER);  // More
  const D2D1_RECT_F key{CW - 38, mid - 12, CW - 8, mid + 12};  // an Enter keycap: Enter or a click opens the row
  Fill(dc, key, 8, Raised());
  if (g.hc) Outline(dc, key, 8, Stroke(), 1);
  Text(dc, L"\xE751", 13, Font::Icon, key, Ink(), DWRITE_TEXT_ALIGNMENT_CENTER);
}

static void UpdatePill() {
  if (!g.pill) return;
  g.pill.IsVisible(!g.results.empty());
  if (g.results.empty()) return;
  const float needH = RowH(size_t(g.sel));
  if (g.pillH != needH && g.resList) {
    const float3 was = g.pill.Offset();
    g.resList.Children().Remove(g.pill);
    g.pill = Paint(CW, needH, g.scale, PaintPill);
    g.pillH = needH;
    g.pill.Offset(was);
    g.resList.Children().InsertAtBottom(g.pill);
    return;
  }
  Repaint(g.pill, g.scale, PaintPill);  // "More" only for apps and files
}

static void SideFor(Page p);
// Changes the page on screen to Visible(): the old one leaves while the new one enters with Vain-style spring & micro-scale.
static void Turn(float3 shift, bool animate) {
  const Page from = std::exchange(g.at, Visible()), to = g.at;
  for (int i : {Home, All, Find, Prefs}) {
    if (i == from && animate) continue;  // still arriving, or about to leave
    auto& p = g.pages[i];
    p.IsVisible(i == to);
    p.StopAnimation(L"Opacity");
    p.Offset({0, 0, 0}), p.Opacity(1), p.Scale({1, 1, 1});
    SetNow(p, L"Offset", float3{0, 0, 0});
    SetNow(p, L"Scale", float3{1, 1, 1});
  }
  SideFor(to);
  if (!animate || from == to) return;
  auto batch = g.comp.CreateScopedBatch(wuc::CompositionBatchTypes::Animation);
  Animate(g.pages[from], L"Offset", std::nullopt, shift * -0.7f, 80ms, Ease(.32f, 0, .67f, 1));
  Animate(g.pages[from], L"Opacity", std::nullopt, 0.f, 75ms, Ease(.32f, 0, .67f, 1));
  batch.End();
  batch.Completed([v = g.pages[from], from](auto&&, auto&&) {
    if (g.at != from || v != g.pages[from]) v.IsVisible(false);
  });
  g.pages[to].CenterPoint({CW / 2.f, CH / 2.f, 0});
  Go(g.pages[to], L"Offset", shift, float3{0, 0, 0}, Look().page);
  Go(g.pages[to], L"Scale", float3{.985f, .985f, 1}, float3{1, 1, 1}, Look().page);
  Animate(g.pages[to], L"Opacity", 0.f, 1.f, 85ms, Ease(0, 0, .2f, 1));
}

static void SideFor(Page p) {  // Classic: the right column shows on Home and All; search and settings use the full width
  const bool on = p == Home || p == All;
  if (!g.side || on == g.sideOn) return;
  g.sideOn = on;
  if (g.motion && g.shown) Animate(g.side, L"Opacity", std::nullopt, on ? 1.f : 0.f, on ? 120ms : 80ms, Ease(0, 0, .2f, 1));
  else g.side.Opacity(on ? 1.f : 0.f);
}

// A row's identity between two searches. The calculator, run and web rows follow the text, so their kind alone names them.
static std::wstring RowKey(Result const& r) {
  std::wstring key(1, wchar_t(L'0' + int(r.kind)));
  return r.kind == Kind::Calc || r.kind == Kind::Run || r.kind == Kind::Web ? key : key + r.target;
}

static std::vector<Result> BuildQuickResults() {  // Bar Quick Access drawer: recent/pinned apps + command starters
  std::vector<Result> out;
  auto seen = [&](std::wstring const& target) {
    return std::ranges::any_of(out, [&](Result const& r) { return r.target == target; });
  };
  for (auto const& [target, at] : g.set.used) {
    if (out.size() >= 4) break;
    if (int i = AppIndex(target); i >= 0 && !seen(target))
      out.push_back({Kind::App, g.apps[i].name, L"Recent", g.apps[i].target, g.apps[i].icon});
  }
  for (auto const& p : g.set.pins) {
    if (out.size() >= 5) break;
    if (!p.folder.empty() || p.apps.empty()) continue;
    if (int i = AppIndex(p.apps[0]); i >= 0 && !seen(p.apps[0]))
      out.push_back({Kind::App, g.apps[i].name, L"Pinned", g.apps[i].target, g.apps[i].icon});
  }
  out.push_back({Kind::Prefix, L"Run shell command", L"Prefix /  \x2022  wt, powershell, ipconfig...", L"/ "});
  out.push_back({Kind::Prefix, L"Quick calculator", L"Prefix =  \x2022  math, powers (^), percentages (%)", L"= "});
  out.push_back({Kind::Prefix, L"Search the web", L"Prefix ?  \x2022  instant browser search", L"? "});
  out.push_back({Kind::Prefix, L"System & settings", L"Prefix :  \x2022  Windows settings and power actions", L": "});
  return out;
}

static void UpdateResults() {
  std::vector<std::wstring> before;  // the rows on screen, top to bottom
  std::vector<float> beforeY;
  const bool wasFind = g.at == Find;
  const bool hadPill = g.pill && g.pill.IsVisible();
  const float slide = std::exchange(g.slide, 0.f);
  if (wasFind && !slide)
    for (size_t i = 0; i < std::min(g.resPainted, g.results.size()); ++i)
      before.push_back(RowKey(g.results[i])), beforeY.push_back(RowY(i));
  // Files or apps can arrive after the user moved the selection: it stays on its row's item. A new query sets g.sel to 0 first.
  Result chosen{};
  if (g.sel > 0 && g.sel < int(g.results.size())) chosen = g.results[g.sel];
  if (g.query.empty() && Bar() && g.barQuick && g.page == Home)
    g.results = BuildQuickResults();
  else
    g.results = Search(g.query, g.chip, g.apps, g.files, g.set.used, g.set.settings, g.tasks);
  if (!chosen.name.empty()) {
    const auto it = std::ranges::find_if(g.results, [&](Result const& r) { return r.kind == chosen.kind && r.target == chosen.target; });
    if (it != g.results.end()) g.sel = int(it - g.results.begin());
    else g.sel = 0, g.resScroll = 0;
  }
  g.sel = std::clamp(g.sel, 0, std::max(0, int(g.results.size()) - 1));
  Refit();
  Need(Visible());
  Turn({0, 8, 0}, g.motion && g.shown);  // search starts or ends: the new page rises into place
  g.resPainted = 0;
  if (Visible() != Find) {  // keeps one screen of row surfaces and frees the rest of a long list
    UpdateBarFoot();
    while (g.resRows.size() > size_t(std::max(1.f, RES_H / (RROW + 2))) + 1) {
      g.resultsView.Children().Remove(g.resLive.back().body);
      g.resRows.pop_back(), g.resRowH.pop_back(), g.resLive.pop_back();
      if (g.resSig.size() > g.resRows.size()) g.resSig.resize(g.resRows.size());
    }
    return;
  }
  for (auto& row : g.resLive) row.body.IsVisible(false);
  if (g.chips) {
    Repaint(g.chips, g.scale, PaintChips);
    const auto r = g.chipRects[g.chip];
    const float2 at{r.left, r.top}, size{r.right - r.left, r.bottom - r.top};
    if (g.motion && g.shown) Go(g.chipShape, L"Offset", std::nullopt, at, Look().page), Go(g.chipShape, L"Size", std::nullopt, size, Look().page);
    else g.chipShape.Offset(at), g.chipShape.Size(size), SetNow(g.chipShape, L"Offset", at), SetNow(g.chipShape, L"Size", size);
  }
  UpdatePill();
  UpdateBarFoot();
  const float3 pillTo = Snap(0, RowY(size_t(g.sel)));
  if (g.motion && g.shown && wasFind && hadPill) {
    Go(g.pill, L"Offset", std::nullopt, pillTo, Look().move);
  } else {
    g.pill.Offset(pillTo);
    SetNow(g.pill, L"Offset", pillTo);
    if (g.motion && g.shown && !g.results.empty()) Animate(g.pill, L"Opacity", 0.f, 1.f, 75ms, Ease(0, 0, .2f, 1));
    else g.pill.Opacity(1.f);
  }
  ResScroll(g.resScroll, false, false);  // fewer rows than before: back in range; loop below positions/animates every row
  const bool move = g.motion && g.shown;
  for (size_t i = 0, fresh = 0; i < g.resPainted; ++i) {  // rows that stay glide smoothly; new rows snap to their exact slot
    Live const& l = g.resLive[i];
    if (!move) {
      l.body.Offset(l.base);
      SetNow(l.body, L"Offset", l.base);
      l.body.StopAnimation(L"Opacity");
      l.body.Opacity(1.f);
    }
    if (l.icon) {
      const float k = move && int(i) == g.sel ? Look().pop : 1;
      l.icon.Scale({k, k, 1});
      SetNow(l.icon, L"Scale", float3{k, k, 1});
    }
    if (!move || g.results.empty()) continue;
    const auto it = std::ranges::find(before, RowKey(g.results[i]));
    if (it != before.end()) {
      const float oldY = beforeY[size_t(it - before.begin())];
      if (std::fabs(oldY - l.base.y) > .5f) Go(l.body, L"Offset", Snap(0, oldY), l.base, Look().move);
      // When oldY == l.base.y, leave any running spring to l.base untouched so fast keystrokes finish gliding into place!
      l.body.StopAnimation(L"Opacity"), l.body.Opacity(1.f);
      continue;
    }
    if (!slide) {
      // New row occupying slot i: cleanly replace any prior spring on this slot and fade in at its exact position.
      l.body.Offset(l.base);
      SetNow(l.body, L"Offset", l.base);
      Animate(l.body, L"Opacity", .45f, 1.f, 65ms, Ease(0, 0, .2f, 1));
      continue;
    }
    const ms at = ms(std::min<size_t>(fresh++, 8) * 8);
    Go(l.body, L"Offset", l.base + float3{slide, 0, 0}, l.base, Look().page, at);
    Animate(l.body, L"Opacity", 0.f, 1.f, 95ms, Ease(0, 0, .2f, 1), at);
  }
}

static void OnQuery() {  // EN_CHANGE from the edit control
  std::wstring q(GetWindowTextLengthW(g.edit), L'\0');
  GetWindowTextW(g.edit, q.data(), int(q.size()) + 1);
  if (g.renaming >= 0) {
    g.rename = std::move(q);
    return UpdateSearchBar();
  }
  if (g.query.empty() != q.empty()) {
    ClosePopup();
    SetHover(-1, -1);
  }
  if (!q.empty()) g.barQuick = false;
  g.query = std::move(q);
  g.sel = 0, g.resScroll = 0;
  // File rows stay while the new search runs, so the list does not jump; those that no longer match go at once.
  const std::wstring_view body = ParsePrefix(g.query).body;
  std::erase_if(g.files, [&](Result const& f) { return body.empty() || !NameMatches(f.name, body); });
  ++g.gen;  // file results for older text are dropped
  FileSearch(g.hwnd, WM_APP_FILES, g.set.files ? g.query : L"", g.gen, g.iconPx);  // empty: stops a search still running
  UpdateResults();
  UpdateSearchBar(true);
}

static void DeleteWordLeft() {  // Ctrl+Backspace; the plain edit control would type a box character
  DWORD a = 0, b = 0;
  SendMessageW(g.edit, EM_GETSEL, WPARAM(&a), LPARAM(&b));
  if (a == b) {
    std::wstring_view q = Field();
    while (a > 0 && q[a - 1] == L' ') --a;
    while (a > 0 && q[a - 1] != L' ') --a;
  }
  SendMessageW(g.edit, EM_SETSEL, a, b);
  SendMessageW(g.edit, EM_REPLACESEL, TRUE, LPARAM(L""));
}

// Keys reach the edit control, which keeps focus while the menu is open. Returns true when handled.
static bool OnKey(UINT vk) {
  const bool searching = Visible() == Find, shift = GetKeyState(VK_SHIFT) < 0, ctrl = GetKeyState(VK_CONTROL) < 0;
  switch (vk) {
    case VK_ESCAPE:  // steps back: popup, rename, query, Quick Access, page, menu
      if (g.popup) ClosePopup();
      else if (g.renaming >= 0) EndRename(false);
      else if (!g.query.empty()) SetWindowTextW(g.edit, L"");
      else if (g.barQuick) g.barQuick = false, UpdateResults(), UpdateSearchBar();
      else if (g.page != Home) ShowPage(Home);
      else Hide(true);
      return true;
    case VK_RETURN:
      if (g.renaming >= 0 && !g.popup) EndRename(true);
      else if (searching && !g.popup && !g.results.empty() && g.hot < 0) RunResult(g.sel, ctrl && shift);  // Ctrl+Shift+Enter: as administrator
      else if (searching && !g.popup && g.results.empty() && g.hot < 0) Shake(g.lens, g.lens.Offset());
      else Activate();
      return true;
    case VK_TAB:
      if (!g.query.empty() && !g.popup && ParsePrefix(g.query).prefix == Prefix::None) {
        g.chip = Chip((g.chip + (shift ? 3 : 1)) % 4);
        g.slide = shift ? -26.f : 26.f;
        g.sel = 0, g.resScroll = 0;
        UpdateResults();
      }
      return true;
    case VK_UP:
    case VK_DOWN:
      if (vk == VK_DOWN && Bar() && g.query.empty() && !g.barQuick && g.page == Home && !g.popup && g.hot < 0) {
        g.barQuick = true;
        g.sel = 0, g.resScroll = 0;
        UpdateResults();
        UpdateSearchBar();
        return true;
      }
      if (searching && !g.popup && g.hot < 0) {
        if (vk == VK_UP && g.sel == 0 && g.barQuick && g.query.empty()) {
          g.barQuick = false;
          UpdateResults();
          UpdateSearchBar();
          return true;
        }
        Select(g.sel + (vk == VK_DOWN ? 1 : -1));
        ResIntoView(g.sel);
        NotifyWinEvent(EVENT_OBJECT_FOCUS, g.hwnd, OBJID_CLIENT, LONG(g.hots.size() + g.rows.size() + g.sel + 1));
      }
      else Navigate(0, vk == VK_DOWN ? 1.f : -1.f);
      return true;
    case VK_PRIOR:
    case VK_NEXT:
      if (!searching || g.popup || g.hot >= 0) return false;
      Select(std::clamp(g.sel + (vk == VK_NEXT ? 1 : -1) * std::max(1, int(RES_H / (RROW + 2))), 0, std::max(0, int(g.results.size()) - 1)));
      ResIntoView(g.sel);
      NotifyWinEvent(EVENT_OBJECT_FOCUS, g.hwnd, OBJID_CLIENT, LONG(g.hots.size() + g.rows.size() + g.sel + 1));
      return true;
    case VK_LEFT:
    case VK_RIGHT:
      if ((!g.query.empty() || g.renaming >= 0) && !g.popup) return false;  // moves the caret
      Navigate(vk == VK_RIGHT ? 1.f : -1.f, 0);
      return true;
    case VK_APPS:
      Context(true);
      return true;
    case VK_F10:
      if (!shift) return false;
      Context(true);
      return true;
    case 'K':
      if (!ctrl || !searching || g.popup || g.results.empty()) return false;
      Context(true);
      return true;
    case 'A':
      if (!ctrl) return false;
      SendMessageW(g.edit, EM_SETSEL, 0, -1);
      return true;
    case VK_BACK:
      if (!ctrl) return false;
      DeleteWordLeft();
      return true;
  }
  return false;
}

static LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_NCHITTEST) return HTTRANSPARENT;  // the menu handles the mouse; it draws the text where the edit is not
  if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && OnKey(UINT(wp))) {
    UpdateSearchBar();
    return 0;
  }
  if (msg == WM_CHAR && wcschr(L"\r\n\x1b\t\x01\x0b\x7f", wchar_t(wp))) return 0;  // keys handled above; the edit would beep or type them
  const unsigned gen = g.gen;
  DWORD a = 0, b = 0, c = 0, d = 0;
  CallWindowProcW(g.editProc, hwnd, EM_GETSEL, WPARAM(&a), LPARAM(&b));
  LRESULT r = CallWindowProcW(g.editProc, hwnd, msg, wp, lp);
  // The caret or selection may have moved. A changed query already repainted the bar (OnQuery).
  if ((msg == WM_KEYDOWN || msg == WM_CHAR) && gen == g.gen) {
    CallWindowProcW(g.editProc, hwnd, EM_GETSEL, WPARAM(&c), LPARAM(&d));
    if (a != c || b != d) UpdateSearchBar();
  }
  return r;
}

// ---- building the visual tree

static Hot& AddHot(D2D1_RECT_F r, float radius, int page, std::function<void()> act) {
  return g.hots.emplace_back(Hot{r, radius, page, std::move(act)});
}

static std::function<void()> Opener(std::wstring target) {
  return [target = std::move(target)] {
    Launch(target);
    Hide();
  };
}

// A pill button with an optional chevron, as in the page headers.
static D2D1_RECT_F HeaderButton(DC* dc, std::wstring_view label, wchar_t const* glyph, bool glyphFirst, float right = CW) {
  const float bw = 10 + 9 + 8 + TextWidth(label, 12, Font::Text) + 10;
  const D2D1_RECT_F b{right - bw, 1, right, 29};
  if (dc) {
    Fill(dc, b, 14, Layer());
    const float gx = glyphFirst ? b.left + 10 : b.right - 19, tx = glyphFirst ? b.left + 27 : b.left + 10;
    Text(dc, glyph, 9, Font::Icon, {gx, 0, gx + 9, 30}, Ink());
    Text(dc, label, 12, Font::Text, {tx, 0, b.right, 30}, Ink());
  }
  return b;
}

// A page's title and its Back button.
static void BackButton(wuc::ContainerVisual const& page, wchar_t const* title, float size, Page p, float w) {
  const auto b = HeaderButton(nullptr, L"Back", L"", true, w);
  const auto all = Paint(w, 30, g.scale, [&](DC* dc) {
    Text(dc, title, size, Font::Semibold, {8, 0, w / 2, 30}, Ink());
    HeaderButton(dc, L"Back", L"\xE76B", true, w);
  });
  Place(page, Slice(all, {0, 0, Snap(b.left, 0).x, 30}), 0, 0);
  Hot& h = AddHot(Move(b, PAD, ContentY()), 14, p, [] { ShowPage(Home); });
  h.name = L"Back";
  h.live = Lift(all, page, {b.left, 0, b.right, 30});
}

static D2D1_RECT_F SlotRect(size_t k) {  // pinned tile k, page coordinates
  const float x = float(k % 6) * (TILE_W + 4), y = 38.f + float(k / 6) * (TILE_H + 4);
  return {x, y, x + TILE_W, y + TILE_H};
}

static void BuildHome(wuc::ContainerVisual const& page) {
  const float s = g.scale, cy = ContentY();
  Place(page, Paint(CW, 30, s, [](DC* dc) {
          Text(dc, L"Pinned", 14, Font::Semibold, {8, 0, CW / 2, 30}, Ink());
          HeaderButton(dc, L"All apps", L"\xE76C", false);
        }),
        0, 0);
  AddHot(Move(HeaderButton(nullptr, L"All apps", L"", false), PAD, cy), 14, Home, [] { ShowPage(All); }).name = L"All apps";

  g.tiles.clear();
  g.slots.clear();
  for (size_t p = 0; p < g.set.pins.size() && g.slots.size() < MAX_PINS; ++p) {
    Pin const& pin = g.set.pins[p];
    std::vector<int> found;
    for (auto& target : pin.apps)
      if (int i = AppIndex(target); i >= 0) found.push_back(i);
    if (found.empty()) continue;  // uninstalled; the pin stays saved in case it comes back
    const bool folder = !pin.folder.empty();
    const size_t k = g.slots.size();
    g.slots.push_back(p);
    const auto r = SlotRect(k);
    Entry const& first = g.apps[found[0]];
    auto tile = g.comp.CreateContainerVisual();
    const float top = (TILE_H - ICON - 24) / 2;  // the icon, an 8 px gap and the 16 px label, centered
    tile.Size({TILE_W, TILE_H});
    tile.CenterPoint({TILE_W / 2, TILE_H / 2, 0});
    auto lift = g.comp.CreateContainerVisual();
    lift.Size({ICON, ICON});
    if (folder) {  // 2 × 2 preview of the first 4 apps, 5 px larger than an icon on each side
      const float box = ICON + 10, cell = (box - 14) / 2;
      Place(lift, Paint(box, box, s, [&](DC* dc) {
              Fill(dc, {0, 0, box, box}, ROW_R, Layer());
              for (size_t i = 0; i < found.size() && i < 4; ++i) {
                const float x = 5 + (i % 2) * (cell + 4), y = 5 + (i / 2) * (cell + 4);
                Image(dc, g.apps[found[i]].icon.get(), {x, y, x + cell, y + cell});
              }
            }),
            -5, -5);
    } else {
      Place(lift, Paint(ICON, ICON, s, [&](DC* dc) { Image(dc, first.icon.get(), {0, 0, ICON, ICON}); }), 0, 0);
    }
    Place(tile, lift, (TILE_W - ICON) / 2, top);
    const std::wstring label = folder ? pin.folder : first.name;
    Place(tile, Paint(TILE_W, 16, s, [&](DC* dc) {
            Text(dc, label, 12, Font::Text, {2, 0, TILE_W - 2, 16}, Ink(), DWRITE_TEXT_ALIGNMENT_CENTER);
          }),
          0, top + ICON + 8);
    Place(page, tile, r.left, r.top);
    g.tiles.push_back({tile, tile.Offset()});
    Hot& h = folder ? AddHot(Move(r, PAD, cy), INNER, Home, [p] { OpenFolder(p, g.ring); })
                    : AddHot(Move(r, PAD, cy), INNER, Home, Opener(first.target));
    h.slot = int(k);
    lift.CenterPoint({ICON / 2, ICON / 2, 0});
    h.live.icon = lift;
    if (!folder) h.live.art = first.icon;
    h.name = folder ? label + L", folder" : label;
    h.menu = folder ? std::function<void()>([p] { FolderMenu(p, g.ring); }) : [t = first.target] { AppMenu(t, g.ring); };
  }

  const float ry = 38 + PROWS * (TILE_H + 4) + 8, cw = (CW - 8) / 2;  // one card; its rows sit 4 inside it
  auto card = [&](size_t i) {
    const float x = 4 + float(i % 2) * cw, y = 34.f + 4 + float(i / 2) * CARD;
    return D2D1_RECT_F{x, y, x + cw, y + CARD};
  };
  const auto recent = RecentItems();
  g.recentCards = Paint(CW, 34 + 2 * CARD + 8, s, [&](DC* dc) {
    if (recent.empty() || !g.set.recent) return;  // nothing to show, or Recent is turned off
    Text(dc, L"Recent", 14, Font::Semibold, {8, 0, CW, 28}, Ink());
    Fill(dc, {0, 34, CW, 34 + 8 + float((recent.size() + 1) / 2) * CARD}, INNER, Layer());
    for (size_t i = 0; i < recent.size(); ++i) {
      auto r = card(i);
      const float mid = (r.top + r.bottom) / 2;
      Entry const& e = recent[i];
      Image(dc, e.icon.get(), {r.left + 12, mid - 12, r.left + 36, mid + 12});
      Text(dc, e.name, 13, Font::Text, {r.left + 48, mid - 18, r.right - 14, mid}, Ink());
      Text(dc, e.when, 12, Font::Text, {r.left + 48, mid + 1, r.right - 14, mid + 18}, Sub());
    }
  });
  Place(page, g.recentCards, 0, ry);
  g.recentBase = g.recentCards.Offset();
  g.recentCards.CenterPoint({CW / 2, g.recentCards.Size().y / 2, 0});
  if (g.set.recent)
    for (size_t i = 0; i < recent.size(); ++i) {
      Hot& h = AddHot(Move(card(i), PAD, cy + ry), ROW_R, Home, Opener(recent[i].target));
      h.name = recent[i].name + L", " + recent[i].when;
      h.live.art = recent[i].icon;
    }

  g.dropBar = g.comp.CreateSpriteVisual();  // where a dragged tile will land
  g.dropBar.Size({3, TILE_H - 26});
  g.dropBar.Brush(g.comp.CreateColorBrush(WinColor(Accent())));
  g.dropBar.IsVisible(false);
  page.Children().InsertAtTop(g.dropBar);
}

static wchar_t Initial(std::wstring const& s) {
  wchar_t c = s.empty() ? L'#' : wchar_t(towupper(s[0]));
  return iswalpha(c) ? c : L'#';
}

// Lays out the rows and paints them into the list container.
static void FillList() {
  g.rows.clear();
  g.letters.clear();
  float y = 0;
  if (Classic()) {  // one column, A to Z
    for (auto& e : g.apps) {
      g.rows.push_back({{0, y + 2, LW - 8, y + LROW - 2}, &e});
      y += LROW - 2;
    }
  } else {  // grouped by first letter: letter column 30 wide, then 2 columns of LROW high rows
    const float colW = (LW - 38 - 2) / 2;
    for (size_t i = 0, j; i < g.apps.size(); i = j) {
      const wchar_t letter = Initial(g.apps[i].name);
      for (j = i; j < g.apps.size() && Initial(g.apps[j].name) == letter; ++j) {
        const float x = 38 + ((j - i) % 2) * (colW + 2), top = y + 2 + ((j - i) / 2) * (LROW + 2);
        g.rows.push_back({{x, top, x + colW, top + LROW}, &g.apps[j]});
      }
      g.letters.push_back({y + 2, letter});
      y += 2 + ((j - i + 1) / 2) * (LROW + 2);
    }
  }
  g.listH = y;
  if (g.list) g.listClip.Children().Remove(g.list);
  if (g.thumb) g.listClip.Children().Remove(g.thumb);
  // shortcut: one surface holds the whole list, cut at 16000 px (about 600 apps at 125%); virtualize if someone has more
  const auto all = Paint(LW, std::clamp(g.listH, 1.f, 16000 / g.scale), g.scale, PaintList);
  g.list = g.comp.CreateContainerVisual();
  for (auto& [top, letter] : g.letters) Place(g.list, Slice(all, {0, Snap(0, top).y, 34, Snap(0, top + LROW).y}), 0, top);
  for (auto& row : g.rows) row.live = Lift(all, g.list, row.r, row.r.left + 7, row.r.left + 35), row.live.art = row.e->icon;
  Place(g.listClip, g.list, 0, 0);
  g.thumb = nullptr;
  if (g.listH > LIST_H) {
    g.thumb = Paint(3, ThumbH(), g.scale, [](DC* dc) {
      auto c = Sub();
      c.a = .45f;
      Fill(dc, {0, 0, 3, ThumbH()}, 1.5f, c);
    });
    Place(g.listClip, g.thumb, LW - 4, 0);
  }
  ListScroll(g.scroll, false);
}

static void BuildAll(wuc::ContainerVisual const& page) {
  BackButton(page, L"All apps", 14, All, LW);
  g.listClip = g.comp.CreateContainerVisual();
  g.listClip.Size({LW, LIST_H});
  g.listClip.Clip(g.comp.CreateInsetClip());
  g.list = nullptr, g.thumb = nullptr;
  FillList();
  Place(page, g.listClip, 0, LIST_Y);
}

static bool Collapse(std::vector<Node>& nodes) {  // closes every folder; true if one was open
  bool any = false;
  for (auto& n : nodes) any |= std::exchange(n.open, false), any |= Collapse(n.kids);
  return any;
}

static void OpenRow(size_t i) {
  Launch(g.rows[i].e->target);
  Hide();
}

// The Start menu folders on Classic's first page: each with its indent; an open folder lists its contents below.
static void TreeRows(std::vector<Node>& nodes, float indent, std::vector<std::pair<Node*, float>>& out) {
  for (auto& n : nodes) {
    out.push_back({&n, indent});
    if (n.folder && n.open) TreeRows(n.kids, indent + 18, out);
  }
}

static void ToggleFolder(Node* n) {  // the rows above stay, so the highlight keeps its place
  const int at = g.hot;
  const bool ring = g.ring;
  std::map<Node*, float> was;  // where each row was
  for (auto& [node, l] : g.treeLive) was[node] = l.base.y;
  n->open = !n->open;
  g.toggled = n;
  Build();
  g.toggled = nullptr;
  if (g.motion && g.shown)
    for (int fresh = 0; auto& [node, l] : g.treeLive) {  // the rows below make room, the folder's own drop in
      const auto it = was.find(node);
      if (it != was.end() && it->second == l.base.y) continue;
      if (it != was.end()) {
        Go(l.body, L"Offset", float3{l.base.x, it->second, 0}, l.base, Look().page);
        continue;
      }
      const ms wait = ms(std::min(fresh++, 12) * 14);
      Go(l.body, L"Offset", l.base - float3{0, LROW * .6f, 0}, l.base, Look().page, wait);
      Animate(l.body, L"Opacity", 0.f, 1.f, 120ms, Ease(0, 0, .2f, 1), wait);
    }
  const bool motion = std::exchange(g.motion, false);  // the highlight is already there
  if (at >= 0 && at < int(g.hots.size())) SetHover(at, -1);
  g.motion = motion;
  if (ring) SetRing(true);
}

// Classic's first page: the pins, then the most used programs, if wanted, then the Start menu's folders and programs, in one scrolling list
// above All apps (every program A to Z). Most used: Windows' UserAssist run counts, plus apps opened from NeonStart (Windows
// does not count those on every PC). A new PC with few counts starts with a few standard tools.
// shortcut: the standard tools are matched by English name, like kDefaultPins.
constexpr wchar_t const* kClassicTools[] = {L"Notepad",     L"Task Manager",   L"Paint",          L"Command Prompt", L"Character Map",
                                            L"Snipping Tool", L"Windows PowerShell", L"Registry Editor", L"Calculator", L"File Explorer"};
static std::vector<int> MostUsed() {
  std::map<std::wstring, int> index;  // lowercase AppsFolder id -> g.apps index
  constexpr std::wstring_view prefix = L"shell:AppsFolder\\";
  for (size_t i = 0; i < g.apps.size(); ++i) {
    std::wstring id = g.apps[i].target.substr(prefix.size());
    CharLowerBuffW(id.data(), DWORD(id.size()));
    index[id] = int(i);
  }
  std::map<int, std::pair<uint32_t, uint64_t>> score;  // runs, last run
  for (auto u : g.usage) {
    CharLowerBuffW(u.id.data(), DWORD(u.id.size()));
    if (auto it = index.find(u.id); it != index.end()) {
      auto& [runs, last] = score[it->second];
      runs += u.count, last = std::max(last, u.time);
    }
  }
  for (size_t k = 0; k < std::min<size_t>(g.set.used.size(), 8); ++k)
    if (int i = AppIndex(g.set.used[k].first); i >= 0) {
      auto& [runs, last] = score[i];
      runs += uint32_t(8 - k), last = std::max(last, g.set.used[k].second);
    }
  std::vector<int> out;
  for (auto& [i, s] : score) out.push_back(i);
  std::sort(out.begin(), out.end(), [&](int a, int b) { return score[a] > score[b]; });
  return out;
}

static void BuildClassicHome(wuc::ContainerVisual const& page) {
  const float pitch = LROW + 2, rowH = LROW;
  const float allY = CH - rowH;  // the All apps row
  const float view = HomeViewH();
  const size_t fit = size_t(view / pitch);
  const float cy = ContentY();
  struct Line {
    std::wstring name;
    Bitmap icon;
    float indent = 0;
    wchar_t const* arrow = nullptr;  // folders only
    std::function<void()> act, menu;
    bool gap = false;  // a line sets this section apart from the one above
    Node* node = nullptr;  // in the folder tree
    float y = 0;
  };
  std::vector<Line> lines;
  auto app = [&](Entry const& e) {
    lines.push_back({e.name, e.icon, 0, nullptr, Opener(e.target), [t = e.target] { AppMenu(t, g.ring); }});
  };
  for (size_t p = 0, pins = 0; p < g.set.pins.size() && pins < MAX_PINS; ++p) {
    Pin const& pin = g.set.pins[p];
    int first = -1;
    for (auto& target : pin.apps)
      if (first < 0) first = AppIndex(target);
    if (first < 0) continue;  // uninstalled; the pin stays saved in case it comes back
    ++pins;
    if (pin.folder.empty()) {
      app(g.apps[first]);
      continue;
    }
    const float below = cy + (lines.size() + 1) * pitch;  // a pinned folder's apps open in a popup under its row
    lines.push_back({pin.folder, g.apps[first].icon, 0, L"\xE76C",
                     [p, below] {
                       g.anchor = {PAD + 46, below - g.homeScroll};
                       OpenFolder(p, g.ring);
                     },
                     [p] { FolderMenu(p, g.ring); }});
  }
  const size_t pinned = lines.size();
  std::vector<int> used;
  if (g.set.mostUsed) used = MostUsed();
  for (auto name : kClassicTools)
    for (size_t i = 0; g.set.mostUsed && i < g.apps.size() && used.size() < fit; ++i)
      if (g.apps[i].name == name && std::find(used.begin(), used.end(), int(i)) == used.end()) {
        used.push_back(int(i));
        break;
      }
  std::erase_if(used, [](int i) { return Pinned(g.apps[i].target); });  // already on top
  if (used.size() > (fit > pinned ? fit - pinned : 0)) used.resize(fit > pinned ? fit - pinned : 0);
  for (int i : used) app(g.apps[i]);
  if (pinned && !used.empty()) lines[pinned].gap = true;
  const size_t tree = lines.size();
  std::vector<std::pair<Node*, float>> rows;
  TreeRows(g.tree, 0, rows);
  for (auto& [n, indent] : rows) {
    if (!n->folder) {
      app(n->e);
      lines.back().indent = indent;
      lines.back().node = n;
    } else {
      lines.push_back({n->e.name, n->e.icon, indent, n->open ? L"\xE70D" : L"\xE76C",  // open folders point down
                       [n] { ToggleFolder(n); }});
      lines.back().node = n;
    }
  }
  if (tree && lines.size() > tree) lines[tree].gap = true;
  float end = 0;
  for (size_t k = 0; k < lines.size(); ++k) {
    lines[k].y = end + (lines[k].gap ? 10 : 0);
    end = lines[k].y + pitch;
  }
  g.homeH = lines.empty() ? 0 : lines.back().y + rowH;
  auto clip = g.comp.CreateContainerVisual();
  clip.Size({LW, view});
  clip.Clip(g.comp.CreateInsetClip());
  // shortcut: one surface holds the whole list, cut at 16000 px like All apps; virtualize if someone has more
  const auto all = Paint(LW, std::clamp(g.homeH, 1.f, 16000 / g.scale), g.scale, [&](DC* dc) {
    for (auto& l : lines) {
      const float y = l.y, x = l.indent;
      if (l.gap) Fill(dc, {10, y - 6, LW - 10, y - 5}, 0, Stroke());
      Image(dc, l.icon.get(), {x + 10, y + rowH / 2 - 12, x + 34, y + rowH / 2 + 12});
      Text(dc, l.name, 13, Font::Text, {x + 46, y, LW - (l.arrow ? 30 : 8), y + rowH}, Ink());
      if (l.arrow) Text(dc, l.arrow, 9, Font::Icon, {LW - 28, y, LW - 12, y + rowH}, Sub(), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
  });
  g.homeList = g.comp.CreateContainerVisual();
  std::vector<Live> lives;
  for (auto& l : lines) {
    const float edge = l.arrow ? LW - 30 : LW - 4;
    if (l.gap) Place(g.homeList, Slice(all, {0, Snap(0, l.y - 8).y, LW, Snap(0, l.y - 2).y}), 0, l.y - 8);
    lives.push_back(Lift(all, g.homeList, {0, l.y, edge, l.y + rowH}, l.indent + 6, l.indent + 38));
    lives.back().art = l.icon;
    if (l.node) g.treeLive.push_back({l.node, lives.back()});
    if (!l.arrow) continue;
    const float3 a = Snap(edge, l.y), b = Snap(LW - 10, l.y + rowH);
    const auto arrow = Slice(all, {a.x, a.y, b.x, b.y});
    Place(lives.back().body, arrow, a.x, 0);
    if (l.node && l.node == g.toggled && g.motion) Go(arrow, L"RotationAngleInDegrees", l.node->open ? -90.f : 90.f, 0.f, Look().page);
  }
  Place(clip, g.homeList, 0, 0);
  if (g.homeH > view) {
    g.homeThumb = Paint(3, HomeThumbH(), g.scale, [](DC* dc) {
      auto c = Sub();
      c.a = .45f;
      Fill(dc, {0, 0, 3, HomeThumbH()}, 1.5f, c);
    });
    Place(clip, g.homeThumb, LW - 4, 0);
  }
  Place(page, clip, 0, 0);
  Place(page, Paint(LW, allY - view, g.scale, [&](DC* dc) { Fill(dc, {10, allY - view - 6, LW - 10, allY - view - 5}, 0, Stroke()); }), 0, view);
  const auto allApps = Paint(LW, rowH, g.scale, [&](DC* dc) {
    Fill(dc, {10, rowH / 2 - 12, 34, rowH / 2 + 12}, 7, Raised());  // a tile in the column of the app icons
    Text(dc, L"\xE71D", 13, Font::Icon, {10, 0, 34, rowH}, Ink(), DWRITE_TEXT_ALIGNMENT_CENTER);
    Text(dc, L"All apps", 13, Font::Text, {46, 0, LW - 30, rowH}, Ink());
    Text(dc, L"\xE76C", 9, Font::Icon, {LW - 28, 0, LW - 12, rowH}, Sub(), DWRITE_TEXT_ALIGNMENT_CENTER);
  });
  const auto foot = g.comp.CreateContainerVisual();
  Place(page, foot, 0, allY);
  for (size_t i = 0; i < lines.size(); ++i) {
    auto& l = lines[i];
    Hot& h = AddHot({PAD, cy + l.y, PAD + LW - 8, cy + l.y + rowH}, ROW_R, Home, l.act);
    h.live = lives[i];
    h.scrolls = true;
    h.name = l.arrow ? l.name + L", folder" : l.name;
    h.menu = l.menu;
  }
  AddHot({PAD, cy + allY, PAD + LW - 8, cy + allY + rowH}, ROW_R, Home, [] { ShowPage(All); }).name = L"All apps";
  g.hots.back().live = Lift(allApps, foot, {0, 0, LW, rowH}, 6, 38);
  SetHomeScroll(g.homeScroll);
  g.tiles.clear();
  g.slots.clear();
}

// ---- settings page

static void PickColor(uint32_t& value, int theme) {  // custom accent (theme < 0) or custom menu color
  static COLORREF saved[16];
  CHOOSECOLORW cc{sizeof cc};
  cc.hwndOwner = g.hwnd;
  cc.rgbResult = RGB(value >> 16, (value >> 8) & 255, value & 255);
  cc.lpCustColors = saved;
  cc.Flags = CC_FULLOPEN | CC_RGBINIT;
  g.picking = true;
  const bool ok = ChooseColorW(&cc);
  g.picking = false;
  SetForegroundWindow(g.hwnd);
  SetFocus(g.edit);
  if (!ok) return;
  value = (GetRValue(cc.rgbResult) << 16) | (GetGValue(cc.rgbResult) << 8) | GetBValue(cc.rgbResult);
  if (theme >= 0) g.set.theme = theme;
  else g.set.winAccent = false;
  Changed();
}

// A settings dropdown: the choices in a popup under the button b, the current one checked.
static void Dropdown(D2D1_RECT_F b, std::vector<std::wstring> const& choices, int pick, std::function<void(int)> const& choose) {
  std::vector<PopItem> items;
  for (size_t i = 0; i < choices.size(); ++i) items.push_back({int(i) == pick ? L"\xE73E" : L"", {}, choices[i], [choose, i] { choose(int(i)); }});
  g.anchor = {b.right, b.bottom + 4};
  OpenPopup(std::move(items), false, b.top - 4, true);
  if (pick < 0 || g.popFirst + pick >= g.hots.size()) return;
  g.hots[g.popFirst + pick].checked = 1;
  if (g.ring) SetHover(int(g.popFirst + pick), -1), SetRing(true);  // the keyboard starts on the current choice
}

static void BuildPrefs(wuc::ContainerVisual const& page) {
  BackButton(page, L"Settings", 18, Prefs, CW);

  enum Kind { Heading, Toggle, Button, Accents, Surfaces, Powers };
  struct Item {
    Kind kind;
    wchar_t const *glyph, *label, *hint = L"";
    bool Settings::*flag = nullptr;
    std::wstring state;
    std::function<void()> act;
    float y = 0;
    std::vector<std::wstring> choices;  // a dropdown: its act is set below, where the button's place is known
    int pick = -1;
    std::function<void(int)> choose;
  };
  auto choice = [](wchar_t const* glyph, wchar_t const* label, wchar_t const* hint, std::vector<std::wstring> choices, int pick,
                   std::function<void(int)> choose) {
    Item it{Button, glyph, label, hint, nullptr, choices[pick]};
    it.choices = std::move(choices), it.pick = pick, it.choose = std::move(choose);
    return it;
  };
  const int zoom = int(std::find(std::begin(kZooms), std::end(kZooms), g.set.zoom) - std::begin(kZooms));
  std::vector<std::wstring> zooms;
  for (int z : kZooms) zooms.push_back(std::to_wstring(z) + L"%");
  std::vector<std::wstring> motions, speeds;
  for (auto& style : kStyles) motions.push_back(style.name);
  for (int v : kSpeeds) speeds.push_back(std::to_wstring(v) + L"%");
  const int speed = int(std::find(std::begin(kSpeeds), std::end(kSpeeds), g.set.speed) - std::begin(kSpeeds));
  auto toggle = [](wchar_t const* glyph, wchar_t const* label, wchar_t const* hint, bool Settings::*flag) {
    return Item{Toggle, glyph, label, hint, flag, L"", [flag] {
                  g.set.*flag = !(g.set.*flag);
                  g.flip = flag;
                  if (flag == &Settings::recent && g.set.recent && g.recent.empty()) PostMessageW(g.hwnd, WM_APP_LOADED, 1, 0);
                  Changed();
                  if (flag == &Settings::compact || flag == &Settings::lessPadding) Fit(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTOPRIMARY), false);  // a new panel size
                }};
  };
  std::vector<Item> items{
      {Heading, nullptr, L"Layout"},
      choice(L"\xECA5", L"Layout style", L"", {L"Modern", L"Classic", L"Bar"}, g.set.layout, [](int i) {
        g.set.layout = i;
        PostMessageW(g.hwnd, WM_APP_LOADED, 1, 0);  // loads what the new layout lists: Classic's programs tree, Modern's recent files
        Changed();
        Fit(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTOPRIMARY), false);
        Enter(false);
      }),
      choice(L"\xE740", L"Menu size", L"", zooms, zoom < int(std::size(kZooms)) ? zoom : 2, [](int i) {
        g.set.zoom = kZooms[i];
        const HMONITOR mon = MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTOPRIMARY);
        g.scale = ScaleFor(mon);
        Changed();
        Fit(mon, false);
      }),
      toggle(L"\xE14C", L"Compact view", L"", &Settings::compact),
      toggle(L"\xE745", L"Less padding", L"Tighter margins in all styles", &Settings::lessPadding),
  };
  // Each layout lists only what it has.
  if (Classic())
    items.push_back(toggle(L"\xE823", L"Show recent apps", L"Most used, above the folders", &Settings::mostUsed));
  else if (Bar())
    items.push_back(choice(L"\xE8FD", L"Result rows", L"", {L"4", L"5", L"6", L"7", L"8", L"9", L"10", L"11", L"12"},
                           g.set.rows - 4, [](int i) {
                             g.set.rows = i + 4;
                             Changed();
                           }));
  else
    items.insert(items.end(), {choice(L"\xE721", L"Search bar position", L"Above or below the content", {L"Top", L"Bottom"}, g.set.top ? 0 : 1,
                                      [](int i) {
                                        g.set.top = i == 0;
                                        Changed();
                                      }),
                               toggle(L"\xE823", L"Show recent items", L"Apps and files under Pinned", &Settings::recent)});
  items.insert(items.end(), {
      {Heading, nullptr, L"Appearance"},
      {Surfaces, L"\xE771", L"Theme"},
      {Accents, L"\xE790", L"Accent color"},
      choice(L"\xE727", L"Backdrop", L"", {std::begin(kBackdrops), std::end(kBackdrops)}, g.set.backdrop,
             [](int i) {
               g.set.backdrop = i;
               Changed();
             }),
      toggle(L"\xE738", L"Search bar line", L"", &Settings::underline),
      choice(L"\xE945", L"Animations", L"", motions, g.set.anim, [](int i) {
        g.set.anim = i;
        g.motion = AnimationsOn();
        Changed();
        Enter(false);  // shows the new style at once
      }),
      choice(L"\xEC4A", L"Animation speed", L"", speeds, speed < int(std::size(kSpeeds)) ? speed : 2, [](int i) {
        g.set.speed = kSpeeds[i];
        Changed();
        Enter(false);
      }),
      {Heading, nullptr, L"Search"},
      toggle(L"\xE8B7", L"Search files", L"In your user folders", &Settings::files),
      toggle(L"\xED25", L"Include folders", L"Folders among the file results", &Settings::folders),
      toggle(L"\xE713", L"Search settings", L"Windows settings pages", &Settings::settings),
      toggle(L"\xE756", L"Run commands", L"Programs and addresses you type", &Settings::commands),
      toggle(L"\xE7E8", L"Power actions", L"Shut down, restart, lock and more by name", &Settings::actions),
      choice(L"\xE774", L"Web search", L"The last result searches the web", {L"Browser default", L"Google", L"Bing", L"DuckDuckGo", L"Brave", L"Ecosia"},
             g.set.web, [](int i) {
               g.set.web = i;
               Changed();
             }),
      {Button, L"\xE81C", L"Ranking", L"What you open often comes first", nullptr, L"Reset", [] {
         FILETIME now;
         GetSystemTimeAsFileTime(&now);
         g.set.used.clear(), g.set.since = uint64_t(now.dwHighDateTime) << 32 | now.dwLowDateTime;
         for (auto& e : g.apps) e.use = 0;
         Changed();
       }},
      {Heading, nullptr, L"Power"},
      {Powers, L"\xE7E8", L"Power buttons", L"None: one power menu"},
      {Button, L"\xE713", L"Windows settings", L"Opens the Settings app", nullptr, L"Open", Opener(L"ms-settings:")},
      {Heading, nullptr, L"NeonStart by neonekki"},
  });
  if (Bar())  // Bar's search text has no box to underline
    std::erase_if(items, [](Item const& it) { return it.flag == &Settings::underline; });
  struct PowerToggle {
    wchar_t const *glyph, *name;
    bool Settings::*flag;
  };
  std::vector<PowerToggle> powers{{L"\xE72E", L"Lock", &Settings::pLock},     {L"\xF3B1", L"Sign out", &Settings::pSignOut},
                                  {L"\xE708", L"Sleep", &Settings::pSleep},   {L"\xE769", L"Hibernate", &Settings::pHibernate},
                                  {L"\xE777", L"Restart", &Settings::pRestart}, {L"\xE7E8", L"Shut down", &Settings::pShutDown}};
  if (!CanHibernate()) powers.erase(powers.begin() + 3);
  // Power toggles: 30 px circles, 8 apart, right-aligned in one card.
  auto powerRect = [mid = (CARD + 2) / 2, n = powers.size()](size_t i, float y) {
    const float x = CW - 14 - 30 - float(n - 1 - i) * 38;
    return D2D1_RECT_F{x, y + mid - 15, x + 30, y + mid + 15};
  };
  const float RH = CARD + 2, mid = RH / 2;  // settings row height and its middle
  constexpr float INSET = 4;  // a section's rows sit this far inside its card
  float y = 0;
  for (auto& it : items) {
    if (it.kind == Heading) y += &it == &items[0] ? 4 : 18;
    it.y = y;
    y += it.kind == Heading ? 22 + INSET : RH;
  }
  g.prefH = y;

  // Swatches: 26 px circles, 14 apart, right-aligned. The first follows Windows (its mode, or its accent color); the last
  // opens a color dialog.
  auto swatch = [mid](size_t i, size_t n, float y) {
    const float x = CW - 14 - 26 - float(n - 1 - i) * 40;
    return D2D1_RECT_F{x, y + mid - 13, x + 26, y + mid + 13};
  };
  auto swatches = [](Kind kind) {
    std::vector<std::pair<uint32_t, bool>> out;  // color, selected
    if (kind == Accents) {
      const bool win = g.set.winAccent;
      out.push_back({WindowsAccent(T().light), win});
      bool any = win;
      for (auto& [name, c] : kAccents) out.push_back({c, !win && g.set.accent == c}), any |= g.set.accent == c;
      out.push_back({any ? 0x808080 : g.set.accent, !any});
    } else {
      out.push_back({WindowsLight() ? kSurfaces[2].second : kSurfaces[1].second, g.set.theme == 4});
      for (int i = 0; i < 3; ++i) out.push_back({kSurfaces[i].second, g.set.theme == i});
      out.push_back({g.set.custom, g.set.theme == 3});
    }
    return out;
  };

  auto list = g.comp.CreateContainerVisual();
  list.Size({CW, CH - 38});
  auto rounded = g.comp.CreateRoundedRectangleGeometry();  // cards cut by scrolling keep corners that follow the panel's
  rounded.Size({CW, CH - 38});
  rounded.CornerRadius({R - PAD, R - PAD});
  list.Clip(g.comp.CreateGeometricClip(rounded));
  const auto cards = Paint(CW, g.prefH, g.scale, [&](DC* dc) {
    for (auto& it : items) {
      const float y = it.y;
      if (it.kind == Heading) {
        Text(dc, it.label, 13, Font::Semibold, {8, y, CW, y + 20}, Ink());
        continue;
      }
      const float m = y + mid;
      if (it.kind == Powers) {
        const float right = powerRect(0, y).left - 8;
        Text(dc, it.label, 13, Font::Text, {46, m - 19, right, m}, Ink());
        Text(dc, it.hint, 12, Font::Text, {46, m, right, m + 18}, Sub());
        continue;
      }
      if (*it.hint) {
        Text(dc, it.label, 13, Font::Text, {46, m - 19, CW - 170, m}, Ink());
        Text(dc, it.hint, 12, Font::Text, {46, m, CW - 170, m + 18}, Sub());
      } else {
        Text(dc, it.label, 13, Font::Text, {46, y, CW - 260, y + RH}, Ink());
      }
      if (it.kind == Toggle) {
        const D2D1_RECT_F track{CW - 50, m - 10, CW - 14, m + 10};  // its accent and knob are separate visuals
        auto off = Sub();
        off.a = .28f;
        if (g.hc) Outline(dc, track, 10, Sub(), 1);
        else if (!(g.set.*it.flag)) Fill(dc, track, 10, off);
      } else if (it.kind == Button) {
        const D2D1_RECT_F b{CW - 14 - 72, m - 15, CW - 14, m + 15};
        if (it.choices.empty()) {
          Fill(dc, b, 15, Raised());
          Text(dc, it.state, 12, Font::Text, b, Ink(), DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {  // a dropdown: the value, then a chevron
          Text(dc, it.state, 12, Font::Text, {CW - 170, b.top, b.right - 18, b.bottom}, Sub(), DWRITE_TEXT_ALIGNMENT_TRAILING);
          Text(dc, L"\xE70D", 9, Font::Icon, {b.right - 12, b.top, b.right, b.bottom}, Sub(), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
      }
    }
  });
  g.prefView = g.comp.CreateContainerVisual();
  auto sections = g.comp.CreateShapeVisual();  // one card behind each section: it stays put while a row on it is pressed
  sections.Size({CW, g.prefH});
  for (size_t k = 0, end; k < items.size(); k = end) {
    for (end = k + 1; end < items.size() && items[end].kind != Heading; ++end) {}
    if (end == k + 1) continue;  // the credit line has no rows
    auto shape = g.comp.CreateRoundedRectangleGeometry();
    shape.Offset({0, items[k + 1].y - INSET});
    shape.Size({CW, (end - k - 1) * RH + 2 * INSET});
    shape.CornerRadius({R - PAD, R - PAD});
    auto card = g.comp.CreateSpriteShape(shape);
    card.FillBrush(g.comp.CreateColorBrush(WinColor(Layer())));
    sections.Shapes().Append(card);
  }
  Place(g.prefView, sections, 0, 0);
  std::vector<std::vector<Live>> parts(items.size());  // each card's glyph, swatches or power buttons, in the order of its hots
  for (size_t k = 0; k < items.size(); ++k) {
    Item const& it = items[k];
    const Live row = Lift(cards, g.prefView, {0, it.y, CW, it.y + (it.kind == Heading ? 22 : RH)});
    g.prefLive.push_back(row);
    if (it.kind == Heading) continue;
    const Live glyph = IconSprite(row.body, 11, mid - 12, 24, [&](DC* dc) { Text(dc, it.glyph, 18, Font::Icon, {0, 0, 24, 24}, Ink(), DWRITE_TEXT_ALIGNMENT_CENTER); });
    if (it.kind == Toggle || it.kind == Button) parts[k].push_back(Live{row.body, glyph.icon, row.base});
    if (it.kind == Toggle) {
      const bool on = g.set.*it.flag, flip = it.flag == g.flip && g.motion && g.shown;
      auto fill = Paint(36, 20, g.scale, [](DC* dc) { Fill(dc, {0, 0, 36, 20}, 10, Accent()); });
      auto knob = Paint(14, 14, g.scale, [on](DC* dc) { Fill(dc, {0, 0, 14, 14}, 7, on ? OnAccent() : T().light ? Rgb(0xffffff) : Ink()); });
      fill.Opacity(on ? 1.f : 0.f);
      Place(row.body, fill, CW - 50, mid - 10);
      const float3 left = Snap(CW - 47, mid - 7), right = Snap(CW - 31, mid - 7);
      Place(row.body, knob, on ? CW - 31 : CW - 47, mid - 7);
      if (flip) {
        Animate(fill, L"Opacity", on ? 0.f : 1.f, on ? 1.f : 0.f, 160ms, Ease(0, 0, .2f, 1));
        Go(knob, L"Offset", on ? left : right, on ? right : left, Look().page);
      }
    } else if (it.kind == Powers) {
      for (size_t i = 0; i < powers.size(); ++i) {
        const auto r = powerRect(i, 0);
        const bool on = g.set.*powers[i].flag;
        parts[k].push_back(IconSprite(row.body, r.left, r.top, 30, [&](DC* dc) {
          Fill(dc, {0, 0, 30, 30}, 15, on ? Accent() : Raised());
          Text(dc, powers[i].glyph, 14, Font::Icon, {0, 0, 30, 30}, on ? OnAccent() : Ink(), DWRITE_TEXT_ALIGNMENT_CENTER);
        }));
      }
    } else if (it.kind == Accents || it.kind == Surfaces) {
      const auto sw = swatches(it.kind);
      for (size_t i = 0; i < sw.size(); ++i) {
        const auto at = swatch(i, sw.size(), 0);
        parts[k].push_back(IconSprite(row.body, at.left, at.top, 26, [&](DC* dc) {
          const D2D1_RECT_F r{0, 0, 26, 26};
          const float in = sw[i].second ? 4.f : 1.f;  // the picked one: a ring around a smaller disc, visible on its own color too
          Fill(dc, {in, in, 26 - in, 26 - in}, 13 - in, Rgb(sw[i].first));
          Outline(dc, {in, in, 26 - in, 26 - in}, 13 - in, Stroke(), 1);
          if (sw[i].second) Outline(dc, r, 13, Ink(), 2);
          const auto mark = Rgb(Contrast(sw[i].first, 0) > 4.5f ? 0 : 0xffffff);
          if (i == 0) Text(dc, L"\xE770", 11, Font::Icon, r, mark, DWRITE_TEXT_ALIGNMENT_CENTER);  // Windows: a monitor mark
          if (i + 1 == sw.size()) Text(dc, L"\xE70F", 11, Font::Icon, r, mark, DWRITE_TEXT_ALIGNMENT_CENTER);  // custom: an edit mark
        }));
      }
    }
  }
  Place(list, g.prefView, 0, 0);
  Place(page, list, 0, 38);
  SetPrefScroll(g.prefScroll);

  const float top = PrefTop();
  for (size_t k = 0; k < items.size(); ++k) {
    Item& it = items[k];
    if (!it.choices.empty())
      it.act = [b = D2D1_RECT_F{PAD + CW - 14 - 92, top + it.y + mid - 15, PAD + CW - 14, top + it.y + mid + 15}, choices = it.choices, pick = it.pick,
                choose = it.choose] { Dropdown(Move(b, 0, -g.prefScroll), choices, pick, choose); };
    if (it.kind == Toggle || it.kind == Button) {
      Hot& h = AddHot({PAD + INSET, top + it.y, PAD + CW - INSET, top + it.y + RH}, R - PAD - INSET, Prefs, it.act);
      h.live = parts[k][0];
      h.scrolls = true;
      h.name = it.kind == Toggle ? it.label : it.label + std::wstring(L", ") + it.state;
      if (it.kind == Toggle) h.role = ROLE_SYSTEM_CHECKBUTTON, h.checked = g.set.*it.flag;
      if (!it.choices.empty()) h.role = ROLE_SYSTEM_COMBOBOX;
    } else if (it.kind == Powers) {
      for (size_t i = 0; i < powers.size(); ++i) {
        Hot& h = AddHot(Move(powerRect(i, it.y), PAD, top), 15, Prefs, [flag = powers[i].flag] {
          g.set.*flag = !(g.set.*flag);
          Changed();
        });
        h.live = parts[k][i];
        h.scrolls = true;
        h.role = ROLE_SYSTEM_CHECKBUTTON;
        h.checked = g.set.*powers[i].flag;
        h.name = powers[i].name + std::wstring(L" button");
      }
    } else if (it.kind == Accents || it.kind == Surfaces) {
      const auto sw = swatches(it.kind);
      for (size_t i = 0; i < sw.size(); ++i) {
        std::function<void()> act;
        const bool custom = i + 1 == sw.size(), win = i == 0;
        if (it.kind == Accents)
          act = custom ? std::function<void()>([] { PickColor(g.set.accent, -1); }) : [c = sw[i].first, win] {
            g.set.winAccent = win;
            if (!win) g.set.accent = c;
            Changed();
          };
        else
          act = custom ? std::function<void()>([] { PickColor(g.set.custom, 3); }) : [i] {
            g.set.theme = i == 0 ? 4 : int(i) - 1;
            Changed();
          };
        Hot& h = AddHot(Move(swatch(i, sw.size(), it.y), PAD, top), 13, Prefs, act);
        h.live = parts[k][i];
        h.scrolls = true;
        h.role = ROLE_SYSTEM_RADIOBUTTON;
        h.checked = sw[i].second;
        h.name = custom ? (it.kind == Accents ? L"Custom accent color" : L"Custom menu color")
                 : win  ? (it.kind == Accents ? L"Windows accent color" : L"Windows mode, dark or light")
                        : it.kind == Accents ? kAccents[i - 1].first : kSurfaces[i - 1].first;
      }
    }
  }
}

// ---- search bar, footer and search page

static void PowerMenu() {
  std::vector<PopItem> items{{L"\xE72E", {}, L"Lock", [] { Hide(), DoPower(Power::Lock); }},
                             {L"\xF3B1", {}, L"Sign out", [] { Hide(), DoPower(Power::SignOut); }}};
  if (Bar()) items.insert(items.begin(), {L"\xE77B", {}, L"Account", Opener(L"ms-settings:yourinfo")});  // Bar has no user in its row
  if (!PowerRestricted())
    items.insert(items.end(), {{L"\xE708", {}, L"Sleep", [] { Hide(), DoPower(Power::Sleep); }}});
  if (!PowerRestricted() && CanHibernate()) items.push_back({L"\xE769", {}, L"Hibernate", [] { Hide(), DoPower(Power::Hibernate); }});
  if (!PowerRestricted())
    items.insert(items.end(), {{L"\xE777", {}, L"Restart", [] { Hide(), DoPower(Power::Restart); }},
                               {L"\xE7E8", {}, L"Shut down", [] { Hide(), DoPower(Power::ShutDown); }}});
  OpenPopup(std::move(items), g.ring, -1, true);
}

// Classic's right column, as in Windows 7: the user's picture and name on top, then the main folders and tools on one card.
static void BuildSide(wuc::ContainerVisual const& panel) {
  static constexpr std::tuple<wchar_t const*, wchar_t const*, wchar_t const*> kPlaces[] = {
      {L"\xE8A5", L"Documents", L"shell:Personal"},       {L"\xE896", L"Downloads", L"shell:Downloads"},
      {L"\xE91B", L"Pictures", L"shell:My Pictures"},     {L"\xEC4F", L"Music", L"shell:My Music"},
      {L"\xE714", L"Videos", L"shell:My Video"},          {L"\xE977", L"This PC", L"shell:MyComputerFolder"},
      {L"\xE713", L"Windows Settings", L"ms-settings:"}, {L"\xE756", L"Run...", L"shell:::{2559a1f3-21d7-11d4-bdaf-00c04f60b9f0}"}};
  const float x0 = PAD + LW + 10, sw = CW - LW - 10, cy = ContentY(), top = 54;
  const float pitch = (CH - top - 8) / std::size(kPlaces);  // the card ends level with the All apps row, rows spread evenly
  const D2D1_RECT_F user{0, 0, sw, 46}, av{3, 3, 43, 43};
  const float cardH = CH - top;
  g.side = Paint(sw, CH, g.scale, [&](DC* dc) { Fill(dc, {0, top, sw, top + cardH}, INNER, Layer()); });
  const auto rows = Paint(sw, CH, g.scale, [&](DC* dc) {
    if (g.avatar) {
      CircleImage(dc, g.avatar.get(), av);
    } else {
      Fill(dc, av, 20, Accent());
      Text(dc, {g.user.c_str(), std::min<size_t>(1, g.user.size())}, 16, Font::Semibold, av, OnAccent(), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    Text(dc, g.user, 14, Font::Semibold, {av.right + 10, 0, sw - 4, 46}, Ink());
    for (size_t i = 0; i < std::size(kPlaces); ++i) {
      const float y = top + 4 + i * pitch;
      Text(dc, std::get<0>(kPlaces[i]), 15, Font::Icon, {10, y, 34, y + pitch}, Ink(), DWRITE_TEXT_ALIGNMENT_CENTER);
      Text(dc, std::get<1>(kPlaces[i]), 13, Font::Text, {42, y, sw - 8, y + pitch}, Ink());
    }
  });
  Place(panel, g.side, x0, cy);
  g.sideOn = Visible() == Home || Visible() == All;
  g.side.Opacity(g.sideOn ? 1.f : 0.f);
  Hot& me = AddHot(Move(user, x0, cy), 23, SIDE, Opener(L"ms-settings:yourinfo"));
  me.name = g.user + L", account settings";
  me.live = Lift(rows, g.side, user, 0, 46);
  me.live.art = g.avatar;
  for (size_t i = 0; i < std::size(kPlaces); ++i) {
    const float y = top + 4 + i * pitch;
    AddHot(Move({4, y, sw - 4, y + pitch - 2}, x0, cy), ROW_R, SIDE, Opener(std::get<2>(kPlaces[i]))).name = std::get<1>(kPlaces[i]);
    g.hots.back().live = Lift(rows, g.side, {4, y, sw - 4, y + pitch}, 8, 36);
  }
}

static void BuildChrome(wuc::ContainerVisual const& panel) {
  const float s = g.scale, fy = Bar() ? PAD + (BAR - FOOT) / 2 : FooterY();  // Bar: the buttons share the search row
  std::vector<std::pair<wchar_t const*, Power>> power;
  const bool restricted = PowerRestricted();
  for (auto [glyph, p, on] : {std::tuple{L"\xE72E", Power::Lock, g.set.pLock}, {L"\xF3B1", Power::SignOut, g.set.pSignOut},
                              {L"\xE708", Power::Sleep, g.set.pSleep && !restricted},
                              {L"\xE769", Power::Hibernate, g.set.pHibernate && !restricted && CanHibernate()},
                              {L"\xE777", Power::Restart, g.set.pRestart && !restricted}, {L"\xE7E8", Power::ShutDown, g.set.pShutDown && !restricted}})
    if (on) power.push_back({glyph, p});
  const bool menu = power.empty();
  if (menu) power = {{L"\xE7E8", Power::ShutDown}};  // one button that opens the power menu
  const float p0 = CW - power.size() * 44 + 4, cogX = p0 - 44, actX = cogX - 44, nameW = std::min(TextWidth(g.user, 13, Font::Text), cogX - 64);
  if (Bar()) SBW = actX - 8;
  else if (Classic()) SBW = cogX - 10;  // Classic: the search bar fills the footer row up to the cog, so fewer power buttons give it more room
  const float sy = SearchY();
  if (!Classic() && !Bar())  // the footer's strip runs edge to edge
    Place(panel, Paint(W, FOOT + 16, s, [](DC* dc) { Fill(dc, {0, 0, W, FOOT + 16}, 0, T().light ? Rgb(0, .035f) : Rgb(T().tint, .04f)); }), 0, fy - 8);
  g.searchBar = Paint(SBW, BAR, s, PaintSearchBar);
  Place(panel, g.searchBar, PAD, sy);
  g.lens = Paint(24, 24, s, PaintLens);
  g.lens.CenterPoint({12, 12, 0});
  Place(panel, g.lens, PAD + (Bar() ? 18 : 13.5f), sy + BAR / 2 - 12);
  g.underline = nullptr;
  if (!g.hc && g.set.underline && !Bar()) {  // focused Windows 11 text box: a solid accent bottom edge that follows the rounded corners
    g.underline = Paint(SBW, 2, s, [](DC* dc) { Fill(dc, {0, 2 - BAR, SBW, 2}, INNER, Accent()); });
    Place(panel, g.underline, PAD, sy + BAR - 2);
  }
  g.caret = g.comp.CreateSpriteVisual();
  g.caret.Size({1.5f, 20.f});
  g.caret.Brush(g.comp.CreateColorBrush(WinColor(g.hc ? Ink() : Accent())));
  Place(panel, g.caret, PAD + QX(), sy + BAR / 2 - 10.f);
  g.side = nullptr;
  if (Classic()) BuildSide(panel);
  g.divider = nullptr;
  g.barFoot = nullptr;
  g.barAction = nullptr;
  if (Bar()) {  // hairline under the search row + bottom action bar
    g.divider = Paint(W, 1, s, [](DC* dc) { Fill(dc, {0, 0, W, 1}, 0, Stroke()); });
    Place(panel, g.divider, 0, PAD + BAR + GAP / 2);
    g.divider.Opacity(CH > 0 ? 1.f : 0.f);
    const float fh = g.set.compact ? 32.f : 36.f;
    g.barFoot = Paint(W, fh, s, PaintBarFoot);
    g.barFootOn = Visible() == Find;
    Place(panel, g.barFoot, 0, g.barFootOn ? H - fh : H);
    g.barFoot.Opacity(g.barFootOn ? 1.f : 0.f);
  }

  const float m = FOOT / 2;  // footer row middle: buttons are 40 high around it
  if (Bar()) {  // contextual Clear (×) when typing, Quick Access toggle (⌄) when empty — exact 40×40 matching Settings & Power
    g.barAction = Paint(40, 40, s, PaintBarAction);
    g.barAction.CenterPoint({20, 20, 0});
    Place(panel, g.barAction, PAD + actX, fy + m - 20);
    Hot& act = AddHot({PAD + actX, fy + m - 20, PAD + actX + 40, fy + m + 20}, 20, -1, [] {
      if (g.page == Prefs) return;
      if (!g.query.empty()) {
        SetWindowTextW(g.edit, L"");
      } else {
        g.barQuick = !g.barQuick;
        g.sel = 0, g.resScroll = 0;
        UpdateResults();
        UpdateSearchBar();
      }
    });
    act.name = L"Clear or Quick Access";
    act.live.icon = g.barAction;
  }
  g.cog = Paint(40, 40, s, [](DC* dc) { Fill(dc, {0, 0, 40, 40}, 20, Layer()); });
  Place(panel, g.cog, PAD + cogX, fy + m - 20);
  g.cog.CenterPoint({20, 20, 0});
  g.cog.Opacity(g.page == Prefs ? 1.f : 0.f);
  Place(panel, Paint(CW, FOOT, s, [&](DC* dc) {
          const D2D1_RECT_F av{6, m - 15, 36, m + 15};
          if (!Classic() && !Bar()) {  // Classic's user is at the top of the right column; Bar has none
            if (g.avatar) {
              CircleImage(dc, g.avatar.get(), av);
            } else {
              Fill(dc, av, 15, Accent());
              Text(dc, {g.user.c_str(), 1}, 13, Font::Semibold, av, OnAccent(), DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            Text(dc, g.user, 13, Font::Text, {48, m - 20, 49 + nameW, m + 20}, Ink());
          }
        }),
        PAD, fy);
  if (!Classic() && !Bar()) AddHot({PAD, fy + m - 20, PAD + 61 + nameW, fy + m + 20}, 20, -1, Opener(L"ms-settings:yourinfo")).name = g.user + L", account settings";
  auto glyph = [&](float x, wchar_t const* c) {
    return IconSprite(panel, x, fy + m - 20, 40, [&](DC* dc) { Text(dc, c, 16, Font::Icon, {0, 0, 40, 40}, Bar() ? Sub() : Ink(), DWRITE_TEXT_ALIGNMENT_CENTER); });
  };
  Hot& cog = AddHot({PAD + cogX, fy + m - 20, PAD + cogX + 40, fy + m + 20}, 20, -1, [] {
    SetWindowTextW(g.edit, L"");
    ShowPage(g.page == Prefs ? Home : Prefs);
  });
  cog.name = L"Settings";
  cog.live = glyph(PAD + cogX, L"\xE713");
  cog.live.turn = 45;
  g.cogIcon = cog.live.icon;
  g.cogIcon.RotationAngleInDegrees(CogAngle());
  static constexpr wchar_t const* kPowerNames[] = {L"Lock", L"Sign out", L"Sleep", L"Restart", L"Shut down", L"Hibernate"};
  for (size_t i = 0; i < power.size(); ++i) {
    const D2D1_RECT_F r{PAD + p0 + i * 44, fy + m - 20, PAD + p0 + i * 44 + 40, fy + m + 20};
    if (menu)
      AddHot(r, 20, -1, [r] {
        g.anchor = {r.right, Bar() ? 2 * PAD + BAR + 6 : r.top - 8};  // Bar: drops clear of the closed bar
        PowerMenu();
      }).name = L"Power";
    else
      AddHot(r, 20, -1, [p = power[i].second] {
        Hide();
        DoPower(p);
      }).name = kPowerNames[int(power[i].second)];
    g.hots.back().live = glyph(r.left, power[i].first);
  }
}

static void BuildSearch(wuc::ContainerVisual const& page) {
  g.chipRects.clear();
  float x = 0;
  for (int c = 0; c < 4 && !Bar(); ++c) {
    const float w = 28 + TextWidth(kChips[c], 12, Font::Text);
    g.chipRects.push_back({x, 1, x + w, 29});
    Hot& h = AddHot(Move(g.chipRects[c], PAD, ContentY()), 14, Find, [c] {
      g.slide = c < g.chip ? -30.f : 30.f;
      g.chip = Chip(c);
      g.sel = 0, g.resScroll = 0;
      UpdateResults();
    });
    h.name = kChips[c];
    h.role = ROLE_SYSTEM_PAGETAB;
    x += w + 6;
  }
  if (!Bar()) {
    Place(page, Paint(CW, 38, g.scale, [](DC* dc) {
            for (auto& r : g.chipRects) Fill(dc, r, 14, Layer());
          }),
          0, 0);
    auto on = g.comp.CreateShapeVisual();  // the accent pill slides from filter to filter, under the labels
    on.Size({CW, 38});
    g.chipShape = g.comp.CreateRoundedRectangleGeometry();
    g.chipShape.CornerRadius({14, 14});
    auto fill = g.comp.CreateSpriteShape(g.chipShape);
    fill.FillBrush(g.comp.CreateColorBrush(WinColor(Accent())));
    on.Shapes().Append(fill);
    page.Children().InsertAtTop(on);
    const auto r = g.chipRects[g.chip];
    g.chipShape.Offset({r.left, r.top});
    g.chipShape.Size({r.right - r.left, r.bottom - r.top});
    g.chips = Paint(CW, 38, g.scale, PaintChips);
    Place(page, g.chips, 0, 0);
  }
  auto clip = g.resClip = g.comp.CreateContainerVisual();  // rows scroll under the chips
  clip.Size({CW, RES_H});
  clip.Clip(g.comp.CreateInsetClip());
  g.resList = g.comp.CreateContainerVisual();
  g.pillH = RROW;
  g.pill = Paint(CW, g.pillH, g.scale, PaintPill);
  g.pill.IsVisible(false);
  Place(g.resList, g.pill, 0, 0);
  g.resultsView = g.comp.CreateContainerVisual();
  Place(g.resList, g.resultsView, 0, 0);
  Place(clip, g.resList, 0, 0);
  g.resThumb = g.comp.CreateSpriteVisual();
  g.resThumb.Size({3.f, 36.f});
  auto thumbCol = Sub();
  thumbCol.a = .55f;
  g.resThumb.Brush(g.comp.CreateColorBrush(WinColor(thumbCol)));
  g.resThumb.Opacity(0.f);
  Place(clip, g.resThumb, CW - 4, 0);
  Place(page, clip, 0, ChipsH());
}

// All apps, search and Settings are painted on first visit, so a rebuild (also one at open) costs only Home.
static void Need(Page p) {
  if (g.built[p]) return;
  g.built[p] = true;
  if (p == All) BuildAll(g.pages[All]);
  if (p == Find) BuildSearch(g.pages[Find]);
  if (p == Prefs) BuildPrefs(g.pages[Prefs]);
}

static void Build() {
  auto& c = g.comp;
  SetLayout();
  g.dirty = false;
  g.hots.clear();
  g.hot = g.row = -1;
  g.popup = nullptr;
  g.homeList = nullptr, g.homeThumb = nullptr;
  g.homeH = 0;
  g.rows.clear();  // they point into g.apps and g.tree
  g.letters.clear();
  g.chipRects.clear();
  g.resRows.clear();
  g.resRowH.clear();
  g.resLive.clear();
  g.prefLive.clear();
  g.treeLive.clear();
  g.excited = g.squeezedLive = {};
  g.squeezed = false;
  g.pillH = 0;
  g.backdrop = g.set.backdrop;
  g.thumb = g.chips = g.pill = g.resThumb = g.barFoot = g.barAction = nullptr;
  g.barFootOn = false;
  g.list = g.prefView = nullptr;
  g.chipShape = nullptr;
  g.recentCards = nullptr;
  g.listClip = g.resList = g.resultsView = g.resClip = nullptr;
  auto panel = c.CreateContainerVisual();
  panel.Size({W, H});
  g.frame = {panel};
  auto outline = g.outline = c.CreateRoundedRectangleGeometry();
  outline.Size({W, H});
  outline.CornerRadius({R, R});
  panel.Clip(c.CreateGeometricClip(outline));  // anti-aliased round corners
  auto layer = [&](wuc::CompositionBrush const& brush) {
    auto v = c.CreateSpriteVisual();
    v.Size({W, H});
    v.Brush(brush);
    panel.Children().InsertAtTop(v);
    g.frame.push_back(v);
  };
  // Acrylic: the windows behind, as DWM blurs them for Windows 11 menus, softened a little more.
  // Mica: the blurred wallpaper Windows 11 app windows use; Mica Alt lets more of its color through.
  float alpha = 1;
  if (g.glass) {
    wuc::CompositionBrush wallpaper{nullptr};
    if (g.set.backdrop != 0)
      if (auto w = c.try_as<wuc::ICompositorWithBlurredWallpaperBackdropBrush>()) wallpaper = w.TryCreateBlurredWallpaperBackdropBrush();
    if (wallpaper) {
      layer(wallpaper);
      alpha = g.set.backdrop == 1 ? .8f : .55f;
    } else {
      auto blur = winrt::make_self<Blur>();
      blur->sigma = 10;
      blur->source = wuc::CompositionEffectSourceParameter(L"backdrop");
      static const auto factory = c.CreateEffectFactory(blur.as<winrt::Windows::Graphics::Effects::IGraphicsEffect>());  // one compositor, one blur: made once
      auto brush = factory.CreateBrush();
      brush.SetSourceParameter(L"backdrop", c.CreateHostBackdropBrush());
      layer(brush);
      alpha = T().alpha;
    }
  }
  layer(c.CreateColorBrush(WinColor(Rgb(T().base, alpha))));
  auto border = c.CreateShapeVisual();
  border.Size({W, H});
  const float px = std::max(1.f, std::round((Bar() ? .75f : 1.25f) * g.scale)) / g.scale;  // whole pixels: 1 at 100%, 2 at 125% and up (Bar: 200%)
  auto edge = g.edge = c.CreateRoundedRectangleGeometry();
  g.edgePx = px;
  g.frame.push_back(border);
  edge.Offset({px / 2, px / 2});
  edge.Size({W - px, H - px});
  edge.CornerRadius({R - px / 2, R - px / 2});
  auto stroke = c.CreateSpriteShape(edge);
  auto rim = Stroke();
  if (!g.hc) rim.a *= 1.35f;  // a touch more solid than the inner strokes
  if (g.hc || T().light) {
    stroke.StrokeBrush(c.CreateColorBrush(WinColor(rim)));
  } else {  // glass lit from above
    auto light = c.CreateLinearGradientBrush();
    light.StartPoint({0, 0}), light.EndPoint({0, 1});
    for (auto [at, k] : {std::pair{0.f, 1.9f}, {.35f, .9f}, {1.f, .7f}}) {
      auto tone = rim;
      tone.a *= k;
      light.ColorStops().Append(c.CreateColorGradientStop(at, WinColor(tone)));
    }
    stroke.StrokeBrush(light);
  }
  stroke.StrokeThickness(px);
  border.Shapes().Append(stroke);
  panel.Children().InsertAtTop(border);

  auto content = g.content = c.CreateContainerVisual();
  content.Size({CW, CH});
  content.Clip(c.CreateInsetClip());
  Place(panel, content, PAD, ContentY());
  for (int p : {Home, All, Find, Prefs}) {
    g.pages[p] = c.CreateContainerVisual();
    g.pages[p].Size({CW, CH});
    g.pages[p].IsVisible(p == Visible());
    g.built[p] = p == Home;
    content.Children().InsertAtTop(g.pages[p]);
  }
  if (Classic()) BuildClassicHome(g.pages[Home]);
  else if (Bar()) g.tiles.clear(), g.slots.clear();  // no first page: the search bar and footer
  else BuildHome(g.pages[Home]);
  BuildChrome(panel);

  g.hover = c.CreateShapeVisual();
  g.hover.Size({W, H});
  g.hoverShape = c.CreateRoundedRectangleGeometry();
  auto fill = c.CreateSpriteShape(g.hoverShape);
  g.hoverFill = c.CreateColorBrush(WinColor(HoverColor()));
  fill.FillBrush(g.hoverFill);
  g.hover.Shapes().Append(fill);
  g.hover.Opacity(0);
  g.hoverOn = g.hoverLow = false;
  panel.Children().InsertAtTop(g.hover);

  g.focusRing = c.CreateShapeVisual();  // visible focus ring for keyboard use
  g.focusRing.Size({W, H});
  g.ringShape = c.CreateRoundedRectangleGeometry();
  auto ring = c.CreateSpriteShape(g.ringShape);
  ring.StrokeBrush(c.CreateColorBrush(WinColor(Ink())));
  ring.StrokeThickness(2);
  g.focusRing.Shapes().Append(ring);
  g.focusRing.Opacity(0);
  g.ring = false;
  panel.Children().InsertAtTop(g.focusRing);

  g.panel = panel;
  g.at = Visible();
  auto root = c.CreateContainerVisual();  // DPI scale lives here, so the panel moves in DIPs
  root.Scale({g.scale, g.scale, 1});
  root.Offset({float(Room()), float(Room()), 0});
  root.Children().InsertAtTop(panel);
  if (Bar())  // outside the panel's clip, so popups below the panel get hover and focus too
    for (auto v : {g.hover, g.focusRing}) {
      panel.Children().Remove(v);
      v.Size({W, BarMaxH() + POP_ROOM});
      root.Children().InsertAtTop(v);
    }
  g.target.Root(root);
  g.root = root;
  UpdateResults();
  UpdateSearchBar();
  if (g.shown && !Bar() && g.panelPx.cy != std::lround(H * g.scale)) Fit(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTOPRIMARY), false);  // Modern: other rows, another height
}

// ---- dragging pinned tiles: drop between tiles to reorder, on a tile's center to make a folder

static void EndDrag(bool drop) {
  if (!g.dragging) return;
  g.dragging = false;
  g.dropBar.IsVisible(false);
  HideHover();
  const size_t from = g.slots[g.pressSlot];
  if (drop && g.dropAt >= 0) {
    auto& pins = g.set.pins;
    if (g.merge) {
      Pin moved = std::move(pins[from]);
      Pin& to = pins[g.slots[g.dropAt]];
      to.apps.insert(to.apps.end(), moved.apps.begin(), moved.apps.end());
      if (to.folder.empty()) to.folder = L"Folder";
      pins.erase(pins.begin() + from);
    } else {
      size_t at = size_t(g.dropAt) < g.slots.size() ? g.slots[g.dropAt] : pins.size();
      Pin moved = std::move(pins[from]);
      pins.erase(pins.begin() + from);
      if (at > from) --at;
      pins.insert(pins.begin() + at, std::move(moved));
    }
    g.set.hasPins = true;
  }
  Changed();  // also puts every tile back in its place
}

static void Drag(float x, float y) {
  auto& [tile, base] = g.tiles[g.pressSlot];
  if (!g.dragging) {
    if (std::hypot(x - g.press.x, y - g.press.y) < 6) return;
    g.dragging = true;
    if (g.squeezed) Press(g.squeezedLive, false);
    g.squeezed = false;
    tile.StopAnimation(L"Scale");
    SetHover(-1, -1);
    g.pages[Home].Children().Remove(tile);  // drawn above the other tiles
    g.pages[Home].Children().InsertBelow(tile, g.dropBar);
    tile.Scale({1.06f, 1.06f, 1});
    tile.Opacity(.9f);
  }
  tile.Offset(base + float3{x - g.press.x, y - g.press.y, 0});
  const float px = x - PAD, py = y - ContentY(), step = TILE_W + 4;
  const bool movingFolder = !g.set.pins[g.slots[g.pressSlot]].folder.empty();
  g.merge = false;
  g.dropAt = -1;
  for (size_t k = 0; k < g.slots.size(); ++k) {
    const auto r = SlotRect(k);
    if (int(k) == g.pressSlot || movingFolder || !In(r, px, py)) continue;
    if (std::fabs(px - (r.left + r.right) / 2) < TILE_W * .28f) g.merge = true, g.dropAt = int(k);
  }
  if (g.merge) {
    g.dropBar.IsVisible(false);
    return ShowHover(Move(SlotRect(g.dropAt), PAD, ContentY()), INNER);
  }
  HideHover();
  const int row = std::clamp(int((py - 38) / (TILE_H + 4)), 0, PROWS - 1), col = std::clamp(int(std::lround(px / step)), 0, 6);
  g.dropAt = std::clamp(row * 6 + col, 0, int(g.slots.size()));
  const float bx = std::clamp(col * step - 3.5f, 0.f, CW - 3);
  g.dropBar.Offset(Snap(bx, 38 + row * (TILE_H + 4) + 13));
  g.dropBar.IsVisible(g.dropAt != g.pressSlot && g.dropAt != g.pressSlot + 1);
  if (!g.dropBar.IsVisible()) g.dropAt = -1;  // dropping in its own place changes nothing
}

// ---- pages, show and hide

static void ShowPage(Page p, bool animate) {
  ClosePopup();
  SetHover(-1, -1);
  if (p != Home) g.barQuick = false;
  g.page = p;
  Refit();
  Need(Visible());
  UpdateBarFoot();
  if (p == Prefs) SetPrefScroll(0);
  if (animate && g.motion) {  // the cog and the disc behind it show whether settings are open
    Animate(g.cog, L"Opacity", std::nullopt, p == Prefs ? 1.f : 0.f, 120ms, Ease(0, 0, .2f, 1));
    Go(g.cog, L"Scale", std::nullopt, p == Prefs ? float3{1, 1, 1} : float3{.5f, .5f, 1}, Look().page);
    Go(g.cogIcon, L"RotationAngleInDegrees", std::nullopt, CogAngle(), Look().page);
  } else {
    g.cog.StopAnimation(L"Opacity"), g.cog.StopAnimation(L"Scale");
    g.cog.Opacity(p == Prefs ? 1.f : 0.f), g.cog.Scale({1, 1, 1});
    g.cogIcon.StopAnimation(L"RotationAngleInDegrees"), g.cogIcon.RotationAngleInDegrees(CogAngle());
  }
  Turn({p == Home ? -16.f : 16.f, 0, 0}, animate && g.motion);
}

// Aliased region with a smaller radius than the clip: it holds the anti-aliased edge, corners stay click-through.
// `open`: the whole window, for motion: the strip down to the taskbar the panel slides through and the room it overshoots into.
static void SetRegion(bool open) {
  const auto [w, h] = g.panelPx;
  const int room = Room();
  SetWindowRgn(g.hwnd, open ? nullptr : CreateRoundRectRgn(room, room, room + w + 1, room + h + 1, g.panelR, g.panelR), FALSE);
}

static void Reset() {  // closed-menu state: empty search, first chip, Quick Access closed
  g.chip = ChipAll;
  g.renaming = -1;
  g.barQuick = false;
  SetWindowTextW(g.edit, L"");
}

// Sizes and places the window for the layout. Centered taskbar: centered menu. Left-aligned taskbar: menu on the left.
// `gap`: the window region covers the whole window, for the open motion.
static void Fit(HMONITOR mon, bool gap) {
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(mon, &mi);
  const bool left = g.left = RegDword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", L"TaskbarAl", 1) == 0;
  const int w = std::lround(W * g.scale), h = std::lround(H * g.scale), edge = std::lround(EDGE * g.scale), room = Room();
  const RECT& wa = mi.rcWork;
  // The window reaches down to the taskbar so the panel can slide up from its edge, and has room around the panel for
  // overshoot; the region opens both while the panel moves.
  g.panelPx = {w, h};
  g.panelR = std::lround(2 * R * g.scale) - 6;
  SetRegion(gap);
  if (Bar()) {  // centered, ~23% down the work area (Raycast / PowerToys sweet spot); grows downward with room for overshoot
    const int x = (wa.left + wa.right - w) / 2, y = wa.top + (wa.bottom - wa.top) * 23 / 100;
    const int tall = std::lround((BarMaxH() + POP_ROOM) * g.scale);  // Refit() changes only the region, never the window
    SetWindowPos(g.hwnd, HWND_TOPMOST, x - room, y - room, w + 2 * room, tall + 2 * room, SWP_SHOWWINDOW);
  } else {
    const int x = left ? wa.left + edge : (wa.left + wa.right - w) / 2;
    SetWindowPos(g.hwnd, HWND_TOPMOST, x - room, wa.bottom - h - edge - room, w + 2 * room, room + h + edge, SWP_SHOWWINDOW);
  }
  // The edit sits under the search text so the IME candidate window opens there. It draws nothing itself.
  MoveWindow(g.edit, room + std::lround((PAD + QX()) * g.scale), room + std::lround((SearchY() + BAR / 2 - 10) * g.scale),
             std::lround((SBW - 18 - QX()) * g.scale), std::lround(20 * g.scale), FALSE);
}

// The display changed under the open menu: taking focus from an exclusive fullscreen game restores the desktop resolution
// after Show() has placed the window for the game's.
static void Reposition() {
  if (!g.shown) return;
  EndDrag(false);
  ClosePopup();
  const HMONITOR mon = MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTOPRIMARY);
  if (const float scale = ScaleFor(mon); scale != g.scale) {
    g.scale = scale;
    Build();
  }
  Fit(mon, false);
}

// The menu opens: the contents of the page, the side column and the footer land one by one, in styles that have a step.
static void LandAll() {
  if (!Look().step) return;
  const Page p = Visible();
  int nth = 0, side = 0, foot = 0;
  if (p == Prefs) {  // a new style chosen in settings plays there
    for (auto& l : g.prefLive)
      if (const float y = l.base.y - g.prefScroll; y > -CARD && y < CH) Land(l, nth++);
  } else if (p == Home) {
    for (auto& [tile, base] : g.tiles) Land(Live{tile.as<wuc::ContainerVisual>(), nullptr, base}, nth++);
    if (g.recentCards) Land(Live{g.recentCards, nullptr, g.recentBase}, nth++);
  }
  for (size_t i = 0; i < g.hots.size(); ++i) {
    Hot const& h = g.hots[i];
    if (h.page == Home && p == Home && Classic() && HotLive(i)) Land(h.live, nth++);
    if (h.page == SIDE && p != Prefs) Land(h.live, side++, 15ms);
    if (h.page == -1) Land(h.live, foot++, 20ms);
  }
}

// Takes the foreground, also from a fullscreen app. A zero mouse move makes this the process that sent the last input, which
// Windows lets take the foreground.
static bool Focus() {
  if (!SetForegroundWindow(g.hwnd) || GetForegroundWindow() != g.hwnd) {
    INPUT none{INPUT_MOUSE};
    SendInput(1, &none, sizeof none);
    SetForegroundWindow(g.hwnd);
  }
  SetFocus(g.edit);
  return GetForegroundWindow() == g.hwnd;
}

// 250 ms after opening: focus changes in the first 200 ms are ignored by WM_ACTIVATE, so look at the result once.
static void CheckFocus() {
  const HWND fg = GetForegroundWindow();
  if (!g.shown || g.picking || fg == g.hwnd) return;
  wchar_t cls[32]{};
  if (fg) GetClassNameW(fg, cls, 32);
  const bool taskbar = !fg || !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd");
  if (g.focused && !taskbar) return Hide();  // the user went elsewhere
  if (!Focus()) LOG(L"focus: still on another window (class %s)", cls);
}

static void Show(HMONITOR mon = nullptr) {  // the Start button's monitor; the cursor's for the test hotkey
  if (const HWND fg = GetForegroundWindow(); fg && fg != g.hwnd) g.prev = fg;
  KillTimer(g.hwnd, 7), KillTimer(g.hwnd, 8), KillTimer(g.hwnd, 12), KillTimer(g.hwnd, 15);
  const bool reopening = g.closing;  // reopened mid close: animate back from where the panel is
  if (reopening) g.closing = false, Reset();
  POINT pt;
  GetCursorPos(&pt);
  if (!mon) mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
  if (const bool motion = AnimationsOn(); motion != g.motion) g.motion = motion, g.dirty = true;  // no visual stays mid-motion
  const bool hc = HighContrast();
  if (hc != g.hc) {
    g.hc = hc;
    g.t = MakeTheme(g.set);
    g.dirty = true;
  }
  const bool glass = WantGlass();
  if (const float scale = ScaleFor(mon); scale != g.scale || glass != g.glass) {
    g.scale = scale;
    g.glass = glass;
    g.dirty = true;
  }
  g.scroll = 0;
  if (Collapse(g.tree) || g.dirty) {  // Classic folders open again closed, as in Windows 7
    g.page = Home;
    Build();
  } else {
    ListScroll(0, false);
    if (g.page != Home) ShowPage(Home, false);
  }

  SetHomeScroll(0);
  Fit(mon, g.motion);
  g.focused = Focus();
  g.shown = true;
  SetPropW(g.hwnd, L"NeonStart.Open", HANDLE(1));  // read by NeonHook
  SetTimer(g.hwnd, 13, 250, nullptr);
  g.openTime = GetTickCount64();  // suppress WM_ACTIVATE WA_INACTIVE for a short window
  UpdateSearchBar();

  Enter(reopening);
}

static bool AnimationsOn() {  // Windows' "Animation effects" switch wins over the style
  BOOL anim = TRUE;
  SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0);
  return anim && g.set.anim != 0;
}

// Asks Windows to compose at the display's full rate while the menu is open: displays with a dynamic refresh rate idle lower.
static void FullRate(bool on) {
  static bool now = false;
  static const auto boost = reinterpret_cast<HRESULT(WINAPI*)(BOOL)>(
      GetProcAddress(LoadLibraryExW(L"dcomp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), "DCompositionBoostCompositorClock"));
  if (boost && std::exchange(now, on) != on) boost(on);
}

// Unfold: the panel's outline collapsed onto the taskbar edge, or onto the middle in Bar.
static std::pair<float2, float2> Folded() {
  return Bar() ? std::pair{float2{W / 2, 0}, float2{0, H}} : std::pair{float2{0, H}, float2{W, 0}};
}

// The open motion of the current style (Vain Start elastic bloom + spring overshoot across Modern, Classic & Bar).
// A reopen mid close continues seamlessly from where the panel is.
static void Enter(bool reopening) {
  if (!g.shown) return;
  for (auto prop : {L"Offset", L"Opacity", L"Scale"}) g.panel.StopAnimation(prop);
  for (auto& shape : {g.outline, g.edge}) shape.StopAnimation(L"Offset"), shape.StopAnimation(L"Size");
  if (!g.motion) {
    g.panel.Offset({0, 0, 0}), SetNow(g.panel, L"Offset", float3{0, 0, 0});
    g.panel.StopAnimation(L"Opacity"), g.panel.Opacity(1);
    g.panel.Scale({1, 1, 1}), SetNow(g.panel, L"Scale", float3{1, 1, 1});
    g.outline.Offset({0, 0}), g.outline.Size({W, H}), SetNow(g.outline, L"Offset", float2{0, 0}), SetNow(g.outline, L"Size", float2{W, H});
    g.edge.Offset({g.edgePx / 2, g.edgePx / 2}), g.edge.Size({W - g.edgePx, H - g.edgePx});
    SetNow(g.edge, L"Offset", float2{g.edgePx / 2, g.edgePx / 2}), SetNow(g.edge, L"Size", float2{W - g.edgePx, H - g.edgePx});
    return SetRegion(false);
  }
  Style const& s = Look();
  FullRate(true);
  SetRegion(true);
  g.panel.CenterPoint({!Bar() && g.left ? PAD + 24 : W / 2, Bar() ? PAD + BAR / 2 : H, 0});  // grows from the Start button's side
  auto from = [&](auto v) { return reopening ? std::nullopt : std::optional(v); };
  auto batch = g.comp.CreateScopedBatch(wuc::CompositionBatchTypes::Animation);
  const float rise = Bar() ? s.rise * .65f : s.rise;
  Go(g.panel, L"Offset", from(float3{0, rise, 0}), float3{0, 0, 0}, s.open);
  if (s.scale != 1 || s.scaleY != 1) Go(g.panel, L"Scale", from(float3{s.scale, s.scaleY, 1}), float3{1, 1, 1}, s.open);
  if (s.unfold) {
    const auto [at, size] = Folded();
    const Spring clipSpring{.96f, s.open.period};
    Go(g.outline, L"Offset", from(at), float2{0, 0}, clipSpring);
    Go(g.outline, L"Size", from(size), float2{W, H}, clipSpring);
    Go(g.edge, L"Offset", from(at), float2{g.edgePx / 2, g.edgePx / 2}, clipSpring);
    Go(g.edge, L"Size", from(size), float2{W - g.edgePx, H - g.edgePx}, clipSpring);
  } else if (s.bloom < 1.f && !Bar()) {
    // Vain Start elastic bloom: unfurls upward from the taskbar edge (~78% -> 100%) while panel.Scale delivers overshoot
    const float bh = H * s.bloom, by = H - bh;
    const Spring clipSpring{.96f, s.open.period};
    Go(g.outline, L"Offset", from(float2{0, by}), float2{0, 0}, clipSpring);
    Go(g.outline, L"Size", from(float2{W, bh}), float2{W, H}, clipSpring);
    Go(g.edge, L"Offset", from(float2{g.edgePx / 2, by + g.edgePx / 2}), float2{g.edgePx / 2, g.edgePx / 2}, clipSpring);
    Go(g.edge, L"Size", from(float2{W - g.edgePx, std::max(1.f, bh - g.edgePx)}), float2{W - g.edgePx, H - g.edgePx}, clipSpring);
  } else {
    g.outline.Offset({0, 0}), g.outline.Size({W, H});
    SetNow(g.outline, L"Offset", float2{0, 0}), SetNow(g.outline, L"Size", float2{W, H});
    g.edge.Offset({g.edgePx / 2, g.edgePx / 2}), g.edge.Size({W - g.edgePx, H - g.edgePx});
    SetNow(g.edge, L"Offset", float2{g.edgePx / 2, g.edgePx / 2}), SetNow(g.edge, L"Size", float2{W - g.edgePx, H - g.edgePx});
  }
  Animate(g.panel, L"Opacity", from(0.f), 1.f, ms(s.fade), Ease(0, 0, .2f, 1));
  if (g.underline && !reopening) {  // the accent line draws itself from the middle
    g.underline.CenterPoint({SBW / 2, 1, 0});
    Animate(g.underline, L"Scale", float3{0, 1, 1}, float3{1, 1, 1}, 180ms, Ease(.16f, 1, .3f, 1), 25ms);
  }
  batch.End();
  if (!reopening) LandAll();  // outside the batch: the click-through gap returns when the panel lands
  batch.Completed([gen = ++g.closeGen](auto&&, auto&&) {
    if (g.shown && gen == g.closeGen && !(Bar() && g.popup)) SetRegion(false);  // the gap under the panel is click-through again
  });
}

// Windows says when an app is added, removed or updated, Store apps included. Registered once per explorer, which sends these.
static void WatchApps() {
  static DWORD watched = 0;
  DWORD pid = 0;
  GetWindowThreadProcessId(FindWindowW(L"Shell_TrayWnd", nullptr), &pid);
  PIDLIST_ABSOLUTE folder = nullptr;
  if ((pid && pid == watched) || FAILED(SHGetKnownFolderIDList(FOLDERID_AppsFolder, 0, nullptr, &folder))) return;
  const SHChangeNotifyEntry entry{folder, FALSE};
  if (SHChangeNotifyRegister(g.hwnd, SHCNRF_ShellLevel | SHCNRF_NewDelivery, SHCNE_UPDATEDIR | SHCNE_UPDATEITEM | SHCNE_CREATE | SHCNE_DELETE,
                             WM_APP_APPS, 1, &entry))
    watched = pid;
  else LOG(L"no app change notices; the app list reloads hourly");
  CoTaskMemFree(folder);
}

static void StartLoad() {
  if (g.loading) return void(g.again = true);
  g.loading = true;
  const bool full = std::exchange(g.stale, false) || g.apps.empty();  // else only run counts and recent files
  std::thread([full, old = g.apps, tasks = g.tasks, oldTree = Classic() ? g.tree : std::vector<Node>{}, classic = Classic(), px = g.iconPx, hwnd = g.hwnd, since = g.set.since,
               recent = g.set.recent && g.set.layout == 0, urgent = g.showOnLoad]() mutable {
    if (!urgent && !old.empty()) {  // a reload while closed runs slowly on an efficient core; idle priority could starve it while it holds the heap's lock
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
      THREAD_POWER_THROTTLING_STATE slow{THREAD_POWER_THROTTLING_CURRENT_VERSION, THREAD_POWER_THROTTLING_EXECUTION_SPEED, THREAD_POWER_THROTTLING_EXECUTION_SPEED};
      SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &slow, sizeof slow);
    }
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    std::unique_ptr<Loaded> loaded;
    try {
      auto prev = std::move(old);  // released before the apartment closes
      auto prevTree = std::move(oldTree);
      loaded.reset(new Loaded{LoadApps(prev, px, since, full), recent && !classic ? LoadRecent(4, px) : std::vector<Entry>{}});
      loaded->full = full;
      if (classic) loaded->tree = full || prevTree.empty() ? LoadPrograms(prevTree, loaded->apps, px) : std::move(prevTree), loaded->usage = LoadUsage();
      loaded->tasks = tasks.empty() ? LoadTasks() : std::move(tasks);  // Windows' list does not change
    } catch (...) {
    }
    if (PostMessageW(hwnd, WM_APP_LOADED, 0, LPARAM(loaded.get()))) loaded.release();
    loaded.reset();
    LoadCommands();  // last: a dead network folder on PATH must not hold up the app list
    winrt::uninit_apartment();
  }).detach();
}

static void Hide(bool back) {
  if (!g.shown) return;
  g.shown = false;
  RemovePropW(g.hwnd, L"NeonStart.Open");
  // Closing never touches focus: an exclusive fullscreen game that lost focus when the menu opened stays minimized until the
  // user switches back (forcing it back flipped the resolution and took ~12 s to settle). `back` is kept for the callers.
  (void)back;
  g.openTime = 0;
  if (GetCapture() == g.hwnd) ReleaseCapture();
  if (g.squeezed) Press(g.squeezedLive, false);
  g.selecting = g.pressed = g.squeezed = false;
  EndDrag(false);
  ClosePopup();
  SetHover(-1, -1);
  g.caret.StopAnimation(L"Opacity");  // nothing animates while closed
  static auto finish = [] {
    ShowWindow(g.hwnd, SW_HIDE);
    FullRate(false);
    Reset();
    if (std::exchange(g.saveUsed, false)) SaveState(g.set);
    // Run counts and recent files once the Win key spam stops, at most once a minute unless something is known to have changed.
    // The app list only after a notice from Windows, or hourly in case one was missed.
    const ULONGLONG now = GetTickCount64(), age = now - g.loadedAt;
    if (now - g.listedAt > 3600'000) g.stale = true;
    SetTimer(g.hwnd, 7, g.stale ? 3000 : g.dirty || age > 55'000 ? 5000 : UINT(60'000 - age), nullptr);
    SetTimer(g.hwnd, 8, kTrimAfter, nullptr);
    if (g.dirty) SetTimer(g.hwnd, 14, 200, nullptr);  // after a launch: rebuild now, so the next open does not have to
  };
  if (!g.motion) return finish();
  g.closing = true;
  auto batch = g.comp.CreateScopedBatch(wuc::CompositionBatchTypes::Animation);
  SetRegion(true);
  Style const& s = Look();
  const ms out = ms(s.out);
  const auto ease = Ease(.32f, 0, .67f, 1);
  Animate(g.panel, L"Offset", std::nullopt, float3{0, Bar() ? 8.f : std::clamp(s.rise, 10.f, 28.f), 0}, out, ease);
  Animate(g.panel, L"Opacity", std::nullopt, 0.f, out, ease);
  if (s.scale != 1 || s.scaleY != 1)
    Animate(g.panel, L"Scale", std::nullopt, float3{std::min(.97f, (1 + s.scale) / 2), std::min(.94f, (1 + s.scaleY) / 2), 1}, out, ease);
  if (s.unfold) {
    const auto [at, size] = Folded();
    for (auto& shape : {g.outline, g.edge}) Animate(shape, L"Offset", std::nullopt, at, out, ease), Animate(shape, L"Size", std::nullopt, size, out, ease);
  }
  batch.End();
  batch.Completed([gen = ++g.closeGen](auto&&, auto&&) {
    if (g.closing && gen == g.closeGen) g.closing = false, finish();
  });
}

static void FirstRunPins() {  // the default pins, once the app list is known
  for (auto name : kDefaultPins)
    for (auto& e : g.apps)
      if (e.name == name) {
        g.set.pins.push_back({L"", {e.target}});
        break;
      }
  g.set.hasPins = true;
  SaveSettings(g.set);
}

// ---- screen readers: an MSAA object for the drawn controls; UI Automation reads it through its MSAA bridge

struct Access : IAccessible {
  LONG refs = 1;
  struct Item {
    std::wstring name, value;
    long role;
    int checked;
    D2D1_RECT_F r;  // panel DIPs
    bool visible;
  };
  static bool Get(LONG child, Item& out) {  // 1..hots, then All apps rows, then search results
    if (child < 1) return false;
    size_t i = size_t(child - 1);
    if (i < g.hots.size()) {
      Hot const& h = g.hots[i];
      out = {h.name, L"", h.role, h.checked, HotRect(i), g.shown && HotLive(i)};
      return true;
    }
    i -= g.hots.size();
    if (i < g.rows.size()) {
      out = {g.rows[i].e->name, L"", ROLE_SYSTEM_LISTITEM, -1, Move(g.rows[i].r, PAD, ContentY() + LIST_Y - g.scroll),
             g.shown && !g.popup && Visible() == All};
      return true;
    }
    i -= g.rows.size();
    if (i < g.results.size()) {
      const float ry = RowY(i), rh = RowH(i);
      out = {g.results[i].name, g.results[i].sub, ROLE_SYSTEM_LISTITEM, -1, {PAD, ContentY() + ChipsH() + ry - g.resScroll, PAD + CW, ContentY() + ChipsH() + ry + rh - g.resScroll},
             g.shown && !g.popup && Visible() == Find};
      return true;
    }
    return false;
  }
  static LONG Count() { return LONG(g.hots.size() + g.rows.size() + g.results.size()); }
  static bool Self(VARIANT const& v) { return v.vt == VT_I4 && v.lVal == CHILDID_SELF; }

  // IUnknown, IDispatch
  HRESULT __stdcall QueryInterface(REFIID id, void** out) override {
    if (id == IID_IUnknown || id == IID_IDispatch || id == IID_IAccessible) return AddRef(), *out = this, S_OK;
    return *out = nullptr, E_NOINTERFACE;
  }
  ULONG __stdcall AddRef() override { return InterlockedIncrement(&refs); }
  ULONG __stdcall Release() override {
    const LONG n = InterlockedDecrement(&refs);
    if (!n) delete this;
    return n;
  }
  HRESULT __stdcall GetTypeInfoCount(UINT* n) override { return *n = 0, S_OK; }
  HRESULT __stdcall GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
  HRESULT __stdcall GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
  HRESULT __stdcall Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override { return E_NOTIMPL; }

  // IAccessible
  HRESULT __stdcall get_accParent(IDispatch** out) override {
    return AccessibleObjectFromWindow(g.hwnd, DWORD(OBJID_WINDOW), IID_IDispatch, reinterpret_cast<void**>(out));
  }
  HRESULT __stdcall get_accChildCount(long* n) override { return *n = Count(), S_OK; }
  HRESULT __stdcall get_accChild(VARIANT, IDispatch** out) override { return *out = nullptr, S_FALSE; }  // simple elements
  HRESULT __stdcall get_accName(VARIANT v, BSTR* out) override {
    Item it;
    *out = SysAllocString(Self(v) ? L"Start" : Get(v.lVal, it) ? it.name.c_str() : L"");
    return S_OK;
  }
  HRESULT __stdcall get_accValue(VARIANT v, BSTR* out) override {
    Item it;
    *out = nullptr;
    if (!Self(v) && Get(v.lVal, it) && !it.value.empty()) *out = SysAllocString(it.value.c_str());
    return *out ? S_OK : S_FALSE;
  }
  HRESULT __stdcall get_accDescription(VARIANT v, BSTR* out) override { return get_accValue(v, out); }
  HRESULT __stdcall get_accRole(VARIANT v, VARIANT* out) override {
    Item it;
    out->vt = VT_I4;
    out->lVal = Self(v) ? ROLE_SYSTEM_MENUPOPUP : Get(v.lVal, it) ? it.role : ROLE_SYSTEM_CLIENT;
    return S_OK;
  }
  HRESULT __stdcall get_accState(VARIANT v, VARIANT* out) override {
    Item it;
    out->vt = VT_I4;
    out->lVal = 0;
    if (Self(v)) return S_OK;
    if (!Get(v.lVal, it)) return E_INVALIDARG;
    out->lVal = STATE_SYSTEM_FOCUSABLE | (it.visible ? 0 : STATE_SYSTEM_INVISIBLE) | (it.checked == 1 ? STATE_SYSTEM_CHECKED : 0);
    VARIANT focus;
    if (SUCCEEDED(get_accFocus(&focus)) && focus.vt == VT_I4 && focus.lVal == v.lVal) out->lVal |= STATE_SYSTEM_FOCUSED;
    return S_OK;
  }
  HRESULT __stdcall get_accHelp(VARIANT, BSTR* out) override { return *out = nullptr, S_FALSE; }
  HRESULT __stdcall get_accHelpTopic(BSTR* out, VARIANT, long*) override { return *out = nullptr, S_FALSE; }
  HRESULT __stdcall get_accKeyboardShortcut(VARIANT, BSTR* out) override { return *out = nullptr, S_FALSE; }
  HRESULT __stdcall get_accFocus(VARIANT* out) override {
    out->vt = VT_I4;
    out->lVal = g.hot >= 0 ? g.hot + 1
              : g.row >= 0 ? LONG(g.hots.size() + g.row + 1)
              : Visible() == Find && !g.results.empty() ? LONG(g.hots.size() + g.rows.size() + g.sel + 1)
                                                         : CHILDID_SELF;
    return S_OK;
  }
  HRESULT __stdcall get_accSelection(VARIANT* out) override { return out->vt = VT_EMPTY, S_FALSE; }
  HRESULT __stdcall get_accDefaultAction(VARIANT v, BSTR* out) override {
    *out = Self(v) ? nullptr : SysAllocString(L"Press");
    return *out ? S_OK : S_FALSE;
  }
  HRESULT __stdcall accSelect(long, VARIANT) override { return E_NOTIMPL; }
  HRESULT __stdcall accLocation(long* x, long* y, long* w, long* h, VARIANT v) override {
    RECT win;
    GetWindowRect(g.hwnd, &win);
    Item it;
    D2D1_RECT_F r{0, 0, W, H};
    if (!Self(v)) {
      if (!Get(v.lVal, it)) return E_INVALIDARG;
      r = it.r;
    }
    *x = win.left + Room() + std::lround(r.left * g.scale);
    *y = win.top + Room() + std::lround(r.top * g.scale);
    *w = std::lround((r.right - r.left) * g.scale);
    *h = std::lround((r.bottom - r.top) * g.scale);
    return S_OK;
  }
  // UI Automation walks the children this way; hidden pages and closed popups are skipped.
  HRESULT __stdcall accNavigate(long dir, VARIANT from, VARIANT* out) override {
    out->vt = VT_EMPTY;
    const LONG n = Count();
    LONG c, step;
    if (Self(from) && dir == NAVDIR_FIRSTCHILD) c = 1, step = 1;
    else if (Self(from) && dir == NAVDIR_LASTCHILD) c = n, step = -1;
    else if (!Self(from) && (dir == NAVDIR_NEXT || dir == NAVDIR_DOWN || dir == NAVDIR_RIGHT)) c = from.lVal + 1, step = 1;
    else if (!Self(from) && (dir == NAVDIR_PREVIOUS || dir == NAVDIR_UP || dir == NAVDIR_LEFT)) c = from.lVal - 1, step = -1;
    else return E_NOTIMPL;
    Item it;
    for (; c >= 1 && c <= n; c += step)
      if (Get(c, it) && it.visible) return out->vt = VT_I4, out->lVal = c, S_OK;
    return S_FALSE;
  }
  HRESULT __stdcall accHitTest(long x, long y, VARIANT* out) override {
    RECT win;
    GetWindowRect(g.hwnd, &win);
    const float px = (x - win.left - Room()) / g.scale, py = (y - win.top - Room()) / g.scale;
    out->vt = VT_I4;
    out->lVal = CHILDID_SELF;
    Item it;
    for (LONG c = Count(); c >= 1; --c)
      if (Get(c, it) && it.visible && In(it.r, px, py)) return out->lVal = c, S_OK;
    return S_OK;
  }
  HRESULT __stdcall accDoDefaultAction(VARIANT v) override {
    Item it;
    if (Self(v) || !Get(v.lVal, it) || !it.visible) return E_INVALIDARG;
    const size_t i = size_t(v.lVal - 1);
    if (i < g.hots.size()) {
      auto act = g.hots[i].act;
      act();
    } else if (i - g.hots.size() < g.rows.size()) {
      OpenRow(i - g.hots.size());
    } else {
      RunResult(i - g.hots.size() - g.rows.size());
    }
    return S_OK;
  }
  HRESULT __stdcall put_accName(VARIANT, BSTR) override { return E_NOTIMPL; }
  HRESULT __stdcall put_accValue(VARIANT, BSTR) override { return E_NOTIMPL; }
};

// ---- the Win key and the Start button, through NeonHook.dll

// From NeonHook.dll. wParam bit 1: the menu was open when the Start button was pressed. That press took focus and closed
// it, so the click must not open it again.
static void Toggle(HMONITOR mon, WPARAM how) {
  const bool open = g.shown;
  if (open || (how & 2)) Hide(true);
  else Show(mon);
  LOG(L"toggle %llu from the hook, menu was %s", static_cast<unsigned long long>(how), open ? L"open" : L"closed");  // after: the disk never delays the menu
}

static void DropInjection() {
  if (g.inject) UnhookWindowsHookEx(g.inject);
  if (g.dll) FreeLibrary(g.dll);
  g.inject = nullptr, g.dll = nullptr;
}
static void Inject() {  // loads NeonHook.dll into explorer's taskbar thread
  HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
  DWORD pid = 0;
  const DWORD thread = tray ? GetWindowThreadProcessId(tray, &pid) : 0;
  wchar_t path[MAX_PATH];
  DWORD size = MAX_PATH;
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  const bool explorer = process && QueryFullProcessImageNameW(process, 0, path, &size) && !_wcsicmp(wcsrchr(path, L'\\') + 1, L"explorer.exe");
  if (process) CloseHandle(process);
  if (!explorer || g.inject) return LOG(L"inject: %s", g.inject ? L"already injecting" : L"the taskbar is not explorer's");  // another shell, or already injecting
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  wcscpy_s(wcsrchr(path, L'\\') + 1, MAX_PATH - (wcsrchr(path, L'\\') + 1 - path), L"NeonHook.dll");
  // Mapped only to hand its hook procedure to Windows; the DLL runs in explorer, never here.
  g.dll = LoadLibraryExW(path, nullptr, DONT_RESOLVE_DLL_REFERENCES);
  auto proc = g.dll ? reinterpret_cast<HOOKPROC>(GetProcAddress(g.dll, "HookInject")) : nullptr;
  g.inject = proc ? SetWindowsHookExW(WH_GETMESSAGE, proc, g.dll, thread) : nullptr;
  LOG(L"inject %s into explorer (pid %lu, thread %lu): dll %p, hook %p, error %lu", path, pid, thread, g.dll, g.inject, g.inject ? 0 : GetLastError());
  if (g.inject) PostMessageW(tray, WM_NULL, 0, 0);  // the hook runs on the next message
  else if (g.dll) FreeLibrary(g.dll), g.dll = nullptr;
}

// The DLL pins itself in explorer, then posts WM_CLEAR to this window so the injection hook can go.
static LRESULT CALLBACK HookWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_CLEAR && g.inject) {
    LOG(L"the hook is in explorer; injection hook removed");
    DropInjection();
    return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

static void Hook() {
  if (!g.hookWnd) {
    WNDCLASSW hc{};
    hc.lpfnWndProc = HookWndProc;
    hc.hInstance = GetModuleHandleW(nullptr);
    hc.lpszClassName = L"NeonStart.HookWindow";  // the name the DLL looks for
    RegisterClassW(&hc);  // fails harmlessly when already registered
    g.hookWnd = CreateWindowExW(WS_EX_TOOLWINDOW, hc.lpszClassName, nullptr, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, hc.hInstance, nullptr);
    ChangeWindowMessageFilterEx(g.hookWnd, WM_CLEAR, MSGFLT_ALLOW, nullptr);
  }
  Inject();
}

// Enabled on: block the stock Start and search hosts (one admin prompt) and hook explorer.
// Enabled off: unblock them and unhook; Windows starts its own menu again on the next Win key press.
static void SetEnabled(bool on) {
  LOG(L"Enabled %s", on ? L"on" : L"off");
  if (!RunElevated(on ? L"-stock off" : L"-stock on")) {
    MessageBoxW(nullptr, on ? L"NeonStart needs administrator rights to turn off the Windows Start menu and search hosts."
                            : L"NeonStart needs administrator rights to turn the Windows Start menu and search hosts back on.",
                L"NeonStart", MB_ICONWARNING);
    return;
  }
  g.set.enabled = on;
  SaveSettings(g.set);
  if (!on && g.child) return Unhook(), void(DestroyWindow(g.hwnd));  // off under Neond: nothing left to do here
  if (on) {
    UnregisterHotKey(g.hwnd, 1);
    Hook();
  } else {
    Unhook();
    RegisterHotKey(g.hwnd, 1, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'Z');
    if (!StockMenuPresent())
      MessageBoxW(nullptr, L"Windows' own Start menu files are missing on this PC, so the Start button does nothing until NeonStart is enabled again.",
                  L"NeonStart", MB_ICONINFORMATION);
  }
}

static void Tray(DWORD op) {
  if (g.child) return;  // Neond's tray icon stands in for this one
  NOTIFYICONDATAW n{sizeof n};
  n.hWnd = g.hwnd;
  n.uID = 1;
  n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
  n.uCallbackMessage = WM_APP_TRAY;
  n.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
  wcscpy_s(n.szTip, L"NeonStart");
  Shell_NotifyIconW(op, &n);
  n.uVersion = NOTIFYICON_VERSION_4;
  if (op == NIM_ADD) Shell_NotifyIconW(NIM_SETVERSION, &n);
}

static void TrayMenu() {
  HMENU m = CreatePopupMenu();
  AppendMenuW(m, MF_STRING | (g.set.enabled ? MF_CHECKED : 0), 1, L"Enabled");
  AppendMenuW(m, MF_STRING, 2, L"Settings");
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING, 3, L"Exit");
  POINT p;
  GetCursorPos(&p);
  SetForegroundWindow(g.hwnd);  // lets the menu close when the user clicks elsewhere
  const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, p.x, p.y, 0, g.hwnd, nullptr);
  DestroyMenu(m);
  if (cmd == 1) SetEnabled(!g.set.enabled);
  if (cmd == 2) Show(), ShowPage(Prefs);
  if (cmd == 3) DestroyWindow(g.hwnd);  // while Enabled, the DLL starts NeonStart again on the next Win key press
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  static const UINT toggleMsg = RegisterWindowMessageW(L"NeonStart.Toggle"), taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated"),
                    commandMsg = RegisterWindowMessageW(L"NeonStart.Command");
  if (msg == toggleMsg) {
    // A click names its taskbar. The Win key always names the main one, so it opens on the cursor's monitor, like Windows.
    return Toggle((wp & 1) ? nullptr : MonitorFromWindow(HWND(lp), MONITOR_DEFAULTTOPRIMARY), wp), 1;
  }
  if (msg == commandMsg) {  // from Neond: 1 turn off (and exit, under Neond), 2 open the settings page
    if (wp == 1 && g.set.enabled) SetEnabled(false);
    else if (wp == 2) Show(), ShowPage(Prefs);
    return 1;
  }
  if (msg == taskbarCreated) {  // explorer restarted: the tray icon and explorer's copy of the DLL are gone
    LOG(L"explorer restarted");
    Tray(NIM_ADD);
    WatchApps();
    DropInjection();  // explorer may have died before the DLL answered
    if (g.set.enabled) Inject();
    return 0;
  }
  if (msg == WM_APP_TRAY) {
    const UINT event = LOWORD(lp);
    if (event == WM_CONTEXTMENU) TrayMenu();
    else if (event == NIN_SELECT || event == NIN_KEYSELECT) g.shown ? Hide(true) : Show();
    return 0;
  }
  const float x = (GET_X_LPARAM(lp) - Room()) / g.scale, y = (GET_Y_LPARAM(lp) - Room()) / g.scale;  // panel DIPs
  switch (msg) {
    case WM_TIMER:
      if (wp == 7) KillTimer(hwnd, 7), StartLoad();  // reloads apps and recent files, then rebuilds; no polling
      if (wp == 8 && (KillTimer(hwnd, 8), !g.shown && !g.closing)) {
        if (Collapse(g.tree) | g.built[All] | g.built[Find] | g.built[Prefs]) g.page = Home, Build();  // only Home stays drawn while closed
        GfxTrim();
        HEAP_OPTIMIZE_RESOURCES_INFORMATION all{HEAP_OPTIMIZE_RESOURCES_CURRENT_VERSION, 0};  // every heap gives its unused pages back
        HeapSetInformation(nullptr, HeapOptimizeResources, &all, sizeof all);
        HeapCompact(GetProcessHeap(), 0);
        Trim();
      }
      if (wp == 14 && (KillTimer(hwnd, 14), !g.shown && !g.closing && g.dirty))
        g.page = Home, Build(), SetTimer(hwnd, 8, kTrimAfter, nullptr);
      if (wp == 15) {
        KillTimer(hwnd, 15);
        if (g.resThumb) {
          if (g.motion) Animate(g.resThumb, L"Opacity", std::nullopt, 0.f, 220ms, Ease(.4f, 0, .6f, 1));
          else g.resThumb.Opacity(0.f);
        }
      }
      if (wp == 13) KillTimer(hwnd, 13), CheckFocus();
      if (wp == 12 && g.shown) KillTimer(hwnd, 12);
      else if (wp == 12) PrivateMemory() > kIdleFloor + (2 << 20) ? Trim() : void(KillTimer(hwnd, 12));  // grew back while closed
      return 0;
    case WM_HOTKEY:
      g.shown ? Hide(true) : Show();
      return 0;
    case WM_ACTIVATE: {
      const bool inactive = LOWORD(wp) == WA_INACTIVE;
      const ULONGLONG elapsed = GetTickCount64() - g.openTime;
      if (!inactive) g.focused = true;
      // Suppress deactivation within 200ms of Show() to avoid the click-open race:
      // the mouse-up on the Start button can trigger a focus change that arrives after Show() runs.
      if (inactive && !g.picking && g.shown && elapsed > 200) {
        Hide();
      }
      return 0;
    }
    case WM_SYSCOMMAND:
      if ((wp & 0xfff0) == SC_CLOSE) return Hide(true), 0;  // Alt+F4 closes the menu; without this NeonStart exits
      if ((wp & 0xfff0) == SC_KEYMENU) return 0;            // Alt or F10 alone would swallow the next key
      break;
    case WM_SETCURSOR:
      if (LOWORD(lp) == HTCLIENT) {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(hwnd, &p);
        const bool text = !g.popup && In(TextBox(), (p.x - Room()) / g.scale, (p.y - Room()) / g.scale);
        SetCursor(LoadCursorW(nullptr, text ? IDC_IBEAM : IDC_ARROW));
        return TRUE;
      }
      break;
    case WM_MOUSEMOVE: {
      const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      if (p.x == g.mouse.x && p.y == g.mouse.y) return 0;  // Windows also sends this when nothing moved
      g.mouse = p;
      if (g.selecting) {
        SendMessageW(g.edit, EM_SETSEL, g.selAnchor, CharAt(x));
        UpdateSearchBar();
        return 0;
      }
      if (g.pressed && g.pressSlot >= 0) {
        Drag(x, y);
        if (g.dragging) return 0;
      }
      TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, hwnd};
      TrackMouseEvent(&t);
      SetRing(false);
      OnMouse(x, y);
      return 0;
    }
    case WM_LBUTTONDOWN:
      SetFocus(g.edit);
      SetCapture(hwnd);
      if (!g.popup && In(TextBox(), x, y)) {
        DWORD a = 0, b = 0;
        SendMessageW(g.edit, EM_GETSEL, WPARAM(&a), LPARAM(&b));
        const size_t at = CharAt(x);
        if (GetKeyState(VK_SHIFT) >= 0) g.selAnchor = at;
        else if (g.selAnchor != a && g.selAnchor != b) g.selAnchor = a;
        g.selecting = true;
        SendMessageW(g.edit, EM_SETSEL, g.selAnchor, at);
        UpdateSearchBar();
        return 0;
      }
      OnMouse(x, y);
      g.pressed = true;
      g.press = {x, y};
      g.pressSlot = !g.popup && g.hot >= 0 ? g.hots[g.hot].slot : -1;
      Squeeze(true);
      return 0;
    case WM_LBUTTONDBLCLK:
      if (In(TextBox(), x, y)) {
        SendMessageW(g.edit, EM_SETSEL, 0, -1);
        UpdateSearchBar();
      }
      return 0;
    case WM_LBUTTONUP: {
      const bool selecting = g.selecting, pressed = g.pressed;
      g.selecting = g.pressed = false;
      Squeeze(false);
      if (g.dragging) EndDrag(true);  // before releasing capture, which would cancel the drag
      else if (pressed) Click(x, y);
      else if (selecting) UpdateSearchBar();
      if (GetCapture() == hwnd) ReleaseCapture();
      return 0;
    }
    case WM_CAPTURECHANGED:
      Squeeze(false);
      if (HWND(lp) != hwnd && g.dragging) {  // another window took the mouse mid-drag
        g.pressed = false;
        EndDrag(false);
      }
      g.selecting = false;
      return 0;
    case WM_RBUTTONUP:
      RightClick(x, y);
      return 0;
    case WM_COMMAND:
      if (HWND(lp) == g.edit && HIWORD(wp) == EN_CHANGE) OnQuery();
      return 0;
    case WM_APP_FILES: {
      std::unique_ptr<std::vector<Result>> files(reinterpret_cast<std::vector<Result>*>(lp));
      if (wp == g.gen) {
        const bool same = std::ranges::equal(g.files, *files, [](Result const& a, Result const& b) { return a.target == b.target; });
        if (!same) {  // an identical answer repaints nothing, so the list does not blink
          g.files = std::move(*files);
          UpdateResults();
        }
      }
      return 0;
    }
    case WM_MOUSELEAVE:
      if (!g.pressed && !g.selecting) SetHover(-1, -1);
      return 0;
    case WM_MOUSEWHEEL:
      Scroll(-GET_WHEEL_DELTA_WPARAM(wp) / 120.f * 120);  // 3 rows per notch
      return 0;
    case WM_KEYDOWN:
      if (OnKey(UINT(wp))) UpdateSearchBar();
      return 0;
    case WM_GETOBJECT:
      if (LONG(lp) == OBJID_CLIENT) {
        auto* access = new Access;
        const LRESULT r = LresultFromObject(IID_IAccessible, wp, access);
        access->Release();
        return r;
      }
      break;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
      Reposition();
      return 0;  // while closed, nothing: Show() sizes the window for its monitor
    case WM_SYSCOLORCHANGE:
    case WM_SETTINGCHANGE: {  // sent often; redraws only when the contrast theme, colors or transparency changed
      if (lp && !wcscmp(LPCWSTR(lp), L"Environment")) std::thread(LoadCommands).detach();  // PATH may have changed
      if (wp == SPI_SETWORKAREA) Reposition();  // the taskbar moves after WM_DISPLAYCHANGE
      const bool wasHc = g.hc;
      g.hc = HighContrast();
      const bool glass = WantGlass();
      const Theme t = MakeTheme(g.set);
      if (g.hc == wasHc && glass == g.glass && t == g.t) return 0;
      g.glass = glass, g.t = t, g.dirty = true;
      if (!g.shown) SetTimer(hwnd, 14, 500, nullptr);  // rebuilt while closed, so the next open stays warm
      return 0;
    }
    case WM_APP_LOADED: {
      std::unique_ptr<Loaded> loaded(reinterpret_cast<Loaded*>(lp));
      if (wp == 1) return StartLoad(), 0;  // Recent was turned on: load it
      g.loading = false;
      if (std::exchange(g.again, false)) PostMessageW(hwnd, WM_APP_LOADED, 1, 0);
      if (!loaded) return 0;
      g.loadedAt = GetTickCount64();
      if (loaded->full) g.listedAt = g.loadedAt;
      // Busy with a drag, popup, rename or search: keep the lists the rows point into; the reload after closing brings the news.
      const bool searching = g.shown && !g.query.empty() && !g.apps.empty();  // no apps yet: the first load must land
      if (!g.showOnLoad && (g.dragging || g.popup || g.renaming >= 0 || searching)) return g.dirty = true, g.stale |= loaded->full, 0;
      auto same = [](std::vector<Entry> const& a, std::vector<Entry> const& b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](Entry const& x, Entry const& y) { return x.name == y.name && x.target == y.target && x.when == y.when; });
      };
      std::function<bool(std::vector<Node> const&, std::vector<Node> const&)> sameTree = [&](auto const& a, auto const& b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](Node const& x, Node const& y) {
          return x.e.name == y.e.name && x.e.target == y.e.target && sameTree(x.kids, y.kids);
        });
      };
      // Run counts change with every program started; only the most used list shows them.
      const bool sameUse = !g.set.mostUsed || std::equal(g.usage.begin(), g.usage.end(), loaded->usage.begin(), loaded->usage.end(),
                                      [](Usage const& x, Usage const& y) { return x.id == y.id && x.count == y.count; });
      const bool changed = g.dirty || !same(g.apps, loaded->apps) || !same(g.recent, loaded->recent) || !sameTree(g.tree, loaded->tree) || !sameUse;
      g.usage = std::move(loaded->usage);  // kept fresh for when the most used list is turned on
      if (!changed && !g.showOnLoad) {  // All apps rows point into the current lists
        for (size_t i = 0; i < g.apps.size(); ++i) g.apps[i].use = loaded->apps[i].use;
        if (!g.shown) loaded->full ? SetTimer(hwnd, 8, kTrimAfter, nullptr) : SetTimer(hwnd, 12, 60 * 1000, nullptr);  // the reload touched pages all the same
        return 0;
      }
      g.apps = std::move(loaded->apps);
      g.recent = std::move(loaded->recent);
      g.tree = std::move(loaded->tree);
      g.tasks = std::move(loaded->tasks);
      if (!g.set.hasPins) FirstRunPins();
      if (g.showOnLoad) {
        g.showOnLoad = false;
        Build();
        Show();
        return 0;
      }
      if (changed) Build();  // while hidden, so the next open is warm; skipped when nothing changed
      if (!g.shown) SetTimer(hwnd, 8, kTrimAfter, nullptr);  // the reload and rebuild touched new pages
      return 0;
    }
    case WM_APP_APPS:
      if (const HANDLE lock = SHChangeNotification_Lock(HANDLE(wp), DWORD(lp), nullptr, nullptr)) SHChangeNotification_Unlock(lock);  // frees the notice
      // Installers cause several: one load 3 s after the first. While open, closing the menu starts it.
      if (!std::exchange(g.stale, true) && !g.shown && !g.closing) SetTimer(hwnd, 7, 3000, nullptr);
      return 0;
    case WM_APP_REBUILD:
      g.dirty = true;
      if (g.shown) Build();
      return 0;
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_ENDSESSION:
      if (wp && std::exchange(g.saveUsed, false)) SaveState(g.set);
      return 0;
    case WM_DESTROY:
      if (std::exchange(g.saveUsed, false)) SaveState(g.set);
      Tray(NIM_DELETE);
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

// Crashes end up in the log: the exception and the module offset where it happened (match it against NeonStart.pdb).
static LONG WINAPI Crashed(EXCEPTION_POINTERS* e) {
  void* at = e->ExceptionRecord->ExceptionAddress;
  HMODULE m = nullptr;
  wchar_t name[MAX_PATH] = L"?";
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(at), &m))
    GetModuleFileNameW(m, name, MAX_PATH);
  LOG(L"crash: exception 0x%08lX at %s+0x%llX", e->ExceptionRecord->ExceptionCode, name,
      static_cast<unsigned long long>(static_cast<char*>(at) - reinterpret_cast<char*>(m)));
  return EXCEPTION_CONTINUE_SEARCH;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int) {
  NeonSetAppId();  // one Task Manager group with Neond
  SetUnhandledExceptionFilter(Crashed);
  std::set_terminate([] {
    try {
      throw;
    } catch (winrt::hresult_error const& e) {
      LOG(L"crash: unhandled error 0x%08X %s", static_cast<unsigned>(e.code()), e.message().c_str());
    } catch (std::exception const& e) {
      LOG(L"crash: unhandled exception %hs", e.what());
    } catch (...) {
      LOG(L"crash: unhandled exception");
    }
    std::abort();
  });
  {
    wchar_t build[16] = L"?", exe[MAX_PATH] = L"?";
    DWORD size = sizeof build, ubr = 0, ubrSize = sizeof ubr;
    constexpr wchar_t kNt[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    RegGetValueW(HKEY_LOCAL_MACHINE, kNt, L"CurrentBuild", RRF_RT_REG_SZ, nullptr, build, &size);
    RegGetValueW(HKEY_LOCAL_MACHINE, kNt, L"UBR", RRF_RT_REG_DWORD, nullptr, &ubr, &ubrSize);
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    LOG(L"NeonStart %s on Windows build %s.%lu: %s %s", NEONSTART_VERSION, build, ubr, exe, cmd);
  }
  if (wcsstr(cmd, L"-selftest")) return SelfCheck();
  if (wcsstr(cmd, L"-stock off")) return Stock(false);  // run elevated by SetEnabled
  if (wcsstr(cmd, L"-stock defer")) return Stock(false, false);  // run by setup
  if (wcsstr(cmd, L"-stock on")) return Stock(true);
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  // Instant open: Windows slows windowless background processes (EcoQoS). The menu must answer the Win key at full speed.
  // While closed the working set sits at a fixed floor that keeps the open path in RAM; see Trim().
  PROCESS_POWER_THROTTLING_STATE eco{PROCESS_POWER_THROTTLING_CURRENT_VERSION,
                                     PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION, 0};
  SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &eco, sizeof eco);
  SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
  const bool quit = wcsstr(cmd, L"-quit") != nullptr, hooked = wcsstr(cmd, L"-hooked") != nullptr;
  g.child = wcsstr(cmd, L"-child") != nullptr;
  g.showOnLoad = wcsstr(cmd, L"-show") != nullptr;
  CreateMutexW(nullptr, FALSE, L"NeonStart.Instance");
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    LOG(L"already running: %s", FindWindowW(L"NeonStart.Menu", nullptr) ? L"passed the command on, exiting" : L"no menu window yet, exiting");
    if (HWND other = FindWindowW(L"NeonStart.Menu", nullptr); other && quit) PostMessageW(other, WM_CLOSE, 0, 0);
    else if (other && wcsstr(cmd, L"-toggle")) PostMessageW(other, WM_APP_TRAY, 0, NIN_SELECT);  // opens or closes, like the tray icon
    return 0;
  }
  if (quit) return 0;
  try {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    DispatcherQueueOptions opts{sizeof opts, DQTYPE_THREAD_CURRENT, DQTAT_COM_STA};
    winrt::Windows::System::DispatcherQueueController queue{nullptr};
    winrt::check_hresult(CreateDispatcherQueueController(
        opts, reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(winrt::put_abi(queue))));
    g.comp = wuc::Compositor();
    g.set = LoadSettings();
    SetSearchOptions(g.set);
    g.t = MakeTheme(g.set);

    WNDCLASSW wc{};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"NeonStart.Menu";
    RegisterClassW(&wc);
    g.hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"Start", WS_POPUP, 0, 0,
                             1, 1, nullptr, nullptr, inst, nullptr);
    BOOL on = TRUE;
    DwmSetWindowAttribute(g.hwnd, 17 /* DWMWA_USE_HOSTBACKDROPBRUSH */, &on, sizeof on);
    DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_DONOTROUND;
    DwmSetWindowAttribute(g.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof corners);
    COLORREF none = DWMWA_COLOR_NONE;
    DwmSetWindowAttribute(g.hwnd, DWMWA_BORDER_COLOR, &none, sizeof none);
    winrt::check_hresult(g.comp.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>()->CreateDesktopWindowTarget(
        g.hwnd, TRUE, reinterpret_cast<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget**>(winrt::put_abi(g.target))));
    GfxInit(g.comp, [] { PostMessageW(g.hwnd, WM_APP_REBUILD, 0, 0); });
    g.edit = CreateWindowExW(0, L"EDIT", nullptr, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, g.hwnd, nullptr, inst, nullptr);
    SendMessageW(g.edit, EM_LIMITTEXT, 200, 0);
    g.editProc = WNDPROC(SetWindowLongPtrW(g.edit, GWLP_WNDPROC, LONG_PTR(EditProc)));

    g.user = UserName();
    g.avatar = UserPicture();
    // Icons load once, at the size of the most zoomed monitor, and scale down elsewhere.
    float maxScale = 1;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM p) {
          UINT dx = 96, dy;
          GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy);
          auto& best = *reinterpret_cast<float*>(p);
          best = std::max(best, dx / 96.f);
          return TRUE;
        }, LPARAM(&maxScale));
    // Pinned icons are the largest drawn: 36 DIPs, sharp up to 125%, a little soft with Menu size 125% on top. Above 48 px the shell keeps its 256 px icon list in this process: 23 MB for 134 apps.
    g.iconPx = 30 * 1.25f * maxScale <= 48 ? 48 : int(std::ceil(48 * maxScale));
    g.scale = ScaleFor(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
    Build();
    WatchApps();
    StartLoad();
    const UINT toggleMsg = RegisterWindowMessageW(L"NeonStart.Toggle");
    ChangeWindowMessageFilterEx(g.hwnd, toggleMsg, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(g.hwnd, RegisterWindowMessageW(L"NeonStart.Command"), MSGFLT_ALLOW, nullptr);  // Neond runs unelevated
    Tray(NIM_ADD);
    LOG(L"menu ready; Enabled %d, stock blocked %d, %s", g.set.enabled, StockBlocked(), hooked ? L"hook already in explorer" : g.set.enabled ? L"hooking now" : L"not hooking");
    if (wcsstr(cmd, L"-enable") && !g.set.enabled) SetEnabled(true);
    else if (wcsstr(cmd, L"-disable")) {  // from Neond while NeonStart was not running
      if (g.set.enabled) SetEnabled(false);
      if (g.child) ExitProcess(0);  // shortcut: standalone -disable keeps running with the tray icon, like the Enabled toggle
    } else if (g.set.enabled) {
      if (!StockBlocked()) RunElevated(L"-stock off");  // the installer's admin prompt was refused, or the block was removed
      if (!hooked) Hook();  // -hooked: the DLL is already in explorer
    }
    if (g.child && !g.set.enabled) ExitProcess(0);  // under Neond NeonStart runs only while on; the admin prompt was refused
    if (!g.set.enabled) RegisterHotKey(g.hwnd, 1, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'Z');

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    // Exit now: static Composition objects outliving the dispatcher queue could hang teardown, and settings are already saved.
    ExitProcess(0);
  } catch (winrt::hresult_error const& e) {
    LOG(L"start failed: 0x%08X %s", static_cast<unsigned>(e.code()), e.message().c_str());
    MessageBoxW(nullptr, e.message().c_str(), L"NeonStart", MB_ICONERROR);
    return 1;
  }
  return 0;
}

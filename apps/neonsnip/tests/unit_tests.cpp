// Unit tests for src/common and src/core: INI read/write, settings validation, hotkey
// strings, file name patterns, crop, encode, unique file names.
// Plain asserts, no framework. Exit code = number of failures.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <initializer_list>
#include "common/hotkey_spec.h"
#include "ini.h"
#include "common/settings.h"
#include "core/capture.h"
#include "core/export.h"
#include "core/filename.h"
#include "tools/canvas.h"
#include "tools/doc.h"
#include "tools/effect.h"
#include "tools/render.h"
#include <wincodec.h>

static int g_failures, g_checks;

#define CHECK(cond) do { g_checks++; if (!(cond)) { g_failures++; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static bool Get(const IniDoc* d, const wchar_t* s, const wchar_t* k, const wchar_t* want)
{
    wchar_t v[256];
    return IniGet(d, s, k, v, 256) && wcscmp(v, want) == 0;
}

static void TestIniRead()
{
    IniDoc d;
    IniInit(&d);
    IniLoadText(&d,
        L"; top comment\r\n"
        L"[General]\r\n"
        L"  Enabled = true   ; inline comment\r\n"
        L"name=Segoe UI\r\n"
        L"palette=#FF0000,#00FF00\r\n"
        L"semi=a;b\r\n"
        L"empty=\r\n"
        L"emptyc=   ; only a comment\r\n"
        L"# hash comment\r\n"
        L"enabled=false\r\n"
        L"[other]\r\n"
        L"enabled=other\r\n");
    CHECK(Get(&d, L"general", L"enabled", L"true"));   // case-insensitive, first wins
    CHECK(Get(&d, L"GENERAL", L"NAME", L"Segoe UI"));
    CHECK(Get(&d, L"general", L"palette", L"#FF0000,#00FF00"));
    CHECK(Get(&d, L"general", L"semi", L"a;b"));        // ; without space is part of the value
    CHECK(Get(&d, L"general", L"empty", L""));
    CHECK(Get(&d, L"general", L"emptyc", L""));
    CHECK(Get(&d, L"other", L"enabled", L"other"));
    wchar_t v[8];
    CHECK(!IniGet(&d, L"general", L"missing", v, 8));
    CHECK(!IniGet(&d, L"nosection", L"enabled", v, 8));
    IniFree(&d);
}

static void TestIniUtf8()
{
    IniDoc d;
    IniInit(&d);
    const char bom[] = "\xEF\xBB\xBF[a]\nk=v\xC3\xA9\n";
    CHECK(IniLoadUtf8(&d, bom, (int)strlen(bom)));
    CHECK(d.bom);
    CHECK(Get(&d, L"a", L"k", L"vé"));
    const char bad[] = "[a]\nk=\xFF\xFE\n";
    CHECK(!IniLoadUtf8(&d, bad, (int)strlen(bad)));
    CHECK(IniLoadUtf8(&d, "", 0));
    CHECK(d.len == 0);
    IniFree(&d);
}

static void TestIniWrite()
{
    IniDoc d;
    IniInit(&d);
    const wchar_t* original =
        L"; keep me\r\n"
        L"[general]\r\n"
        L"enabled=true      ; flag\r\n"
        L"unknown_key=42\r\n"
        L"\r\n"
        L"; comment for next section\r\n"
        L"[toolkit_extra]\r\n"
        L"x=1\r\n";
    IniLoadText(&d, original);

    CHECK(IniSet(&d, L"general", L"enabled", L"false"));
    CHECK(wcscmp(d.text,
        L"; keep me\r\n"
        L"[general]\r\n"
        L"enabled=false      ; flag\r\n"
        L"unknown_key=42\r\n"
        L"\r\n"
        L"; comment for next section\r\n"
        L"[toolkit_extra]\r\n"
        L"x=1\r\n") == 0);

    CHECK(IniSet(&d, L"general", L"start_with_windows", L"false"));   // new key goes after the last key
    CHECK(wcsstr(d.text, L"unknown_key=42\r\nstart_with_windows=false\r\n\r\n; comment for next section") != nullptr);

    CHECK(IniSet(&d, L"hotkey", L"capture", L"Win+Shift+S"));        // new section at the end
    CHECK(wcsstr(d.text, L"x=1\r\n\r\n[hotkey]\r\ncapture=Win+Shift+S\r\n") != nullptr);
    CHECK(Get(&d, L"hotkey", L"capture", L"Win+Shift+S"));
    CHECK(Get(&d, L"toolkit_extra", L"x", L"1"));

    CHECK(!IniSet(&d, L"general", L"enabled", L"a\r\nb"));          // line break rejected
    CHECK(!IniSet(&d, L"general", L"enabled", L"a ;b"));            // would read back as a comment
    IniFree(&d);

    // Empty value right before a comment keeps the comment a comment.
    IniLoadText(&d, L"[a]\nk=   ; note\n");
    CHECK(IniSet(&d, L"a", L"k", L"x"));
    CHECK(Get(&d, L"a", L"k", L"x"));
    CHECK(wcscmp(d.text, L"[a]\nk=   x ; note\n") == 0);   // LF file stays LF
    IniFree(&d);

    // No trailing newline.
    IniLoadText(&d, L"[a]\nk=1");
    CHECK(IniSet(&d, L"a", L"j", L"2"));
    CHECK(wcscmp(d.text, L"[a]\nk=1\nj=2\n") == 0);
    IniFree(&d);

    // Empty document.
    CHECK(IniSet(&d, L"general", L"enabled", L"false"));
    CHECK(wcscmp(d.text, L"[general]\r\nenabled=false\r\n") == 0);
    IniFree(&d);
}

static void TestIniFileRoundTrip()
{
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    wsprintfW(path, L"%sneonsnip_unit_%lu.ini", dir, GetCurrentProcessId());
    IniDoc d;
    IniInit(&d);
    CHECK(IniLoadFile(&d, path) == INI_MISSING);
    const char content[] = "\xEF\xBB\xBF; c\r\n[general]\r\nenabled=true\r\n";
    IniLoadUtf8(&d, content, (int)strlen(content));
    CHECK(IniSet(&d, L"general", L"enabled", L"false"));
    CHECK(IniSaveFile(&d, path));
    IniFree(&d);
    CHECK(IniLoadFile(&d, path) == INI_OK);
    CHECK(d.bom);
    CHECK(wcscmp(d.text, L"; c\r\n[general]\r\nenabled=false\r\n") == 0);
    IniFree(&d);
    DeleteFileW(path);
}

static void TestSettingsDefaultFile()
{
    // res/settings.default.ini must parse with zero invalid values and equal SettingsDefaults.
    wchar_t path[MAX_PATH];
    wsprintfW(path, L"%s/res/settings.default.ini", NEONSNIP_SOURCE_DIR);
    IniDoc d;
    IniInit(&d);
    CHECK(IniLoadFile(&d, path) == INI_OK);
    Settings a, b;
    SettingsDefaults(&a);
    SettingsDefaults(&b);
    SettingsReport rep;
    SettingsLoad(&b, &d, &rep);
    CHECK(rep.invalidCount == 0);
    if (rep.invalidCount) wprintf(L"  first invalid: %s\n", rep.firstInvalid);
    CHECK(memcmp(&a, &b, sizeof(Settings)) == 0);

    // Every documented key is present in the default file.
    static const wchar_t* const kKeys[][2] = {
        { L"meta", L"schema_version" }, { L"general", L"enabled" }, { L"general", L"start_with_windows" },
        { L"general", L"log_level" }, { L"hotkey", L"capture" }, { L"hotkey", L"takeover_windows_handler" },
        { L"capture", L"default_mode" }, { L"capture", L"remember_last_mode" },
        { L"capture", L"fullscreen_default_target" }, { L"capture", L"dim_opacity" },
        { L"capture", L"show_dimensions" }, { L"capture", L"include_cursor" },
        { L"annotation", L"default_tool" }, { L"annotation", L"palette" }, { L"annotation", L"default_color_index" },
        { L"annotation", L"widths" }, { L"annotation", L"default_width_index" }, { L"annotation", L"rectangle_filled" },
        { L"annotation", L"font" }, { L"annotation", L"font_size" }, { L"annotation", L"blur_mode" },
        { L"annotation", L"blur_strength" }, { L"after_capture", L"on_confirm" },
        { L"after_capture", L"close_after_copy" }, { L"after_capture", L"close_after_save" },
        { L"after_capture", L"show_toast" }, { L"after_capture", L"toast_duration_ms" },
        { L"after_capture", L"play_sound" }, { L"after_capture", L"open_folder_after_save" },
        { L"saving", L"auto_save" }, { L"saving", L"folder" }, { L"saving", L"subfolder_by_date" },
        { L"saving", L"format" }, { L"saving", L"jpeg_quality" }, { L"saving", L"filename_pattern" },
        { L"saving", L"on_conflict" }, { L"saving", L"save_as_remember_last_folder" },
        { L"saving", L"filename_prefix" },
        { L"clipboard", L"formats" }, { L"ui", L"theme" }, { L"ui", L"bar_style" }, { L"ui", L"toolbar_position" },
    };
    for (auto& k : kKeys) {
        wchar_t v[256];
        bool found = IniGet(&d, k[0], k[1], v, 256);
        CHECK(found);
        if (!found) wprintf(L"  missing [%s] %s\n", k[0], k[1]);
    }
    IniFree(&d);
}

static void TestSettingsEmpty()
{
    IniDoc d;
    IniInit(&d);
    Settings a, b;
    SettingsDefaults(&a);
    SettingsDefaults(&b);
    SettingsReport rep;
    SettingsLoad(&b, &d, &rep);
    CHECK(rep.invalidCount == 0);
    CHECK(memcmp(&a, &b, sizeof(Settings)) == 0);
}

static void TestSettingsInvalid()
{
    IniDoc d;
    IniInit(&d);
    IniLoadText(&d,
        L"[general]\nenabled=maybe\nlog_level=debug\n"
        L"[capture]\ndim_opacity=7\ndefault_mode=WINDOW\n"
        L"[annotation]\npalette=#000000,#ffffff\ndefault_color_index=4\nwidths=1,2\nfont_size=24x\n"
        L"[after_capture]\non_confirm=none\n"
        L"[saving]\nfilename_pattern=a/b\nformat=jpg\n"
        L"[clipboard]\nformats=dib\n"
        L"[hotkey]\ncapture=Shift+S\n");
    Settings s;
    SettingsDefaults(&s);
    SettingsReport rep;
    SettingsLoad(&s, &d, &rep);
    CHECK(s.enabled == true);                 // invalid -> default
    CHECK(s.logLevel == LOG_DEBUG);
    CHECK(s.dimOpacity == 0.5f);
    CHECK(s.defaultMode == MODE_WINDOW);      // enum names are case-insensitive
    CHECK(s.paletteCount == 2 && s.palette[1] == 0xFFFFFF);
    CHECK(s.defaultColorIndex == 0);          // 4 is out of range for 2 colors
    CHECK(s.widths[0] == 2 && s.widths[2] == 8);
    CHECK(s.fontSize == 24);
    CHECK(s.onConfirm == 0);
    CHECK(wcscmp(s.filenamePattern, L"NeonSnip_{yyyy}-{MM}-{dd}_{HH}-{mm}-{ss}") == 0);
    CHECK(s.format == FORMAT_JPG);
    CHECK(s.clipboardFormats == CLIP_DIB);
    CHECK(s.hotkey.mods == (MOD_WIN | MOD_SHIFT) && s.hotkey.vk == 'S');
    // enabled, dim_opacity, default_color_index, widths, font_size, filename_pattern, capture
    CHECK(rep.invalidCount == 7);
    CHECK(wcscmp(rep.firstInvalid, L"[general] enabled") == 0);
    IniFree(&d);
}

static void TestHotkeys()
{
    HotkeySpec h;
    wchar_t t[64];
    CHECK(ParseHotkey(L"Win+Shift+S", &h) && h.mods == (MOD_WIN | MOD_SHIFT) && h.vk == 'S');
    CHECK(IsWindowsSnipHotkey(&h));
    CHECK(ParseHotkey(L" ctrl + alt + f12 ", &h) && h.mods == (MOD_CONTROL | MOD_ALT) && h.vk == VK_F12);
    CHECK(FormatHotkey(&h, t, 64) && wcscmp(t, L"Ctrl+Alt+F12") == 0);
    CHECK(ParseHotkey(L"PrintScreen", &h) && h.mods == 0 && h.vk == VK_SNAPSHOT);
    CHECK(ParseHotkey(L"shift+windows+s", &h) && FormatHotkey(&h, t, 64) && wcscmp(t, L"Win+Shift+S") == 0);
    CHECK(ParseHotkey(L"Alt+PrtSc", &h) && h.vk == VK_SNAPSHOT);
    CHECK(ParseHotkey(L"Ctrl+Shift+4", &h) && h.vk == '4');
    CHECK(!ParseHotkey(L"S", &h));           // bare letter breaks typing
    CHECK(!ParseHotkey(L"Shift+S", &h));     // so does Shift+letter
    CHECK(!ParseHotkey(L"Win+", &h));
    CHECK(!ParseHotkey(L"Win+Shift", &h));
    CHECK(!ParseHotkey(L"Win+Win+S", &h));
    CHECK(!ParseHotkey(L"Win+S+D", &h));
    CHECK(!ParseHotkey(L"Win+F25", &h));
    CHECK(!ParseHotkey(L"Foo+S", &h));
    CHECK(!ParseHotkey(L"", &h));
}

static void TestFilePattern()
{
    NameTokens t = {};
    t.time.wYear = 2026; t.time.wMonth = 3; t.time.wDay = 7;
    t.time.wHour = 9; t.time.wMinute = 5; t.time.wSecond = 4; t.time.wMilliseconds = 42;
    t.mode = L"region";
    t.monitor = 2;
    wchar_t out[128];
    CHECK(ExpandPattern(L"NeonSnip_{yyyy}-{MM}-{dd}_{HH}-{mm}-{ss}", &t, 1, out, 128));
    CHECK(wcscmp(out, L"NeonSnip_2026-03-07_09-05-04") == 0);
    CHECK(ExpandPattern(L"{ms}_{n}_{mode}_{monitor}", &t, 12, out, 128));
    CHECK(wcscmp(out, L"042_12_region_2") == 0);
    CHECK(ExpandPattern(L"a{unknown}b{c", &t, 1, out, 128));   // unknown and unclosed stay as typed
    CHECK(wcscmp(out, L"a{unknown}b{c") == 0);
    CHECK(ExpandPattern(L"", &t, 1, out, 128) && out[0] == 0);
    CHECK(!ExpandPattern(L"{yyyy}{yyyy}", &t, 1, out, 8));        // does not fit
    CHECK(ExpandPattern(L"{yyyy}", &t, 1, out, 5) && wcscmp(out, L"2026") == 0);
    CHECK(PatternHasCounter(L"shot_{n}") && !PatternHasCounter(L"shot_{N}") && !PatternHasCounter(L"{nn}"));
    wchar_t sub[8];
    DateSubfolder(&t.time, sub);
    CHECK(wcscmp(sub, L"2026-03") == 0);
}

// Two monitors side by side with different heights, like 1920x1080 next to a portrait
// 1080x1920: the crop across the gap below the shorter one must be black.
static void TestCrop()
{
    MonitorFrame f[2] = {};
    SetRect(&f[0].rc, 0, 0, 4, 2);
    SetRect(&f[1].rc, 4, -1, 6, 4);
    CHECK(ImageAlloc(&f[0].img, 4, 2) && ImageAlloc(&f[1].img, 2, 5));
    for (int y = 0; y < 2; y++) for (int x = 0; x < 4; x++) f[0].img.px[y * 4 + x] = 0x100 * (DWORD)x + (DWORD)y;
    for (int y = 0; y < 5; y++) for (int x = 0; x < 2; x++) f[1].img.px[y * 2 + x] = 0x10000 * (DWORD)(x + 1) + (DWORD)y;
    RECT r = { 2, 0, 6, 3 };   // 4x3: rows 0-1 cross both monitors, row 2 only the right one
    Image out;
    CHECK(FramesCrop(f, 2, r, &out));
    CHECK(out.w == 4 && out.h == 3);
    CHECK(out.px[0] == (0xFF000000u | 0x200));            // (2,0) from monitor 1
    CHECK(out.px[1 * 4 + 1] == (0xFF000000u | 0x301));    // (3,1)
    CHECK(out.px[0 * 4 + 2] == (0xFF000000u | 0x10001));  // (4,0) is row 1 of monitor 2
    CHECK(out.px[2 * 4 + 3] == (0xFF000000u | 0x20003));  // (5,2)
    CHECK(out.px[2 * 4 + 0] == 0xFF000000u);              // (2,2): no monitor, black
    CHECK(FramesBestMonitor(f, 2, r) == 2);               // 8 pixels on monitor 2, 4 on monitor 1
    RECT left = { 0, 0, 3, 2 };
    CHECK(FramesBestMonitor(f, 2, left) == 1);
    ImageFree(&out);
    FramesFree(f, 2);
}

static bool DecodeSize(const EncodedImage* e, UINT* w, UINT* h, DWORD* firstPixel)
{
    IWICImagingFactory* f = nullptr;
    IWICStream* st = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICFormatConverter* conv = nullptr;
    void* p = GlobalLock(e->mem);
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    if (SUCCEEDED(hr)) hr = f->CreateStream(&st);
    if (SUCCEEDED(hr)) hr = st->InitializeFromMemory((BYTE*)p, (DWORD)e->size);
    if (SUCCEEDED(hr)) hr = f->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnDemand, &dec);
    if (SUCCEEDED(hr)) hr = dec->GetFrame(0, &fr);
    if (SUCCEEDED(hr)) hr = fr->GetSize(w, h);
    if (SUCCEEDED(hr)) hr = f->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr)) hr = conv->Initialize(fr, GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    WICRect one = { 0, 0, 1, 1 };
    if (SUCCEEDED(hr)) hr = conv->CopyPixels(&one, 4, 4, (BYTE*)firstPixel);
    if (conv) conv->Release();
    if (fr) fr->Release();
    if (dec) dec->Release();
    if (st) st->Release();
    if (f) f->Release();
    GlobalUnlock(e->mem);
    return SUCCEEDED(hr);
}

static void TestEncodeAndSave()
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Image img;
    CHECK(ImageAlloc(&img, 33, 17));
    for (int i = 0; i < 33 * 17; i++) img.px[i] = 0xFF123456;
    const int formats[3] = { FORMAT_PNG, FORMAT_JPG, FORMAT_BMP };
    for (int k = 0; k < 3; k++) {
        EncodedImage e;
        CHECK(SUCCEEDED(EncodeImage(&img, formats[k], 92, &e)) && e.size > 0);
        UINT w = 0, h = 0;
        DWORD px = 0;
        CHECK(DecodeSize(&e, &w, &h, &px));
        CHECK(w == 33 && h == 17);
        if (formats[k] != FORMAT_JPG) CHECK((px & 0xFFFFFF) == 0x123456);   // lossless formats keep the pixel
        EncodedFree(&e);
    }

    wchar_t dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    lstrcatW(dir, L"neonsnip_unit");
    CreateDirectoryW(dir, nullptr);
    NameTokens t = {};
    t.time.wYear = 2026; t.time.wMonth = 1; t.time.wDay = 2;
    t.mode = L"region";
    t.monitor = 1;
    const char data[] = "abc";
    wchar_t p1[MAX_PATH], p2[MAX_PATH], p3[MAX_PATH], c1[MAX_PATH], c2[MAX_PATH];
    CHECK(SaveUnique(dir, L"shot_{yyyy}", &t, L"png", data, 3, p1, MAX_PATH) == ERROR_SUCCESS);
    CHECK(SaveUnique(dir, L"shot_{yyyy}", &t, L"png", data, 3, p2, MAX_PATH) == ERROR_SUCCESS);
    CHECK(SaveUnique(dir, L"shot_{yyyy}", &t, L"png", data, 3, p3, MAX_PATH) == ERROR_SUCCESS);
    CHECK(wcsstr(p1, L"\\shot_2026.png") != nullptr);
    CHECK(wcsstr(p2, L"\\shot_2026_2.png") != nullptr);
    CHECK(wcsstr(p3, L"\\shot_2026_3.png") != nullptr);
    CHECK(SaveUnique(dir, L"c{n}", &t, L"jpg", data, 3, c1, MAX_PATH) == ERROR_SUCCESS);
    CHECK(SaveUnique(dir, L"c{n}", &t, L"jpg", data, 3, c2, MAX_PATH) == ERROR_SUCCESS);
    CHECK(wcsstr(c1, L"\\c1.jpg") != nullptr && wcsstr(c2, L"\\c2.jpg") != nullptr);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    CHECK(GetFileAttributesExW(p1, GetFileExInfoStandard, &fa) && fa.nFileSizeLow == 3);
    wchar_t bad[MAX_PATH];
    lstrcpyW(bad, dir);
    lstrcatW(bad, L"\\missing\\folder");
    CHECK(SaveUnique(bad, L"x", &t, L"png", data, 3, c1, MAX_PATH) == ERROR_PATH_NOT_FOUND);
    DeleteFileW(p1); DeleteFileW(p2); DeleteFileW(p3); DeleteFileW(c2);
    lstrcpyW(c1, dir); lstrcatW(c1, L"\\c1.jpg"); DeleteFileW(c1);
    RemoveDirectoryW(dir);
    ImageFree(&img);
    CoUninitialize();
}

// Canvas: a horizontal 4 px segment covers its rows fully, its neighbours not at all, and
// coverage of a rectangle stroke is exact on axis-aligned edges.
static void TestPrefix()
{
    IniDoc d;
    IniInit(&d);
    IniLoadText(&d, L"[saving]\nfilename_prefix=false\n");
    Settings s;
    SettingsDefaults(&s);
    SettingsReport rep;
    SettingsLoad(&s, &d, &rep);
    CHECK(rep.invalidCount == 0 && !s.filenamePrefix);
    CHECK(!lstrcmpW(s.filenamePattern, L"{yyyy}-{MM}-{dd}_{HH}-{mm}-{ss}"));
    IniFree(&d);
    // Only a leading NeonSnip goes; a pattern without it is unchanged.
    IniInit(&d);
    IniLoadText(&d, L"[saving]\nfilename_prefix=false\nfilename_pattern=shot_{n}\n");
    SettingsDefaults(&s);
    SettingsLoad(&s, &d, &rep);
    CHECK(!lstrcmpW(s.filenamePattern, L"shot_{n}"));
    IniFree(&d);
}

static void TestColors()
{
    CHECK(HsvToRgb(0, 1, 1) == 0xFF0000);
    CHECK(HsvToRgb(120, 1, 1) == 0x00FF00);
    CHECK(HsvToRgb(240, 1, 1) == 0x0000FF);
    CHECK(HsvToRgb(359.99f, 0, 1) == 0xFFFFFF);
    CHECK(HsvToRgb(200, 1, 0) == 0x000000);
    // Every palette default survives a round trip through HSV.
    static const DWORD kSamples[] = { 0xFF3B30, 0xFFCC00, 0x32ADE6, 0x123456, 0x808080, 0x000000, 0xFFFFFF };
    for (DWORD c : kSamples) {
        float h, sat, v;
        RgbToHsv(c, &h, &sat, &v);
        CHECK(HsvToRgb(h, sat, v) == c);
    }
    COLORREF c = 0;
    CHECK(ParseHexColor(L"#00ff7F", &c) && c == 0x00FF7F);
    CHECK(!ParseHexColor(L"00FF7F", &c) && !ParseHexColor(L"#00FF7", &c) && !ParseHexColor(L"#00FF7G", &c));
    Settings d;
    SettingsDefaults(&d);
    CHECK(d.paletteCount == 3 && d.palette[0] == 0xFF3B30 && d.palette[1] == 0x34C759 && d.palette[2] == 0xFFFFFF);
}

// A 8 x 4 screen at virtual (100, 50): pixel value 0x0000xy.
class TestSource : public PixelSource {
public:
    int reads = 0;
    void Read(const RECT& r, DWORD* out) const override
    {
        const_cast<TestSource*>(this)->reads++;
        int w = r.right - r.left;
        for (int y = r.top; y < r.bottom; y++)
            for (int x = r.left; x < r.right; x++) {
                bool in = x >= 100 && x < 108 && y >= 50 && y < 54;
                out[(y - r.top) * w + (x - r.left)] = in ? (DWORD)(((x - 100) << 4) | (y - 50)) : 0;
            }
    }
    RECT Bounds() const override { return RECT{ 100, 50, 108, 54 }; }
};

static void TestEffects()
{
    // Pixelate 2 x 2 blocks: each block is its average.
    DWORD px[16] = { 0, 4, 8, 8, 4, 0, 8, 8, 100, 100, 1, 1, 100, 100, 3, 3 };
    CHECK(EffectApply(px, 4, 4, BLUR_PIXELATE, 2));
    CHECK(px[0] == 2 && px[1] == 2 && px[4] == 2 && px[5] == 2);
    CHECK(px[2] == 8 && px[8] == 100 && px[10] == 2 && px[15] == 2);
    // A grid offset of 1 cuts the first block to one column.
    DWORD row[4] = { 10, 20, 30, 40 };
    CHECK(EffectApply(row, 4, 1, BLUR_PIXELATE, 2, 1, 0));
    CHECK(row[0] == 10 && row[1] == 25 && row[2] == 25 && row[3] == 40);
    // Blur keeps a flat image flat and spreads a bright pixel.
    DWORD flat[25];
    for (DWORD& v : flat) v = 0x404040;
    CHECK(EffectApply(flat, 5, 5, BLUR_GAUSSIAN, 4));
    bool same = true;
    for (DWORD v : flat) same = same && v == 0x404040;
    CHECK(same);
    // Rounding stays exact for every strength: white stays white.
    for (int strength = 1; strength <= 400; strength++) {
        for (DWORD& v : flat) v = 0xFFFFFF;
        CHECK(EffectApply(flat, 5, 5, BLUR_GAUSSIAN, strength) && flat[0] == 0xFFFFFF && flat[12] == 0xFFFFFF);
    }
    DWORD dot[49] = {};
    dot[24] = 0xFFFFFF;
    CHECK(EffectApply(dot, 7, 7, BLUR_GAUSSIAN, 2));
    CHECK(dot[24] != 0xFFFFFF && dot[24] != 0 && dot[23] != 0 && (dot[24] & 0xFF) > (dot[0] & 0xFF));

    // The cache: same key, same buffer and no second read; another strength reads again.
    TestSource src;
    RECT r = { 100, 50, 108, 54 };
    const DWORD* a = EffectGet(&src, r, POINT{ 100, 50 }, BLUR_PIXELATE, 4);
    const DWORD* b = EffectGet(&src, r, POINT{ 100, 50 }, BLUR_PIXELATE, 4);
    CHECK(a && a == b && src.reads == 1);
    // The first 4 x 4 block is the rounded average of its 16 source values.
    unsigned long long sum = 0;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) sum += (DWORD)((x << 4) | y);
    CHECK(a[0] == (DWORD)((sum + 8) / 16));
    const DWORD* c = EffectGet(&src, r, POINT{ 100, 50 }, BLUR_PIXELATE, 2);
    CHECK(c && src.reads == 2);
    // A new rectangle for the same owner reuses its buffer; another owner gets its own.
    const DWORD* d = EffectGet(&src, r, POINT{ 100, 50 }, BLUR_PIXELATE, 3, &src);
    RECT smaller = { 100, 50, 107, 54 };
    CHECK(d && EffectGet(&src, smaller, POINT{ 100, 50 }, BLUR_PIXELATE, 3, &src) == d);
    CHECK(EffectGet(&src, r, POINT{ 100, 50 }, BLUR_PIXELATE, 3, &r) != d);
    EffectReset();
    CHECK(EffectGet(nullptr, r, POINT{ 0, 0 }, BLUR_PIXELATE, 4) == nullptr);
}

static void TestCanvas()
{
    const int W = 40, H = 20;
    static DWORD px[W * H];
    static BYTE mask[W * H];
    for (int i = 0; i < W * H; i++) px[i] = 0x000000;
    Canvas c;
    RECT clip = { 100, 50, 100 + W, 50 + H };
    CHECK(CanvasInit(&c, px, W, 100, 50, clip, nullptr, mask, W * H));
    CanvasSegment(&c, 105.5f, 60.0f, 130.5f, 60.0f, 2.0f);   // rows 58..61 inside
    CanvasFill(&c, 0xFF0000);
    CHECK(px[(58 - 50) * W + 15] == 0xFF0000);
    CHECK(px[(61 - 50) * W + 15] == 0xFF0000);
    CHECK(px[(57 - 50) * W + 15] == 0);
    CHECK(px[(62 - 50) * W + 15] == 0);
    bool clean = true;
    for (int i = 0; i < W * H; i++) clean = clean && mask[i] == 0;
    CHECK(clean);   // CanvasFill clears what it used
    // Clipping: nothing outside the clip is touched.
    CanvasClip(&c, RECT{ 100, 50, 110, 70 });
    CanvasSegment(&c, 100.0f, 52.5f, 140.0f, 52.5f, 0.5f);
    CanvasFill(&c, 0x00FF00);
    CHECK(px[(52 - 50) * W + 5] == 0x00FF00);
    CHECK(px[(52 - 50) * W + 15] == 0);
    // Half-pixel rectangle edge: 50% coverage, blended.
    Canvas d;
    for (int i = 0; i < W * H; i++) px[i] = 0;
    CHECK(CanvasInit(&d, px, W, 100, 50, clip, nullptr, mask, W * H));
    CanvasRectStroke(&d, 110.0f, 55.0f, 120.0f, 65.0f, 0.5f);   // edges at x 109.5..110.5
    CanvasFill(&d, 0xFFFFFF);
    DWORD half = px[(60 - 50) * W + 9];
    CHECK((half & 0xFF) >= 126 && (half & 0xFF) <= 129);
    CHECK(px[(60 - 50) * W + 15] == 0);   // outline only
    CHECK(!CanvasInit(&d, px, W, 100, 50, clip, nullptr, mask, W * H - 1));   // mask too small
}

static float Unit(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

// The coverage builders skip pixels that cannot be covered. The masks must equal those of
// plain loops over every pixel, and CanvasFill must clear all of them.
static void TestCanvasMasks()
{
    const int W = 97, H = 71, OX = -20, OY = 30;
    static DWORD px[W * H];
    static BYTE mask[W * H], want[W * H];
    Canvas c;
    RECT clip = { OX, OY, OX + W, OY + H };
    auto check = [&] {
        CHECK(memcmp(mask, want, sizeof(mask)) == 0);
        for (DWORD& v : px) v = 0;
        CanvasFill(&c, 0xFFFFFF);
        bool painted = true, clean = true;
        for (int i = 0; i < W * H; i++) {
            painted = painted && (px[i] & 0xFF) == want[i];
            clean = clean && !mask[i];
        }
        CHECK(painted);
        CHECK(clean);
    };
    CHECK(CanvasInit(&c, px, W, OX, OY, clip, nullptr, mask, W * H));

    static const float segs[][4] = {
        { -10.5f, 40.5f, 60.5f, 95.5f }, { 60.5f, 40.5f, -10.5f, 95.5f },   // diagonal, both ways
        { 20.5f, 35.5f, 24.5f, 98.5f },                                     // steep
        { -15.5f, 60.5f, 70.5f, 63.5f }, { -15.5f, 60.0f, 70.5f, 60.02f },  // nearly horizontal
        { -15.5f, 60.5f, 70.5f, 60.5f }, { 30.5f, 35.5f, 30.5f, 95.5f },    // horizontal, vertical
        { 30.5f, 60.5f, 30.5f, 60.5f },                                     // zero length
        { -400.0f, -300.0f, 500.0f, 420.0f }, { -90.0f, 0.0f, -60.0f, 200.0f },   // across the clip, outside it
    };
    for (const float* s : segs)
        for (float hw : { 0.5f, 1.0f, 4.5f, 20.0f }) {
            CanvasSegment(&c, s[0], s[1], s[2], s[3], hw);
            float dx = s[2] - s[0], dy = s[3] - s[1], len2 = dx * dx + dy * dy, inv = len2 > 0.0f ? 1.0f / len2 : 0.0f;
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    float qx = x + OX + 0.5f - s[0], qy = y + OY + 0.5f - s[1];
                    float t = Unit((qx * dx + qy * dy) * inv), ex = qx - t * dx, ey = qy - t * dy;
                    want[y * W + x] = (BYTE)(Unit(hw + 0.5f - sqrtf(ex * ex + ey * ey)) * 255.0f + 0.5f);
                }
            check();
        }

    static const float rects[][4] = {
        { -10.5f, 40.5f, 60.5f, 90.5f }, { -10.25f, 40.75f, 60.25f, 90.25f }, { 60.0f, 90.0f, -10.0f, 40.0f },
        { -100.0f, 0.0f, 200.0f, 200.0f }, { -100.0f, 40.5f, 20.5f, 60.5f }, { 10.5f, 50.5f, 13.5f, 53.5f },
    };
    for (const float* q : rects)
        for (float hw : { 0.5f, 1.0f, 3.25f }) {
            CanvasRectStroke(&c, q[0], q[1], q[2], q[3], hw);
            float l = fminf(q[0], q[2]), r = fmaxf(q[0], q[2]), t = fminf(q[1], q[3]), b = fmaxf(q[1], q[3]);
            auto span = [](int v, float lo, float hi) { return Unit(fminf(v + 1.0f, hi) - fmaxf((float)v, lo)); };
            bool hollow = r - hw > l + hw && b - hw > t + hw;
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    float cov = span(x + OX, l - hw, r + hw) * span(y + OY, t - hw, b + hw);
                    if (hollow) cov -= span(x + OX, l + hw, r - hw) * span(y + OY, t + hw, b - hw);
                    want[y * W + x] = (BYTE)(Unit(cov) * 255.0f + 0.5f);
                }
            check();
        }
}

static void TestSnap()
{
    auto is = [](POINT p, int x, int y) { return p.x == x && p.y == y; };
    POINT o = { 100, 100 };
    CHECK(is(SnapPoint(o, POINT{ 150, 110 }, false), 150, 100));   // 11 degrees: horizontal
    CHECK(is(SnapPoint(o, POINT{ 90, 40 }, false), 100, 40));      // vertical
    CHECK(is(SnapPoint(o, POINT{ 150, 130 }, false), 140, 140));   // 31 degrees: diagonal
    CHECK(is(SnapPoint(o, POINT{ 60, 120 }, false), 70, 130));
    CHECK(is(SnapPoint(o, o, false), 100, 100));
    CHECK(is(SnapPoint(o, POINT{ 150, 110 }, true), 150, 150));    // the longer side wins
    CHECK(is(SnapPoint(o, POINT{ 90, 40 }, true), 40, 40));
    CHECK(is(SnapPoint(o, POINT{ 130, 60 }, true), 140, 60));
}

static Shape MakeRect(int x0, int y0, int x1, int y1, DWORD color)
{
    Shape s = {};
    s.tool = TOOL_RECTANGLE;
    s.color = color;
    s.width = 2;
    const ITool* t = ToolById(TOOL_RECTANGLE);
    t->Begin(&s, POINT{ x0, y0 });
    t->Drag(&s, POINT{ x1, y1 });
    t->End(&s);
    ShapeUpdate(&s);
    return s;
}

// Document: add, modify, delete, undo and redo in order, and the redo tail is dropped
// after a new change.
static void TestDocUndo()
{
    Doc d = {};
    Shape a = MakeRect(0, 0, 10, 10, 0x111111);
    Shape b = MakeRect(20, 20, 30, 30, 0x222222);
    CHECK(DocAdd(&d, &a) && a.pts == nullptr);
    CHECK(DocAdd(&d, &b));
    CHECK(d.count == 2 && DocCanUndo(&d) && !DocCanRedo(&d));
    Shape before;
    CHECK(ShapeCopy(&before, &d.shapes[0]));
    ShapeOffset(&d.shapes[0], 5, 5);
    CHECK(DocModify(&d, 0, &before));
    CHECK(DocDelete(&d, 1));
    CHECK(d.count == 1 && d.shapes[0].pts[0].x == 5);
    RECT dirty = {};
    CHECK(DocUndo(&d, &dirty));   // delete undone
    CHECK(d.count == 2 && d.shapes[1].color == 0x222222);
    CHECK(DocUndo(&d, &dirty));   // move undone
    CHECK(d.shapes[0].pts[0].x == 0);
    CHECK(!IsRectEmpty(&dirty));
    CHECK(DocRedo(&d, &dirty));   // move again
    CHECK(d.shapes[0].pts[0].x == 5);
    CHECK(DocUndo(&d, &dirty) && DocUndo(&d, &dirty) && DocUndo(&d, &dirty));
    CHECK(d.count == 0 && !DocCanUndo(&d) && DocCanRedo(&d));
    Shape c = MakeRect(1, 1, 5, 5, 0x333333);
    CHECK(DocAdd(&d, &c));
    CHECK(!DocCanRedo(&d) && d.histCount == 1);   // the redo tail is gone
    CHECK(DocHitTest(&d, POINT{ 1, 3 }, 1) == 0);
    CHECK(DocHitTest(&d, POINT{ 3, 3 }, 0) == -1);   // inside an outline is a miss
    DocFree(&d);
}

// Export rendering: a shape is clipped to the image and lands at the right pixels.
static void TestRenderShapes()
{
    Image img;
    CHECK(ImageAlloc(&img, 50, 300));   // taller than one render band
    Shape s = MakeRect(110, 200, 130, 620, 0xFF3B30);   // runs past the image bottom (549)
    POINT origin = { 100, 250 };
    CHECK(RenderShapes(&s, 1, &img, origin));
    CHECK((img.px[(260 - 250) * 50 + 10] & 0xFFFFFF) == 0xFF3B30);   // left edge, x 110
    CHECK((img.px[(260 - 250) * 50 + 20] & 0xFFFFFF) == 0);          // inside the outline
    CHECK((img.px[(540 - 250 - 1) * 50 + 10] & 0xFFFFFF) == 0xFF3B30);   // last row, band 2
    CHECK((img.px[0] >> 24) == 0xFF);   // opaque after rendering
    ShapeFree(&s);
    ImageFree(&img);
}

// A blur over an earlier shape blurs that shape too; a shape after the blur stays sharp.
static void TestBlurOverShapes()
{
    Image img;
    CHECK(ImageAlloc(&img, 40, 40));   // black, at virtual (0, 0)
    Shape sh[3] = {};
    sh[0] = MakeRect(0, 0, 39, 39, 0xFF0000);
    sh[0].filled = true;
    ShapeUpdate(&sh[0]);
    sh[1].tool = TOOL_BLUR;
    sh[1].effect = BLUR_PIXELATE;
    sh[1].width = 8;
    const ITool* blur = ToolById(TOOL_BLUR);
    blur->Begin(&sh[1], POINT{ 0, 0 });
    blur->Drag(&sh[1], POINT{ 39, 19 });
    blur->End(&sh[1]);
    ShapeUpdate(&sh[1]);
    sh[2] = MakeRect(20, 20, 39, 39, 0x00FF00);
    sh[2].filled = true;
    ShapeUpdate(&sh[2]);
    CHECK(RenderShapes(sh, 3, &img, POINT{ 0, 0 }));
    CHECK((img.px[10 * 40 + 10] & 0xFFFFFF) == 0xFF0000);   // red under the blur, still red
    CHECK((img.px[30 * 40 + 30] & 0xFFFFFF) == 0x00FF00);   // green after the blur, sharp
    for (Shape& x : sh) ShapeFree(&x);
    ImageFree(&img);
    EffectReset();
}

int main()
{
    TestIniRead();
    TestIniUtf8();
    TestIniWrite();
    TestIniFileRoundTrip();
    TestSettingsDefaultFile();
    TestSettingsEmpty();
    TestSettingsInvalid();
    TestHotkeys();
    TestFilePattern();
    TestCrop();
    TestEncodeAndSave();
    TestColors();
    TestPrefix();
    TestEffects();
    TestCanvas();
    TestCanvasMasks();
    TestSnap();
    TestDocUndo();
    TestRenderShapes();
    TestBlurOverShapes();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures;
}

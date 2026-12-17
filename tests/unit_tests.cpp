// Unit tests for src/common: INI read/write, settings validation, hotkey strings.
// Plain asserts, no framework. Exit code = number of failures.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "common/hotkey_spec.h"
#include "common/ini.h"
#include "common/settings.h"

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
    wsprintfW(path, L"%spicoshot_unit_%lu.ini", dir, GetCurrentProcessId());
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
    wsprintfW(path, L"%s/res/settings.default.ini", PICOSHOT_SOURCE_DIR);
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
        { L"clipboard", L"formats" }, { L"ui", L"theme" }, { L"ui", L"toolbar_position" },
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
    CHECK(wcscmp(s.filenamePattern, L"PicoShot_{yyyy}-{MM}-{dd}_{HH}-{mm}-{ss}") == 0);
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
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures;
}

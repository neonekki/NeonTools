#include "common/settings.h"
#include "version.h"
#include <stdlib.h>
#include <wchar.h>

void SettingsDefaults(Settings* s)
{
    ZeroMemory(s, sizeof(*s));
    s->schemaVersion = PICOSHOT_SCHEMA_VERSION;

    s->enabled = true;
    s->startWithWindows = true;
    s->logLevel = LOG_OFF;

    lstrcpyW(s->hotkeyText, L"Win+Shift+S");
    s->hotkey.mods = MOD_WIN | MOD_SHIFT;
    s->hotkey.vk = 'S';
    s->takeoverWindowsHandler = true;

    s->defaultMode = MODE_REGION;
    s->rememberLastMode = true;
    s->fullscreenDefaultTarget = FS_CURRENT_MONITOR;
    s->dimOpacity = 0.5f;
    s->showDimensions = true;
    s->includeCursor = false;

    s->defaultTool = TOOL_PEN;
    static const COLORREF kPalette[3] = { 0xFF3B30, 0x34C759, 0xFFFFFF };   // red, green, white
    for (int i = 0; i < 3; i++) s->palette[i] = kPalette[i];
    s->paletteCount = 3;
    s->defaultColorIndex = 0;
    s->widths[0] = 2;
    s->widths[1] = 4;
    s->widths[2] = 8;
    s->defaultWidthIndex = 1;
    s->rectangleFilled = false;
    lstrcpyW(s->font, L"Segoe UI");
    s->fontSize = 24;
    s->blurMode = BLUR_PIXELATE;
    s->blurStrength = 12;

    s->onConfirm = ACTION_COPY | ACTION_SAVE;
    s->closeAfterCopy = true;
    s->closeAfterSave = true;
    s->showToast = false;
    s->toastDurationMs = 1500;
    s->playSound = false;
    s->openFolderAfterSave = false;

    s->autoSave = true;
    lstrcpyW(s->folder, L"%PICTURES%\\PicoShot");
    s->subfolderByDate = false;
    s->format = FORMAT_PNG;
    s->jpegQuality = 92;
    lstrcpyW(s->filenamePattern, L"PicoShot_{yyyy}-{MM}-{dd}_{HH}-{mm}-{ss}");
    s->onConflict = CONFLICT_APPEND_NUMBER;
    s->saveAsRememberLastFolder = true;
    s->filenamePrefix = true;

    s->clipboardFormats = CLIP_PNG | CLIP_DIB;

    s->theme = THEME_SYSTEM;
    s->barStyle = BAR_BLUR;
    s->toolbarPosition = TOOLBAR_AUTO;
}

// ---- value parsers: return false on invalid input, never touch out then ----

static bool Is(const wchar_t* a, const wchar_t* b) { return lstrcmpiW(a, b) == 0; }

static bool ParseBool(const wchar_t* v, bool* out)
{
    if (Is(v, L"true") || Is(v, L"1") || Is(v, L"yes") || Is(v, L"on")) { *out = true; return true; }
    if (Is(v, L"false") || Is(v, L"0") || Is(v, L"no") || Is(v, L"off")) { *out = false; return true; }
    return false;
}

static bool ParseInt(const wchar_t* v, int lo, int hi, int* out)
{
    if (!*v) return false;
    wchar_t* end = nullptr;
    long n = wcstol(v, &end, 10);
    if (*end || n < lo || n > hi) return false;
    *out = (int)n;
    return true;
}

static bool ParseFloat(const wchar_t* v, float lo, float hi, float* out)
{
    if (!*v) return false;
    wchar_t* end = nullptr;
    double d = wcstod(v, &end);
    if (*end || d != d || d < lo || d > hi) return false;
    *out = (float)d;
    return true;
}

static bool ParseEnum(const wchar_t* v, const wchar_t* const* names, int count, int* out)
{
    for (int i = 0; i < count; i++)
        if (Is(v, names[i])) { *out = i; return true; }
    return false;
}

static bool ParseColor(const wchar_t* s, int n, COLORREF* out)
{
    if (n != 7 || s[0] != L'#') return false;
    COLORREF c = 0;
    for (int i = 1; i < 7; i++) {
        wchar_t h = s[i];
        int d = h >= L'0' && h <= L'9' ? h - L'0' : h >= L'a' && h <= L'f' ? h - L'a' + 10
              : h >= L'A' && h <= L'F' ? h - L'A' + 10 : -1;
        if (d < 0) return false;
        c = (c << 4) | (COLORREF)d;
    }
    *out = c;
    return true;
}

bool ParseHexColor(const wchar_t* s, COLORREF* out)
{
    return ParseColor(s, lstrlenW(s), out);
}

// Splits a comma list in place. Returns the item count, or -1 if there are more than max.
static int SplitList(wchar_t* v, wchar_t** items, int max)
{
    int n = 0;
    wchar_t* p = v;
    for (;;) {
        while (*p == L' ' || *p == L'\t') p++;
        wchar_t* s = p;
        while (*p && *p != L',') p++;
        wchar_t* e = p;
        while (e > s && (e[-1] == L' ' || e[-1] == L'\t')) e--;
        bool last = !*p;
        *e = 0;
        if (n == max) return -1;
        items[n++] = s;
        if (last) break;
        p++;
    }
    return n;
}

static bool ParseFlags(wchar_t* v, const wchar_t* const* names, const int* bits, int count, bool allowNone, int* out)
{
    if (allowNone && Is(v, L"none")) { *out = 0; return true; }
    wchar_t* items[8];
    int n = SplitList(v, items, 8);
    if (n <= 0) return false;
    int flags = 0;
    for (int i = 0; i < n; i++) {
        int idx;
        if (!ParseEnum(items[i], names, count, &idx)) return false;
        flags |= bits[idx];
    }
    if (!flags && !allowNone) return false;
    *out = flags;
    return true;
}

// Text that becomes a file name: no characters Windows forbids in names.
static bool ValidPattern(const wchar_t* v)
{
    if (!*v) return false;
    for (const wchar_t* p = v; *p; p++)
        if (*p < 32 || wcschr(L"\\/:*?\"<>|", *p)) return false;
    return true;
}

// ---- loader ----

struct Loader {
    const IniDoc* doc;
    SettingsReport* report;
    const wchar_t* section;
    wchar_t value[1100];

    bool Get(const wchar_t* key) { return IniGet(doc, section, key, value, ARRAYSIZE(value)); }

    void Invalid(const wchar_t* key)
    {
        if (report->invalidCount++ == 0)
            wsprintfW(report->firstInvalid, L"[%s] %s", section, key);
    }

    void Bool(const wchar_t* key, bool* out)
    {
        if (Get(key) && !ParseBool(value, out)) Invalid(key);
    }
    void Int(const wchar_t* key, int lo, int hi, int* out)
    {
        if (Get(key) && !ParseInt(value, lo, hi, out)) Invalid(key);
    }
    void Float(const wchar_t* key, float lo, float hi, float* out)
    {
        if (Get(key) && !ParseFloat(value, lo, hi, out)) Invalid(key);
    }
    void Enum(const wchar_t* key, const wchar_t* const* names, int count, int* out)
    {
        if (Get(key) && !ParseEnum(value, names, count, out)) Invalid(key);
    }
    void Text(const wchar_t* key, wchar_t* out, int cch, bool (*valid)(const wchar_t*))
    {
        if (!Get(key)) return;
        if (!*value || lstrlenW(value) >= cch || (valid && !valid(value))) { Invalid(key); return; }
        lstrcpyW(out, value);
    }
};

void SettingsLoad(Settings* s, const IniDoc* doc, SettingsReport* report)
{
    report->invalidCount = 0;
    report->firstInvalid[0] = 0;
    Loader L = { doc, report, nullptr, {} };

    L.section = L"meta";
    L.Int(L"schema_version", 1, 1000000, &s->schemaVersion);

    L.section = L"general";
    L.Bool(L"enabled", &s->enabled);
    L.Bool(L"start_with_windows", &s->startWithWindows);
    static const wchar_t* const kLog[] = { L"off", L"error", L"debug" };
    L.Enum(L"log_level", kLog, 3, &s->logLevel);

    L.section = L"hotkey";
    if (L.Get(L"capture")) {
        HotkeySpec hk;
        if (ParseHotkey(L.value, &hk) && FormatHotkey(&hk, s->hotkeyText, ARRAYSIZE(s->hotkeyText))) s->hotkey = hk;
        else L.Invalid(L"capture");
    }
    L.Bool(L"takeover_windows_handler", &s->takeoverWindowsHandler);

    L.section = L"capture";
    static const wchar_t* const kModes[] = { L"region", L"window", L"fullscreen" };
    L.Enum(L"default_mode", kModes, 3, &s->defaultMode);
    L.Bool(L"remember_last_mode", &s->rememberLastMode);
    static const wchar_t* const kTargets[] = { L"current_monitor", L"all" };
    L.Enum(L"fullscreen_default_target", kTargets, 2, &s->fullscreenDefaultTarget);
    L.Float(L"dim_opacity", 0.0f, 0.9f, &s->dimOpacity);
    L.Bool(L"show_dimensions", &s->showDimensions);
    L.Bool(L"include_cursor", &s->includeCursor);

    L.section = L"annotation";
    static const wchar_t* const kTools[] = { L"pen", L"rectangle", L"arrow", L"text", L"blur", L"select" };
    L.Enum(L"default_tool", kTools, 6, &s->defaultTool);
    if (L.Get(L"palette")) {
        wchar_t* items[kMaxPalette];
        int n = SplitList(L.value, items, kMaxPalette);
        COLORREF colors[kMaxPalette];
        bool ok = n >= 1;
        for (int i = 0; ok && i < n; i++) ok = ParseColor(items[i], lstrlenW(items[i]), &colors[i]);
        if (ok) {
            for (int i = 0; i < n; i++) s->palette[i] = colors[i];
            s->paletteCount = n;
        } else {
            L.Invalid(L"palette");
        }
    }
    L.Int(L"default_color_index", 0, kMaxPalette - 1, &s->defaultColorIndex);
    if (s->defaultColorIndex >= s->paletteCount) {
        L.Invalid(L"default_color_index");
        s->defaultColorIndex = 0;
    }
    if (L.Get(L"widths")) {
        wchar_t* items[kWidthCount];
        int w[kWidthCount];
        bool ok = SplitList(L.value, items, kWidthCount) == kWidthCount;
        for (int i = 0; ok && i < kWidthCount; i++) ok = ParseInt(items[i], 1, 64, &w[i]);
        if (ok) for (int i = 0; i < kWidthCount; i++) s->widths[i] = w[i];
        else L.Invalid(L"widths");
    }
    L.Int(L"default_width_index", 0, kWidthCount - 1, &s->defaultWidthIndex);
    L.Bool(L"rectangle_filled", &s->rectangleFilled);
    L.Text(L"font", s->font, ARRAYSIZE(s->font), nullptr);
    L.Int(L"font_size", 6, 200, &s->fontSize);
    static const wchar_t* const kBlur[] = { L"pixelate", L"blur" };
    L.Enum(L"blur_mode", kBlur, 2, &s->blurMode);
    L.Int(L"blur_strength", 1, 100, &s->blurStrength);

    L.section = L"after_capture";
    if (L.Get(L"on_confirm")) {
        static const wchar_t* const kActions[] = { L"copy", L"save" };
        static const int kBits[] = { ACTION_COPY, ACTION_SAVE };
        if (!ParseFlags(L.value, kActions, kBits, 2, true, &s->onConfirm)) L.Invalid(L"on_confirm");
    }
    L.Bool(L"close_after_copy", &s->closeAfterCopy);
    L.Bool(L"close_after_save", &s->closeAfterSave);
    L.Bool(L"show_toast", &s->showToast);
    L.Int(L"toast_duration_ms", 500, 10000, &s->toastDurationMs);
    L.Bool(L"play_sound", &s->playSound);
    L.Bool(L"open_folder_after_save", &s->openFolderAfterSave);

    L.section = L"saving";
    L.Bool(L"auto_save", &s->autoSave);
    L.Text(L"folder", s->folder, ARRAYSIZE(s->folder), nullptr);
    L.Bool(L"subfolder_by_date", &s->subfolderByDate);
    static const wchar_t* const kFormats[] = { L"png", L"jpg", L"bmp" };
    L.Enum(L"format", kFormats, 3, &s->format);
    L.Int(L"jpeg_quality", 1, 100, &s->jpegQuality);
    L.Text(L"filename_pattern", s->filenamePattern, ARRAYSIZE(s->filenamePattern), ValidPattern);
    static const wchar_t* const kConflict[] = { L"append_number" };
    L.Enum(L"on_conflict", kConflict, 1, &s->onConflict);
    L.Bool(L"save_as_remember_last_folder", &s->saveAsRememberLastFolder);
    L.Bool(L"filename_prefix", &s->filenamePrefix);
    if (!s->filenamePrefix) {
        // Drop a leading "PicoShot" and one separator after it: PicoShot_{yyyy}... becomes {yyyy}...
        wchar_t* p = s->filenamePattern;
        if (CompareStringOrdinal(p, 7, L"PicoShot", 7, TRUE) == CSTR_EQUAL) {
            int skip = 7;
            if (p[7] == L'_' || p[7] == L'-' || p[7] == L' ' || p[7] == L'.') skip = 8;
            if (p[skip]) MoveMemory(p, p + skip, (lstrlenW(p + skip) + 1) * sizeof(wchar_t));
        }
    }

    L.section = L"clipboard";
    if (L.Get(L"formats")) {
        static const wchar_t* const kClip[] = { L"png", L"dib" };
        static const int kBits[] = { CLIP_PNG, CLIP_DIB };
        if (!ParseFlags(L.value, kClip, kBits, 2, false, &s->clipboardFormats)) L.Invalid(L"formats");
    }

    L.section = L"ui";
    static const wchar_t* const kThemes[] = { L"system", L"dark", L"light" };
    L.Enum(L"theme", kThemes, 3, &s->theme);
    static const wchar_t* const kBarStyles[] = { L"solid", L"blur" };
    L.Enum(L"bar_style", kBarStyles, 2, &s->barStyle);
    static const wchar_t* const kToolbar[] = { L"auto", L"below", L"above" };
    L.Enum(L"toolbar_position", kToolbar, 3, &s->toolbarPosition);
}

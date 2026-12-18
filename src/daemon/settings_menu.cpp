#include "daemon/settings_menu.h"

enum Kind { K_GROUP, K_BOOL, K_CHOICE };

// values and labels: '|' separated, same count, at most 16. A K_GROUP row starts a submenu.
struct Entry {
    Kind kind;
    const wchar_t* section;
    const wchar_t* key;
    const wchar_t* label;
    const wchar_t* values;
    const wchar_t* labels;
};

static const Entry kEntries[] = {
    // Rows before the first group go straight into the Settings menu.
    { K_BOOL, L"saving", L"auto_save", L"Save every screenshot to the folder", nullptr, nullptr },

    { K_GROUP, nullptr, nullptr, L"&General", nullptr, nullptr },
    { K_BOOL, L"general", L"start_with_windows", L"Start with Windows", nullptr, nullptr },
    { K_CHOICE, L"general", L"log_level", L"Log file", L"off|error|debug", L"Off|Errors only|Everything (debug)" },

    { K_GROUP, nullptr, nullptr, L"&Hotkey", nullptr, nullptr },
    { K_CHOICE, L"hotkey", L"capture", L"Capture hotkey", L"Win+Shift+S|PrintScreen|Ctrl+Shift+S|Ctrl+PrintScreen",
      L"Win+Shift+S|Print Screen|Ctrl+Shift+S|Ctrl+Print Screen" },
    { K_BOOL, L"hotkey", L"takeover_windows_handler", L"Take Win+Shift+S over from Windows", nullptr, nullptr },

    { K_GROUP, nullptr, nullptr, L"&Capture", nullptr, nullptr },
    { K_CHOICE, L"capture", L"default_mode", L"Start in", L"region|window|fullscreen", L"Region|Window|Fullscreen" },
    { K_BOOL, L"capture", L"remember_last_mode", L"Remember last mode", nullptr, nullptr },
    { K_CHOICE, L"capture", L"fullscreen_default_target", L"Fullscreen captures", L"current_monitor|all",
      L"Current monitor|All monitors" },
    { K_CHOICE, L"capture", L"dim_opacity", L"Dim outside the selection", L"0.0|0.3|0.4|0.5|0.6|0.7|0.8",
      L"Off|30%|40%|50%|60%|70%|80%" },
    { K_BOOL, L"capture", L"show_dimensions", L"Show selection size", nullptr, nullptr },
    { K_BOOL, L"capture", L"include_cursor", L"Include mouse cursor", nullptr, nullptr },

    { K_GROUP, nullptr, nullptr, L"&Annotation", nullptr, nullptr },
    { K_CHOICE, L"annotation", L"default_tool", L"Start with tool", L"pen|rectangle|arrow|text|blur|select",
      L"Pen|Rectangle|Arrow|Text|Blur|Select" },
    { K_BOOL, L"annotation", L"rectangle_filled", L"Filled rectangles", nullptr, nullptr },
    { K_CHOICE, L"annotation", L"font_size", L"Text size", L"12|16|20|24|32|48", L"12|16|20|24|32|48" },
    { K_CHOICE, L"annotation", L"blur_mode", L"Blur tool style", L"pixelate|blur", L"Pixelate|Blur" },
    { K_CHOICE, L"annotation", L"blur_strength", L"Blur strength", L"6|8|12|16|24|32", L"6|8|12|16|24|32" },

    { K_GROUP, nullptr, nullptr, L"After ca&pture", nullptr, nullptr },
    { K_BOOL, L"after_capture", L"close_after_copy", L"Close after Ctrl+C", nullptr, nullptr },
    { K_BOOL, L"after_capture", L"close_after_save", L"Close after Save As", nullptr, nullptr },
    { K_BOOL, L"after_capture", L"show_toast", L"Show notification", nullptr, nullptr },
    { K_CHOICE, L"after_capture", L"toast_duration_ms", L"Notification time", L"1500|3000|5000|8000",
      L"1.5 s|3 s|5 s|8 s" },
    { K_BOOL, L"after_capture", L"play_sound", L"Play sound", nullptr, nullptr },
    { K_BOOL, L"after_capture", L"open_folder_after_save", L"Open folder after saving", nullptr, nullptr },

    { K_GROUP, nullptr, nullptr, L"&Saving", nullptr, nullptr },
    { K_BOOL, L"saving", L"subfolder_by_date", L"Monthly subfolders (yyyy-MM)", nullptr, nullptr },
    { K_CHOICE, L"saving", L"format", L"Format", L"png|jpg|bmp", L"PNG|JPEG|BMP" },
    { K_CHOICE, L"saving", L"jpeg_quality", L"JPEG quality", L"70|80|90|92|95|100", L"70|80|90|92|95|100" },
    { K_BOOL, L"saving", L"filename_prefix", L"Start file names with PicoShot_", nullptr, nullptr },
    { K_BOOL, L"saving", L"save_as_remember_last_folder", L"Save As opens the last folder", nullptr, nullptr },

    { K_GROUP, nullptr, nullptr, L"C&lipboard", nullptr, nullptr },
    { K_CHOICE, L"clipboard", L"formats", L"Copy as", L"png,dib|png|dib", L"PNG and bitmap|PNG only|Bitmap only" },

    { K_GROUP, nullptr, nullptr, L"Appea&rance", nullptr, nullptr },
    { K_CHOICE, L"ui", L"theme", L"Theme", L"system|dark|light", L"Follow Windows|Dark|Light" },
    { K_CHOICE, L"ui", L"bar_style", L"Bar background", L"blur|solid", L"Blurred|Solid" },
    { K_CHOICE, L"ui", L"toolbar_position", L"Toolbar position", L"auto|below|above", L"Automatic|Below|Above" },
};
static const int kCount = ARRAYSIZE(kEntries);
static const int kMaxChoices = 16;

// The i-th '|' separated part of list into out.
static bool Part(const wchar_t* list, int i, wchar_t* out, int cch)
{
    for (; i > 0 && *list; list++)
        if (*list == L'|') i--;
    if (i > 0 || !*list) return false;
    int n = 0;
    while (list[n] && list[n] != L'|') n++;
    if (n >= cch) n = cch - 1;
    lstrcpynW(out, list, n + 1);
    return true;
}

static void Current(const IniDoc* user, const IniDoc* defaults, const Entry& e, wchar_t* out, int cch)
{
    if (!(user && IniGet(user, e.section, e.key, out, cch)) && !IniGet(defaults, e.section, e.key, out, cch))
        out[0] = 0;
}

// Same setting value: case-insensitive, spaces ignored, and numbers by value ("0.50" == "0.5").
static bool SameValue(const wchar_t* a, const wchar_t* b)
{
    if (!lstrcmpiW(a, b)) return true;
    // Strip spaces around commas for lists like "copy, save".
    wchar_t x[64], y[64];
    int n = 0;
    for (const wchar_t* p = a; *p && n < 63; p++) if (*p != L' ') x[n++] = *p;
    x[n] = 0;
    n = 0;
    for (const wchar_t* p = b; *p && n < 63; p++) if (*p != L' ') y[n++] = *p;
    y[n] = 0;
    if (!lstrcmpiW(x, y)) return true;
    // Decimal numbers: compare in thousandths.
    auto milli = [](const wchar_t* s, int* v) {
        int whole = 0, frac = 0, digits = 0;
        bool any = false;
        for (; *s >= L'0' && *s <= L'9'; s++, any = true) whole = whole * 10 + (*s - L'0');
        if (*s == L'.')
            for (s++; *s >= L'0' && *s <= L'9'; s++, any = true)
                if (digits < 3) { frac = frac * 10 + (*s - L'0'); digits++; }
        if (*s || !any) return false;
        while (digits++ < 3) frac *= 10;
        *v = whole * 1000 + frac;
        return true;
    };
    int va, vb;
    return milli(x, &va) && milli(y, &vb) && va == vb;
}

HMENU SettingsMenuBuild(const IniDoc* user, const IniDoc* defaults, UINT openCmd, UINT folderCmd)
{
    HMENU root = CreatePopupMenu();
    if (!root) return nullptr;
    AppendMenuW(root, MF_STRING, openCmd, L"Open &settings.ini");
    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);
    HMENU group = root;   // rows before the first group go into the Settings menu itself
    for (int i = 0; i < kCount; i++) {
        const Entry& e = kEntries[i];
        if (e.kind == K_GROUP) {
            if (group == root) AppendMenuW(root, MF_SEPARATOR, 0, nullptr);   // after the top-level rows
            group = CreatePopupMenu();
            if (!group) continue;
            AppendMenuW(root, MF_POPUP, (UINT_PTR)group, e.label);
            if (!lstrcmpW(e.label, L"&Saving")) {
                wchar_t folder[MAX_PATH], text[MAX_PATH + 32];
                if (!(user && IniGet(user, L"saving", L"folder", folder, MAX_PATH)) &&
                    !IniGet(defaults, L"saving", L"folder", folder, MAX_PATH))
                    folder[0] = 0;
                wsprintfW(text, L"Folder: %s", folder);
                AppendMenuW(group, MF_STRING | MF_GRAYED, 0, text);
                AppendMenuW(group, MF_STRING, folderCmd, L"Change save &folder...");
                AppendMenuW(group, MF_SEPARATOR, 0, nullptr);
            }
            continue;
        }
        if (!group) continue;
        wchar_t cur[128];
        Current(user, defaults, e, cur, ARRAYSIZE(cur));
        UINT base = IDM_SETTING_FIRST + i * kMaxChoices;
        if (e.kind == K_BOOL) {
            bool on = SameValue(cur, L"true");
            AppendMenuW(group, MF_STRING | (on ? MF_CHECKED : MF_UNCHECKED), base + (on ? 1 : 0), e.label);
            continue;
        }
        HMENU sub = CreatePopupMenu();
        if (!sub) continue;
        wchar_t value[64], label[64], shown[64] = L"";
        int checked = -1;
        for (int c = 0; c < kMaxChoices && Part(e.values, c, value, 64) && Part(e.labels, c, label, 64); c++) {
            AppendMenuW(sub, MF_STRING, base + c, label);
            if (checked < 0 && SameValue(cur, value)) {
                checked = c;
                lstrcpyW(shown, label);
            }
        }
        if (checked >= 0) CheckMenuRadioItem(sub, base, base + kMaxChoices - 1, base + checked, MF_BYCOMMAND);
        else if (cur[0]) {
            // A value set in the file that is not in the list: shown, already selected.
            wchar_t text[160];
            wsprintfW(text, L"%s (from settings.ini)", cur);
            AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(sub, MF_STRING | MF_GRAYED | MF_CHECKED, 0, text);
            lstrcpynW(shown, cur, 64);
        }
        wchar_t text[160];
        wsprintfW(text, L"%s: %s", e.label, shown);
        AppendMenuW(group, MF_POPUP, (UINT_PTR)sub, text);
    }
    AppendMenuW(root, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(root, MF_STRING | MF_GRAYED, 0, L"Colors, font, hotkey keys, file names: settings.ini");
    return root;
}

bool SettingsMenuChoice(int id, const wchar_t** section, const wchar_t** key, const wchar_t** value)
{
    if (id < IDM_SETTING_FIRST || id > IDM_SETTING_LAST) return false;
    int i = (id - IDM_SETTING_FIRST) / kMaxChoices, c = (id - IDM_SETTING_FIRST) % kMaxChoices;
    if (i >= kCount || kEntries[i].kind == K_GROUP) return false;
    const Entry& e = kEntries[i];
    *section = e.section;
    *key = e.key;
    if (e.kind == K_BOOL) {
        *value = c ? L"false" : L"true";   // the id of a checked item turns it off
        return true;
    }
    // Point into the static values list: find the c-th part and terminate it in a copy.
    static wchar_t buf[64];
    if (!Part(e.values, c, buf, ARRAYSIZE(buf))) return false;
    *value = buf;
    return true;
}

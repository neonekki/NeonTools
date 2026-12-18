// Typed view of settings.ini. Every key, its default and its valid range live in settings.cpp
// and in docs/SETTINGS.md; keep the two in step. A missing key takes its default silently.
// A present but invalid key takes its default and is counted in invalidCount.
#pragma once
#include <windows.h>
#include "common/ini.h"
#include "common/hotkey_spec.h"

enum LogLevel { LOG_OFF = 0, LOG_ERROR = 1, LOG_DEBUG = 2 };
enum CaptureMode { MODE_REGION = 0, MODE_WINDOW = 1, MODE_FULLSCREEN = 2 };
enum FullscreenTarget { FS_CURRENT_MONITOR = 0, FS_ALL = 1 };
enum ToolId { TOOL_PEN = 0, TOOL_RECTANGLE, TOOL_ARROW, TOOL_TEXT, TOOL_BLUR, TOOL_SELECT };
enum BlurMode { BLUR_PIXELATE = 0, BLUR_GAUSSIAN = 1 };
enum ImageFormat { FORMAT_PNG = 0, FORMAT_JPG = 1, FORMAT_BMP = 2 };
enum ConflictMode { CONFLICT_APPEND_NUMBER = 0 };
enum Theme { THEME_SYSTEM = 0, THEME_DARK = 1, THEME_LIGHT = 2 };
enum BarStyle { BAR_SOLID = 0, BAR_BLUR = 1 };
enum ToolbarPosition { TOOLBAR_AUTO = 0, TOOLBAR_BELOW = 1, TOOLBAR_ABOVE = 2 };

// Bit flags for lists.
enum { ACTION_COPY = 1, ACTION_SAVE = 2 };          // after_capture.on_confirm
enum { CLIP_PNG = 1, CLIP_DIB = 2 };                // clipboard.formats

const int kMaxPalette = 6;
const int kWidthCount = 3;

struct Settings {
    int schemaVersion;

    // [general]
    bool enabled;
    bool startWithWindows;
    int logLevel;

    // [hotkey]
    wchar_t hotkeyText[64];
    HotkeySpec hotkey;
    bool takeoverWindowsHandler;

    // [capture]
    int defaultMode;
    bool rememberLastMode;
    int fullscreenDefaultTarget;
    float dimOpacity;
    bool showDimensions;
    bool includeCursor;

    // [annotation]
    int defaultTool;
    COLORREF palette[kMaxPalette];   // 0x00RRGGBB, not a GDI COLORREF byte order
    int paletteCount;
    int defaultColorIndex;
    int widths[kWidthCount];
    int defaultWidthIndex;
    bool rectangleFilled;
    wchar_t font[64];
    int fontSize;
    int blurMode;
    int blurStrength;

    // [after_capture]
    int onConfirm;                   // ACTION_* bits, 0 = just close
    bool closeAfterCopy;
    bool closeAfterSave;
    bool showToast;
    int toastDurationMs;
    bool playSound;
    bool openFolderAfterSave;

    // [saving]
    bool autoSave;
    wchar_t folder[MAX_PATH];        // unexpanded, see PathExpandFolder
    bool subfolderByDate;
    int format;
    int jpegQuality;
    wchar_t filenamePattern[128];    // with the PicoShot prefix removed when filename_prefix=false
    bool filenamePrefix;
    int onConflict;
    bool saveAsRememberLastFolder;

    // [clipboard]
    int clipboardFormats;            // CLIP_* bits, never 0

    // [ui]
    int theme;
    int barStyle;                    // BAR_*
    int toolbarPosition;
};

struct SettingsReport {
    int invalidCount;
    wchar_t firstInvalid[80];        // "[section] key" of the first invalid value
};

void SettingsDefaults(Settings* s);
// Parses "#RRGGBB" into 0x00RRGGBB. Returns false on any other text.
bool ParseHexColor(const wchar_t* s, COLORREF* out);

// Fills s from doc. Keys absent from doc keep their defaults.
void SettingsLoad(Settings* s, const IniDoc* doc, SettingsReport* report);

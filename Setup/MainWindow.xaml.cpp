// TaskbarLiteSetup.exe - the WinUI 3 (Fluent) setup window.
//
// It writes the same HKCU\Software\TaskbarLite values TaskbarLiteTap.cpp reads and then hands
// off to TaskbarLite.exe, which is the piece that actually touches the shell. It leaves a short
// log in %TEMP%\TaskbarLiteSetup.log so a failure can be diagnosed without a debugger.

#include "pch.h"
#include "MainWindow.xaml.h"

#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif
#if __has_include("MainWindow.xaml.g.hpp")
#include "MainWindow.xaml.g.hpp"
#endif

using namespace winrt;
using namespace Microsoft::UI;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media;

namespace winrt::TaskbarLiteSetup::implementation
{
    namespace
    {
        const wchar_t* kCfgKey = L"Software\\TaskbarLite";
        const wchar_t* kLegacyCfgKey = L"Software\\ClearTaskbar";
        const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
        const wchar_t* kRunValue = L"TaskbarLite";
        const wchar_t* kReadyEventName = L"Local\\TaskbarLiteSetupReady";
        const wchar_t* kLegacyRunValue = L"ClearTaskbar";

        const DWORD kPreviewClear = 0;
        const DWORD kPreviewGray = 1;
        const DWORD kPreviewColor = 2;

        const DWORD kModeLite = 0;
        const DWORD kModeFull = 1;

        void Log(const char* fmt, ...)
        {
            char buf[600];
            va_list a;
            va_start(a, fmt);
            vsnprintf(buf, sizeof(buf), fmt, a);
            va_end(a);

            wchar_t path[MAX_PATH];
            if (!GetTempPathW(MAX_PATH, path)) return;
            if (wcscat_s(path, MAX_PATH, L"TaskbarLiteSetup.log") != 0) return;
            HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f == INVALID_HANDLE_VALUE) return;
            DWORD w;
            WriteFile(f, buf, (DWORD)lstrlenA(buf), &w, nullptr);
            WriteFile(f, "\r\n", 2, &w, nullptr);
            CloseHandle(f);
        }

        DWORD ReadDwordKey(const wchar_t* key, const wchar_t* name)
        {
            DWORD value = 0, size = sizeof(value), type = 0;
            if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, &type, &value, &size) == ERROR_SUCCESS)
                return value;
            return 0xFFFFFFFF;      // sentinel: not present
        }

        DWORD ReadDword(const wchar_t* name, DWORD fallback)
        {
            const DWORD value = ReadDwordKey(kCfgKey, name);
            if (value != 0xFFFFFFFF) return value;
            const DWORD legacy = ReadDwordKey(kLegacyCfgKey, name);
            return legacy != 0xFFFFFFFF ? legacy : fallback;
        }

        bool WriteDword(const wchar_t* name, DWORD value)
        {
            HKEY key = nullptr;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, kCfgKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
                return false;
            const LONG rc = RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
            RegCloseKey(key);
            return rc == ERROR_SUCCESS;
        }

        bool RunValueExists(const wchar_t* name)
        {
            wchar_t value[MAX_PATH + 32] = {};
            DWORD size = sizeof(value), type = 0;
            return RegGetValueW(HKEY_CURRENT_USER, kRunKey, name, RRF_RT_REG_SZ, &type, value, &size) == ERROR_SUCCESS;
        }

        std::wstring ModuleDir()
        {
            wchar_t path[MAX_PATH] = {};
            const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
            std::wstring dir(path, n);
            const size_t slash = dir.find_last_of(L'\\');
            if (slash != std::wstring::npos) dir.resize(slash + 1);
            return dir;
        }

        bool RunAtLogin()
        {
            return RunValueExists(kRunValue) || RunValueExists(kLegacyRunValue);
        }

        bool SetRunAtLogin(bool on, DWORD mode)
        {
            if (!on)
            {
                const LONG rc = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
                RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kLegacyRunValue);
                return rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND;
            }

            const wchar_t* suffix = mode == kModeFull ? L" --background" : L" --startup";
            const std::wstring command = L"\"" + ModuleDir() + L"TaskbarLite.exe\"" + suffix;
            HKEY key = nullptr;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
                return false;
            const LONG rc = RegSetValueExW(key, kRunValue, 0, REG_SZ,
                                           reinterpret_cast<const BYTE*>(command.c_str()),
                                           static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
            RegCloseKey(key);
            if (rc != ERROR_SUCCESS) return false;

            RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kLegacyRunValue);
            return true;
        }

        // Applies what was just written, without a console window.
        void ApplyNow()
        {
            const std::wstring exe = ModuleDir() + L"TaskbarLite.exe";
            STARTUPINFOW si = { sizeof(si) };
            PROCESS_INFORMATION pi = {};
            std::wstring cmdline = L"\"" + exe + L"\" --startup";
            if (CreateProcessW(exe.c_str(), cmdline.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                               nullptr, nullptr, &si, &pi))
            {
                // Not waited for: the window closes at once and TaskbarLite.exe finishes alone.
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
            else
            {
                Log("TaskbarLite.exe did not start (%lu)", GetLastError());
            }
        }

        DWORD RgbOf(Windows::UI::Color const& c)
        {
            return (static_cast<DWORD>(c.R) << 16) | (static_cast<DWORD>(c.G) << 8) | c.B;
        }

        Windows::UI::Color ColorOf(DWORD rgb, BYTE alpha)
        {
            Windows::UI::Color c;
            c.A = alpha;
            c.R = static_cast<uint8_t>((rgb >> 16) & 0xFF);
            c.G = static_cast<uint8_t>((rgb >> 8) & 0xFF);
            c.B = static_cast<uint8_t>(rgb & 0xFF);
            return c;
        }

        SolidColorBrush BrushOf(DWORD rgb, BYTE alpha)
        {
            SolidColorBrush brush;
            brush.Color(ColorOf(rgb, alpha));
            return brush;
        }

        std::wstring HexOf(DWORD rgb)
        {
            wchar_t text[8];
            swprintf_s(text, L"#%06X", static_cast<unsigned>(rgb & 0xFFFFFF));
            return text;
        }
    }

    MainWindow::MainWindow()
    {
        Log("---- setup start");
        InitializeComponent();

        // Modern edge-to-edge title bar: our header row is the drag region.
        try
        {
            ExtendsContentIntoTitleBar(true);
            SetTitleBar(TitleBarArea());
        }
        catch (...)
        {
            Log("custom title bar unavailable");
        }

        try
        {
            if (auto tb = AppWindow().TitleBar())
            {
                tb.PreferredTheme(Microsoft::UI::Windowing::TitleBarTheme::Dark);
                const auto transparent = Microsoft::UI::Colors::Transparent();
                tb.ButtonBackgroundColor(transparent);
                tb.ButtonInactiveBackgroundColor(transparent);
            }
        }
        catch (...)
        {
            Log("title bar theme unavailable");
        }

        try
        {
            SystemBackdrop(MicaBackdrop{});
        }
        catch (...)
        {
            Log("mica backdrop unavailable");
        }

        try
        {
            // Resize takes physical pixels; scale the layout's size by the display's DPI.
            const double scale = GetDpiForSystem() / 96.0;
            this->AppWindow().Resize({ static_cast<int32_t>(1080 * scale), static_cast<int32_t>(780 * scale) });
        }
        catch (...)
        {
            Log("window resize unavailable");
        }

        // --- state from the registry -----------------------------------------------------
        const DWORD savedColour = ReadDword(L"TaskbarColor", 0x000000) & 0xFFFFFF;
        const DWORD savedOpacity = ReadDword(L"TaskbarOpacity", 0);
        const bool savedSeparatorRemoved = ReadDword(L"RemoveSeparator", 1) != 0;
        DWORD savedPreviewMode = ReadDword(L"PreviewMode", kPreviewGray);
        if (savedPreviewMode != kPreviewClear && savedPreviewMode != kPreviewColor) savedPreviewMode = kPreviewGray;
        const DWORD savedPreviewColour = ReadDword(L"PreviewColor", 0x000000) & 0xFFFFFF;
        const DWORD savedPreviewOpacity = ReadDword(L"PreviewOpacity", 100);
        const DWORD savedMode = ReadDword(L"BackgroundMode", kModeLite);
        const bool savedMenuColour = ReadDword(L"MenuMode", 0) == 1;
        const DWORD savedMenuRgb = ReadDword(L"MenuColor", 0x202020) & 0xFFFFFF;
        const DWORD savedMenuOpacity = ReadDword(L"MenuOpacity", 100);

        TaskbarClear().IsChecked(savedOpacity == 0);
        TaskbarColourOption().IsChecked(savedOpacity > 0);

        TaskbarColourPicker().Color(ColorOf(savedColour, 255));
        Opacity().Value(savedOpacity == 0 ? 60 : savedOpacity);
        ColourBox().Visibility(savedOpacity > 0 ? Visibility::Visible : Visibility::Collapsed);

        Separator().IsOn(savedSeparatorRemoved);

        PreviewClear().IsChecked(savedPreviewMode == kPreviewClear);
        PreviewGray().IsChecked(savedPreviewMode == kPreviewGray);
        PreviewColourOption().IsChecked(savedPreviewMode == kPreviewColor);
        PreviewColourPicker().Color(ColorOf(savedPreviewColour, 255));
        PreviewOpacity().Value(savedPreviewOpacity <= 100 ? savedPreviewOpacity : 100);
        PreviewColourBox().Visibility(savedPreviewMode == kPreviewColor ? Visibility::Visible : Visibility::Collapsed);

        MenuDefault().IsChecked(!savedMenuColour);
        MenuColourOption().IsChecked(savedMenuColour);
        MenuColourPicker().Color(ColorOf(savedMenuRgb, 255));
        MenuOpacity().Value(savedMenuOpacity <= 100 ? savedMenuOpacity : 100);
        MenuColourBox().Visibility(savedMenuColour ? Visibility::Visible : Visibility::Collapsed);

        ModeLite().IsChecked(savedMode != kModeFull);
        ModeFull().IsChecked(savedMode == kModeFull);

        Startup().IsOn(RunAtLogin());

        UpdateSwatches();
        UpdateLabels();
        UpdatePreview();
        UpdateFooter();
        m_loading = false;

        Log("window shown: #%06X at %lu%%, separator %s, preview %lu #%06X %lu%%, mode %s",
            (unsigned)savedColour, (unsigned)savedOpacity, savedSeparatorRemoved ? "removed" : "kept",
            (unsigned)savedPreviewMode, (unsigned)savedPreviewColour, (unsigned)savedPreviewOpacity,
            savedMode == kModeFull ? "full" : "lite");

        // Tell TaskbarLite.exe the window is really up. Without this it cannot tell a started
        // setup app from one that died on a missing dependency.
        if (HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, kReadyEventName))
        {
            SetEvent(ready);
            CloseHandle(ready);
        }
    }

    void MainWindow::UpdateSwatches()
    {
        if (!TaskbarSwatch()) return;

        const DWORD taskbar = RgbOf(TaskbarColourPicker().Color());
        TaskbarSwatch().Background(BrushOf(taskbar, 255));
        TaskbarHex().Text(HexOf(taskbar));

        const DWORD preview = RgbOf(PreviewColourPicker().Color());
        PreviewSwatch().Background(BrushOf(preview, 255));
        PreviewHex().Text(HexOf(preview));

        const DWORD menu = RgbOf(MenuColourPicker().Color());
        MenuSwatch().Background(BrushOf(menu, 255));
        MenuHex().Text(HexOf(menu));
    }

    void MainWindow::UpdateLabels()
    {
        if (!OpacityValue()) return;
        OpacityValue().Text(std::to_wstring(static_cast<int>(Opacity().Value() + 0.5)) + L"%");
        PreviewOpacityValue().Text(std::to_wstring(static_cast<int>(PreviewOpacity().Value() + 0.5)) + L"%");
        MenuOpacityValue().Text(std::to_wstring(static_cast<int>(MenuOpacity().Value() + 0.5)) + L"%");
    }

    void MainWindow::UpdatePreview()
    {
        if (!PreviewPopup()) return;

        // Taskbar strip.
        const bool solid = TaskbarColourOption().IsChecked().GetBoolean();
        const DWORD taskbarRgb = RgbOf(TaskbarColourPicker().Color());
        const BYTE taskbarAlpha = solid
            ? static_cast<BYTE>(Opacity().Value() * 255.0 / 100.0 + 0.5)
            : 0;
        if (taskbarAlpha)
            PreviewTaskbar().Background(BrushOf(taskbarRgb, taskbarAlpha));
        else
            PreviewTaskbar().Background(Brush{ nullptr });
        PreviewSeparator().Visibility(Separator().IsOn() ? Visibility::Collapsed : Visibility::Visible);

        // Hover popup.
        const bool clear = PreviewClear().IsChecked().GetBoolean();
        const bool gray = PreviewGray().IsChecked().GetBoolean();
        DWORD rgb = 0x2B2B2B;
        BYTE alpha = 0;
        std::wstring label = L"Clear (see-through)";

        if (gray)
        {
            rgb = 0x2B2B2B;
            alpha = 170;
            label = L"Windows default";
        }
        else if (!clear)
        {
            rgb = RgbOf(PreviewColourPicker().Color());
            alpha = static_cast<BYTE>(PreviewOpacity().Value() * 255.0 / 100.0 + 0.5);
            label = HexOf(rgb) + L"  ·  " + std::to_wstring(static_cast<int>(PreviewOpacity().Value() + 0.5)) + L"%";
        }

        if (alpha)
            PreviewPopup().Background(BrushOf(rgb, alpha));
        else
            PreviewPopup().Background(Brush{ nullptr });
        PreviewModeText().Text(label);

        // Right-click menu: Windows' dark acrylic reads as this grey.
        if (MenuColourOption().IsChecked().GetBoolean())
        {
            const BYTE menuAlpha = static_cast<BYTE>(MenuOpacity().Value() * 255.0 / 100.0 + 0.5);
            PreviewMenu().Background(menuAlpha ? BrushOf(RgbOf(MenuColourPicker().Color()), menuAlpha)
                                               : Brush{ nullptr });
        }
        else
        {
            PreviewMenu().Background(BrushOf(0x2C2C2C, 235));
        }
    }

    void MainWindow::UpdateFooter()
    {
        if (!FooterNote()) return;
        FooterNote().Text(ModeFull().IsChecked().GetBoolean()
                              ? L"Full mode: one small tray app keeps the look applied."
                              : L"Lite mode: nothing stays running.");
    }

    void MainWindow::OnModeChanged(IInspectable const&, RoutedEventArgs const&)
    {
        if (!ModeFull() || m_loading) return;
        UpdateFooter();
    }

    void MainWindow::OnTaskbarModeChanged(IInspectable const&, RoutedEventArgs const&)
    {
        if (!ColourBox()) return;
        const bool solid = TaskbarColourOption().IsChecked().GetBoolean();
        ColourBox().Visibility(solid ? Visibility::Visible : Visibility::Collapsed);
        if (!m_loading) UpdatePreview();
    }

    void MainWindow::OnTaskbarColourChanged(IInspectable const&, ColorChangedEventArgs const&)
    {
        if (m_loading) return;
        UpdateSwatches();
        UpdatePreview();
    }

    void MainWindow::OnOpacityChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const&)
    {
        if (m_loading) return;
        UpdateLabels();
        UpdatePreview();
    }

    void MainWindow::OnPreviewModeChanged(IInspectable const&, RoutedEventArgs const&)
    {
        if (!PreviewColourBox()) return;
        const bool colour = PreviewColourOption().IsChecked().GetBoolean();
        PreviewColourBox().Visibility(colour ? Visibility::Visible : Visibility::Collapsed);
        if (!m_loading) UpdatePreview();
    }

    void MainWindow::OnPreviewColourChanged(IInspectable const&, ColorChangedEventArgs const&)
    {
        if (m_loading) return;
        UpdateSwatches();
        UpdatePreview();
    }

    void MainWindow::OnPreviewOpacityChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const&)
    {
        if (m_loading) return;
        UpdateLabels();
        UpdatePreview();
    }

    void MainWindow::OnMenuModeChanged(IInspectable const&, RoutedEventArgs const&)
    {
        if (!MenuColourBox()) return;
        MenuColourBox().Visibility(MenuColourOption().IsChecked().GetBoolean() ? Visibility::Visible
                                                                               : Visibility::Collapsed);
        if (!m_loading) UpdatePreview();
    }

    void MainWindow::OnMenuColourChanged(IInspectable const&, ColorChangedEventArgs const&)
    {
        if (m_loading) return;
        UpdateSwatches();
        UpdatePreview();
    }

    void MainWindow::OnMenuOpacityChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const&)
    {
        if (m_loading) return;
        UpdateLabels();
        UpdatePreview();
    }

    void MainWindow::OnStartupToggled(IInspectable const&, RoutedEventArgs const&)
    {
        if (!Startup() || m_loading) return;
        const bool on = Startup().IsOn();
        const DWORD mode = ModeFull().IsChecked().GetBoolean() ? kModeFull : kModeLite;
        Log("startup: %s", SetRunAtLogin(on, mode) ? (on ? "on" : "off") : "FAILED");
    }

    void MainWindow::OnApply(IInspectable const&, RoutedEventArgs const&)
    {
        if (m_loading) return;

        const bool solid = TaskbarColourOption().IsChecked().GetBoolean();
        const DWORD rgb = RgbOf(TaskbarColourPicker().Color());
        const DWORD alpha = solid ? static_cast<DWORD>(Opacity().Value() + 0.5) : 0;

        const bool previewClear = PreviewClear().IsChecked().GetBoolean();
        const bool previewColour = PreviewColourOption().IsChecked().GetBoolean();
        const DWORD previewMode = previewClear ? kPreviewClear : previewColour ? kPreviewColor : kPreviewGray;

        WriteDword(L"TaskbarColor", rgb);
        WriteDword(L"TaskbarOpacity", alpha);
        WriteDword(L"RemoveSeparator", Separator().IsOn() ? 1u : 0u);
        WriteDword(L"PreviewMode", previewMode);
        WriteDword(L"PreviewColor", RgbOf(PreviewColourPicker().Color()));
        WriteDword(L"PreviewOpacity", static_cast<DWORD>(PreviewOpacity().Value() + 0.5));

        WriteDword(L"MenuMode", MenuColourOption().IsChecked().GetBoolean() ? 1u : 0u);
        WriteDword(L"MenuColor", RgbOf(MenuColourPicker().Color()));
        WriteDword(L"MenuOpacity", static_cast<DWORD>(MenuOpacity().Value() + 0.5));

        const DWORD mode = ModeFull().IsChecked().GetBoolean() ? kModeFull : kModeLite;
        WriteDword(L"BackgroundMode", mode);

        const bool startupOk = SetRunAtLogin(Startup().IsOn(), mode);
        Log("apply: #%06X at %lu%%, separator %s, preview %lu #%06X %lu%%, mode %s, startup %s",
            (unsigned)rgb, (unsigned)alpha, Separator().IsOn() ? "removed" : "kept",
            (unsigned)previewMode, (unsigned)ReadDword(L"PreviewColor", 0),
            (unsigned)ReadDword(L"PreviewOpacity", 100), mode == kModeFull ? "full" : "lite",
            startupOk ? "ok" : "FAILED");

        ApplyNow();
        Close();
    }

    void MainWindow::OnCancel(IInspectable const&, RoutedEventArgs const&)
    {
        Log("setup: cancelled");
        Close();
    }
}
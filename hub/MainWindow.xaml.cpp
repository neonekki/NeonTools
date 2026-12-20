// The Hub's one window: Home (each app on or off, and its status), a settings page per app built
// from its settings.schema.json, and About. It edits each app's settings.ini in place (comments
// and unknown keys survive) and tells Picod, which passes the change on to the running app.
#include "pch.h"
#include "MainWindow.xaml.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif
#if __has_include("MainWindow.xaml.g.hpp")
#include "MainWindow.xaml.g.hpp"
#endif

#include <algorithm>
#include <cmath>
#include "ExplorerService.h"
#include "resource.h"
#include "../installer/version.h"
#include "ini.h"
#include "../apps/picoshot/src/common/protocol.h"

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media;
using namespace Microsoft::UI::Xaml::Media::Animation;
namespace json = Windows::Data::Json;
using Windows::Foundation::IInspectable;

extern std::wstring g_startPage;

struct HubApp {
    const wchar_t* id;
    const wchar_t* name;
    int schema;               // RCDATA id
    const wchar_t* exe;       // in the install folder, for About
    WPARAM on, off, reload;   // Picod commands
    WPARAM settings;          // nonzero: the app shows its own settings, and this Picod command opens them
};

static const HubApp kApps[] = {
    { L"picostart", L"PicoStart", IDR_SCHEMA_PICOSTART, L"PicoStart\\Pico.exe", PICOD_CMD_START_ON, PICOD_CMD_START_OFF, 0, PICOD_CMD_START_SETTINGS },
    { L"picoshot", L"PicoShot", IDR_SCHEMA_PICOSHOT, L"PicoShot\\Pico.exe", PICOSHOT_CMD_ENABLE, PICOSHOT_CMD_DISABLE, PICOSHOT_CMD_RELOAD, 0 },
    { L"picobar", L"PicoBar", IDR_SCHEMA_PICOBAR, L"PicoBar\\Pico.exe", PICOD_CMD_TASKBAR_ON, PICOD_CMD_TASKBAR_OFF, PICOD_CMD_TASKBAR_APPLY, 0 },
};

static const wchar_t kLatestRelease[] = L"https://api.github.com/repos/Synergy-Tweaks/Pico-releases/releases/latest";
static const wchar_t kVersion[] = L"" PICO_VERSION_STR;

// The Hub sits in <install>\Hub with its Windows App SDK files; the apps sit in <install>.
static std::wstring InstallDir()
{
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    *wcsrchr(p, L'\\') = 0;
    *wcsrchr(p, L'\\') = 0;
    return p;
}

static void LogHub(std::wstring const& text)
{
    wchar_t path[MAX_PATH] = {};
    if (!GetTempPathW(MAX_PATH, path) || wcscat_s(path, L"PicoHub.log") != 0) return;
    HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    const SYSTEMTIME st = [] { SYSTEMTIME t{}; GetLocalTime(&t); return t; }();
    wchar_t line[1024];
    swprintf_s(line, L"%04u-%02u-%02u %02u:%02u:%02u %s\r\n",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, text.c_str());
    DWORD written = 0;
    WriteFile(f, line, DWORD(wcslen(line) * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(f);
    OutputDebugStringW(line);
}

static json::JsonObject Schema(HubApp const& app)
{
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(app.schema), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    const char* data = static_cast<const char*>(LockResource(LoadResource(nullptr, r)));
    return json::JsonObject::Parse(to_hstring(std::string_view(data, SizeofResource(nullptr, r))));
}

static std::wstring SettingsFile(HubApp const& app)
{
    wchar_t path[MAX_PATH];
    ExpandEnvironmentStringsW(Schema(app).GetNamedString(L"file").c_str(), path, MAX_PATH);
    return path;
}

static HWND PicodWindow() { return FindWindowW(PICOSHOT_DAEMON_WINDOW_CLASS, nullptr); }

static LRESULT Picod(WPARAM cmd)
{
    HWND h = PicodWindow();
    DWORD_PTR r = 0;
    if (!h || !SendMessageTimeoutW(h, RegisterWindowMessageW(PICOSHOT_COMMAND_MESSAGE), cmd, 0, SMTO_ABORTIFHUNG, 3000, &r))
        return 0;
    return static_cast<LRESULT>(r);
}

static bool StartPicod()
{
    if (PicodWindow()) return true;
    const std::wstring dir = InstallDir(), exe = dir + L"\\Pico.exe";
    std::wstring cmd = L"\"" + exe + L"\"";
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) return false;
    WaitForInputIdle(pi.hProcess, 5000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return PicodWindow() != nullptr;
}

static bool ReadIni(HubApp const& app, IniDoc* doc)
{
    IniInit(doc);
    const IniLoadResult r = IniLoadFile(doc, SettingsFile(app).c_str());
    return r == INI_OK || r == INI_MISSING;
}

static std::wstring IniValue(IniDoc const& doc, std::wstring const& section, std::wstring const& key, std::wstring const& def)
{
    wchar_t buf[1024];
    return IniGet(&doc, section.c_str(), key.c_str(), buf, _countof(buf)) ? buf : def;
}

static bool AppEnabled(HubApp const& app)
{
    IniDoc doc;
    const bool ok = ReadIni(app, &doc);
    const bool on = ok && IniValue(doc, L"general", L"enabled", L"false") == L"true";
    IniFree(&doc);
    return on;
}

static bool SaveValue(HubApp const& app, std::wstring const& section, std::wstring const& key, std::wstring const& value)
{
    IniDoc doc;
    const std::wstring file = SettingsFile(app);
    bool ok = ReadIni(app, &doc);
    if (ok) {
        CreateDirectoryW(file.substr(0, file.rfind(L'\\')).c_str(), nullptr);
        ok = IniSet(&doc, section.c_str(), key.c_str(), value.c_str()) && IniSaveFile(&doc, file.c_str());
    }
    IniFree(&doc);
    if (ok && app.reload) Picod(app.reload);
    return ok;
}

static bool IsColor(std::wstring const& v)
{
    if (v.size() != 7 || v[0] != L'#') return false;
    for (size_t i = 1; i < 7; ++i)
        if (!iswxdigit(v[i])) return false;
    return true;
}

static bool Newer(std::wstring const& tag, std::wstring const& have)
{
    unsigned a[3]{}, b[3]{};
    swscanf_s(tag.c_str() + (tag.starts_with(L"v") ? 1 : 0), L"%u.%u.%u", &a[0], &a[1], &a[2]);
    swscanf_s(have.c_str(), L"%u.%u.%u", &b[0], &b[1], &b[2]);
    return std::lexicographical_compare(b, b + 3, a, a + 3);
}

static std::wstring ListedHash(std::wstring const& sums, std::wstring const& name)
{
    size_t at = 0;
    while (at < sums.size()) {
        size_t end = sums.find(L'\n', at);
        if (end == std::wstring::npos) end = sums.size();
        std::wstring line = sums.substr(at, end - at);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        const size_t space = line.find(L' '), name0 = line.find_first_not_of(L" *", space);
        if (space == 64 && name0 != std::wstring::npos && line.substr(name0) == name) {
            for (auto& c : line) c = towlower(c);
            return line.substr(0, 64);
        }
        at = end + 1;
    }
    return L"";
}

static std::wstring FileVersion(std::wstring const& path)
{
    DWORD unused = 0, size = GetFileVersionInfoSizeW(path.c_str(), &unused);
    std::vector<BYTE> data(size);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT len = 0;
    if (!size || !GetFileVersionInfoW(path.c_str(), 0, size, data.data()) ||
        !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) || !info)
        return L"not installed";
    wchar_t v[48];
    swprintf_s(v, L"%u.%u.%u", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS), HIWORD(info->dwFileVersionLS));
    return v;
}

static TextBlock MakeText(std::wstring const& s, double size = 14, bool bold = false)
{
    TextBlock t;
    t.Text(s);
    t.FontSize(size);
    t.TextWrapping(TextWrapping::Wrap);
    if (bold) t.FontWeight(Windows::UI::Text::FontWeight{ 600 });
    return t;
}

static Button LinkButton(std::wstring const& label, std::function<void()> click)
{
    Button b;
    b.Content(box_value(label));
    b.Style(Application::Current().Resources().Lookup(box_value(L"CardSecondaryButtonStyle")).as<Style>());
    b.Click([click](IInspectable const&, RoutedEventArgs const&) { click(); });
    return b;
}

static Windows::UI::Color ColorFromBrushResource(wchar_t const* key, Windows::UI::Color fallback)
{
    try {
        if (auto brush = Application::Current().Resources().Lookup(box_value(key)).try_as<SolidColorBrush>()) return brush.Color();
    } catch (...) {
    }
    return fallback;
}

static StackPanel BuildNavLabel(std::wstring const& label, Microsoft::UI::Xaml::Shapes::Ellipse* dot)
{
    StackPanel row;
    row.Orientation(Orientation::Horizontal);
    row.Spacing(8);
    TextBlock text;
    text.Text(label);
    text.VerticalAlignment(VerticalAlignment::Center);
    Microsoft::UI::Xaml::Shapes::Ellipse e;
    e.Width(8);
    e.Height(8);
    e.Fill(SolidColorBrush{ ColorFromBrushResource(L"TextFillColorDisabledBrush", Windows::UI::Colors::Gray()) });
    e.VerticalAlignment(VerticalAlignment::Center);
    row.Children().Append(text);
    row.Children().Append(e);
    *dot = e;
    return row;
}

static Windows::Foundation::TimeSpan Ms(int ms)
{
    return std::chrono::milliseconds(ms);
}

namespace winrt::PicoHub::implementation
{
    MainWindow::MainWindow()
    {
        InitializeComponent();
        AppWindow().Resize({ 1060, 780 });
        try { SystemBackdrop(Media::MicaBackdrop()); } catch (...) {}
        try { m_reduceMotion = !Windows::UI::ViewManagement::UISettings().AnimationsEnabled(); } catch (...) {}

        InitializeTitleBar();
        PicoStartNavItem().Content(BuildNavLabel(L"PicoStart", &m_picoStartDot));
        PicoShotNavItem().Content(BuildNavLabel(L"PicoShot", &m_picoShotDot));
        PicoBarNavItem().Content(BuildNavLabel(L"PicoBar", &m_picoTaskbarDot));

        Nav().SelectionChanged([this](NavigationView const&, NavigationViewSelectionChangedEventArgs const& e) {
            if (auto item = e.SelectedItem().try_as<NavigationViewItem>()) ShowPage(unbox_value<hstring>(item.Tag()).c_str());
        });
        SizeChanged([this](IInspectable const&, WindowSizeChangedEventArgs const&) {
            if (m_page != L"home" || m_refreshing || HomeColumns() == m_homeColumns) return;
            m_resizing = true;   // no entrance animation on a relayout
            ShowPage(m_page);
            m_resizing = false;
        });
        RootGrid().ActualThemeChanged([this](FrameworkElement const&, IInspectable const&) { UpdateTitleBarVisuals(); });

        auto pickStartPage = [this](Windows::Foundation::Collections::IVector<IInspectable> const& items) {
            for (auto const& o : items) {
                auto item = o.as<NavigationViewItem>();
                if (unbox_value<hstring>(item.Tag()) == g_startPage) {
                    Nav().SelectedItem(item);
                    return true;
                }
            }
            return false;
        };
        if (!pickStartPage(Nav().MenuItems())) pickStartPage(Nav().FooterMenuItems());
        if (!Nav().SelectedItem()) Nav().SelectedItem(HomeNavItem());
    }

    void MainWindow::InitializeTitleBar()
    {
        ExtendsContentIntoTitleBar(true);
        SetTitleBar(TitleBarDragRegion());
        UpdateTitleBarInsets();
        UpdateTitleBarVisuals();
        Activated([this](IInspectable const&, WindowActivatedEventArgs const&) { UpdateTitleBarVisuals(); });
        AppWindow().Changed([this](Microsoft::UI::Windowing::AppWindow const&, Microsoft::UI::Windowing::AppWindowChangedEventArgs const&) {
            UpdateTitleBarInsets();
        });
    }

    void MainWindow::UpdateTitleBarInsets()
    {
        const auto titleBar = AppWindow().TitleBar();
        TitleBarLeftInsetColumn().Width(GridLengthHelper::FromValueAndType(titleBar.LeftInset(), GridUnitType::Pixel));
        TitleBarRightInsetColumn().Width(GridLengthHelper::FromValueAndType(titleBar.RightInset(), GridUnitType::Pixel));
    }

    void MainWindow::UpdateTitleBarVisuals()
    {
        const auto titleBar = AppWindow().TitleBar();
        titleBar.ExtendsContentIntoTitleBar(true);
        titleBar.ButtonBackgroundColor(Windows::UI::Colors::Transparent());
        titleBar.ButtonInactiveBackgroundColor(Windows::UI::Colors::Transparent());
        titleBar.ButtonForegroundColor(ColorFromBrushResource(L"TextFillColorPrimaryBrush", Windows::UI::Colors::White()));
        titleBar.ButtonInactiveForegroundColor(ColorFromBrushResource(L"TextFillColorSecondaryBrush", Windows::UI::Colors::Gray()));
    }

    int MainWindow::HomeColumns()
    {
        const double w = std::max(Body().ActualWidth(), Bounds().Width - 320.0);
        if (w >= 1080.0) return 3;
        if (w >= 760.0) return 2;
        return 1;
    }

    MainWindow::ToolRuntimeState MainWindow::GetToolRuntimeState(HubApp const& app, LRESULT status) const
    {
        ToolRuntimeState state;
        state.enabled = AppEnabled(app);
        state.kind = state.enabled ? StatusKind::Running : StatusKind::Off;
        state.statusText = state.enabled ? L"Running." : L"Off.";
        if (!state.enabled) return state;

        if (!status) {
            state.kind = StatusKind::Warning;
            state.statusText = L"On, but not running.";
            return state;
        }
        if (app.on == PICOD_CMD_START_ON) {
            if (!(status & PICOD_STATUS_START_RUNNING)) {
                state.kind = StatusKind::Warning;
                state.statusText = L"On, but not running.";
            }
        } else if (app.on == PICOSHOT_CMD_ENABLE) {
            if (status & PICOSHOT_STATUS_HOTKEY_ACTIVE) {
                state.statusText = L"Ready: the capture hotkey is armed.";
            } else {
                state.kind = StatusKind::Warning;
                state.statusText = L"On, but the hotkey is not armed (error " + std::to_wstring(PICOSHOT_STATUS_ERROR(status)) + L").";
            }
        }
        return state;
    }

    void MainWindow::UpdateNavigationIndicators(LRESULT status)
    {
        auto setDot = [](Microsoft::UI::Xaml::Shapes::Ellipse const& dot, StatusKind kind) {
            if (!dot) return;
            const wchar_t* key = kind == StatusKind::Running ? L"SystemFillColorSuccessBrush"
                                : kind == StatusKind::Warning ? L"SystemFillColorCautionBrush"
                                                              : L"TextFillColorDisabledBrush";
            dot.Fill(SolidColorBrush{ ColorFromBrushResource(key, Windows::UI::Colors::Gray()) });
        };
        setDot(m_picoStartDot, GetToolRuntimeState(kApps[0], status).kind);
        setDot(m_picoShotDot, GetToolRuntimeState(kApps[1], status).kind);
        setDot(m_picoTaskbarDot, GetToolRuntimeState(kApps[2], status).kind);
    }

    Grid MainWindow::BuildPageHeader(std::wstring const& title, std::wstring const& subtitle, bool withRefreshButton)
    {
        Grid header;
        header.Margin({ 0, 0, 0, 8 });
        header.ColumnDefinitions().Append(ColumnDefinition());
        ColumnDefinition right;
        right.Width(GridLengthHelper::Auto());
        header.ColumnDefinitions().Append(right);

        StackPanel text;
        text.Spacing(6);
        TextBlock h;
        h.Style(Application::Current().Resources().Lookup(box_value(L"PageTitleTextStyle")).as<Style>());
        h.Text(title);
        TextBlock sub;
        sub.Style(Application::Current().Resources().Lookup(box_value(L"BodySecondaryTextStyle")).as<Style>());
        sub.Text(subtitle);
        text.Children().Append(h);
        text.Children().Append(sub);
        header.Children().Append(text);

        if (withRefreshButton) {
            Button refresh;
            ToolTipService::SetToolTip(refresh, box_value(L"Refresh statuses"));
            Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(refresh, L"Refresh");
            StackPanel content;
            content.Orientation(Orientation::Horizontal);
            content.Spacing(8);
            if (m_refreshing) {
                ProgressRing ring;
                ring.IsActive(true);
                ring.Width(14);
                ring.Height(14);
                content.Children().Append(ring);
            } else {
                FontIcon icon;
                icon.Glyph(L"\uE72C");
                icon.FontSize(14);
                content.Children().Append(icon);
            }
            content.Children().Append(MakeText(m_refreshing ? L"Refreshing..." : L"Refresh", 13));
            refresh.Content(content);
            refresh.IsEnabled(!m_refreshing);
            refresh.Style(Application::Current().Resources().Lookup(box_value(L"CardSecondaryButtonStyle")).as<Style>());
            refresh.Click([this](IInspectable const&, RoutedEventArgs const&) {
                if (m_refreshing) return;
                m_refreshing = true;
                ShowPage(m_page);
                auto weak = get_weak();
                auto d = DispatcherQueue();
                d.TryEnqueue([weak]() {
                    if (auto self = weak.get()) {
                        self->m_refreshing = false;
                        self->ShowPage(self->m_page);
                    }
                });
            });
            Grid::SetColumn(refresh, 1);
            refresh.VerticalAlignment(VerticalAlignment::Top);
            header.Children().Append(refresh);
        }
        return header;
    }

    Border MainWindow::BuildStatusPill(std::wstring const& text, StatusKind kind, std::wstring const& automationName)
    {
        Border pill;
        pill.Style(Application::Current().Resources().Lookup(box_value(L"StatusPillStyle")).as<Style>());
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(pill, automationName);
        StackPanel row;
        row.Orientation(Orientation::Horizontal);
        row.Spacing(8);
        Microsoft::UI::Xaml::Shapes::Ellipse dot;
        dot.Width(8);
        dot.Height(8);
        const wchar_t* key = kind == StatusKind::Running ? L"SystemFillColorSuccessBrush"
                            : kind == StatusKind::Warning ? L"SystemFillColorCautionBrush"
                                                          : L"TextFillColorDisabledBrush";
        dot.Fill(SolidColorBrush{ ColorFromBrushResource(key, Windows::UI::Colors::Gray()) });
        TextBlock label;
        label.Text(text);
        label.Style(Application::Current().Resources().Lookup(box_value(L"BodySecondaryTextStyle")).as<Style>());
        row.Children().Append(dot);
        row.Children().Append(label);
        pill.Child(row);
        return pill;
    }

    void MainWindow::AddCardEntranceAnimation(FrameworkElement const& card, int index) const
    {
        if (m_reduceMotion || m_resizing || !card) return;
        card.Opacity(0);
        TranslateTransform t;
        t.Y(8);
        card.RenderTransform(t);

        Storyboard sb;
        DoubleAnimation fade;
        fade.From(0.0);
        fade.To(1.0);
        const auto duration = DurationHelper::FromTimeSpan(Ms(180));
        fade.Duration(duration);
        fade.BeginTime(Ms(index * 40));
        Storyboard::SetTarget(fade, card);
        Storyboard::SetTargetProperty(fade, L"Opacity");

        DoubleAnimation slide;
        slide.From(8.0);
        slide.To(0.0);
        slide.Duration(duration);
        slide.BeginTime(Ms(index * 40));
        Storyboard::SetTarget(slide, card);
        Storyboard::SetTargetProperty(slide, L"(UIElement.RenderTransform).(TranslateTransform.Y)");

        sb.Children().Append(fade);
        sb.Children().Append(slide);
        sb.Begin();
    }

    void MainWindow::ShowInfoBar(InfoBarSeverity severity, std::wstring const& text, std::function<void()> retry)
    {
        m_infoBarRetry = std::move(retry);
        GlobalInfoBar().Severity(severity);
        GlobalInfoBar().Message(text);
        if (m_infoBarRetry) {
            Button action;
            action.Content(box_value(L"Retry"));
            action.Click([this](IInspectable const&, RoutedEventArgs const&) {
                if (!m_infoBarRetry) return;
                auto retry = m_infoBarRetry;
                retry();
            });
            GlobalInfoBar().ActionButton(action);
        } else {
            GlobalInfoBar().ActionButton(nullptr);
        }
        GlobalInfoBar().IsOpen(true);
    }

    void MainWindow::ShowPage(std::wstring const& id)
    {
        m_page = id;
        Body().Children().Clear();
        const LRESULT status = Picod(PICOSHOT_CMD_GET_STATUS);
        UpdateNavigationIndicators(status);
        TitleBarStateText().Text(status ? L"Connected" : L"Not connected");
        if (id == L"home") return ShowHome();
        if (id == L"about") return ShowAbout();
        for (auto const& app : kApps)
            if (id == app.id) return ShowApp(app);
    }

    UIElement MainWindow::EnabledSwitch(HubApp const& app)
    {
        ToggleSwitch ts;
        if (GetFileAttributesW((InstallDir() + L"\\" + app.exe).c_str()) == INVALID_FILE_ATTRIBUTES) {
            ts.OffContent(box_value(L"Not installed. Run PicoSetup.exe again to add it."));
            ts.IsEnabled(false);
            return ts;
        }
        ts.IsOn(AppEnabled(app));
        ts.OnContent(box_value(L""));
        ts.OffContent(box_value(L""));
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(ts, hstring(std::wstring(L"Enable ") + app.name));
        ts.Toggled([this, &app, reverting = std::make_shared<bool>(false)](IInspectable const& s, RoutedEventArgs const&) {
            if (*reverting) return;   // IsOn below fires Toggled again
            const bool on = s.as<ToggleSwitch>().IsOn();
            if (!StartPicod() || !Picod(on ? app.on : app.off)) {
                *reverting = true;
                s.as<ToggleSwitch>().IsOn(!on);
                *reverting = false;
                ShowInfoBar(InfoBarSeverity::Error, L"Pico is not running. Pico.exe could not be started from " + InstallDir() + L".");
            } else {
                ShowPage(m_page);
            }
        });
        return ts;
    }

    void MainWindow::ShowHome()
    {
        auto body = Body().Children();
        const LRESULT status = Picod(PICOSHOT_CMD_GET_STATUS);
        int active = 0;
        for (auto const& app : kApps) if (AppEnabled(app)) active++;
        std::wstring headerText = !status ? L"Pico is not running. Turning an app on starts it."
                                  : active == 3 ? L"All systems running"
                                                : std::to_wstring(active) + L" of 3 tools active";
        body.Append(BuildPageHeader(L"Pico", headerText, true));

        if (!status) {
            Button start = LinkButton(L"Start Pico", [this] {
                StartPicod();
                ShowPage(m_page);
            });
            body.Append(start);
        }

        Grid cards;
        cards.ColumnSpacing(16);
        cards.RowSpacing(16);
        cards.HorizontalAlignment(HorizontalAlignment::Stretch);
        const int columns = m_homeColumns = HomeColumns();
        for (int i = 0; i < columns; ++i) {
            ColumnDefinition c;
            c.Width(GridLengthHelper::FromValueAndType(1.0, GridUnitType::Star));
            cards.ColumnDefinitions().Append(c);
        }

        int i = 0;
        for (auto const& app : kApps) {
            const auto schema = Schema(app);
            const auto runtime = GetToolRuntimeState(app, status);
            Border card;
            card.Style(Application::Current().Resources().Lookup(box_value(L"CardBorderStyle")).as<Style>());
            card.MinHeight(254);

            Grid layout;
            layout.RowDefinitions().Append(RowDefinition());
            layout.RowDefinitions().Append(RowDefinition());
            RowDefinition stretch;
            stretch.Height(GridLengthHelper::FromValueAndType(1.0, GridUnitType::Star));
            layout.RowDefinitions().Append(stretch);
            layout.RowDefinitions().Append(RowDefinition());

            Grid top;
            top.ColumnDefinitions().Append(ColumnDefinition());
            ColumnDefinition autoCol;
            autoCol.Width(GridLengthHelper::Auto());
            top.ColumnDefinitions().Append(autoCol);
            Border iconTile;
            iconTile.Style(Application::Current().Resources().Lookup(box_value(L"ToolIconTileStyle")).as<Style>());
            FontIcon icon;
            icon.FontSize(16);
            icon.HorizontalAlignment(HorizontalAlignment::Center);
            icon.VerticalAlignment(VerticalAlignment::Center);
            icon.Glyph(app.id == std::wstring(L"picostart") ? L"\uE8D6" : app.id == std::wstring(L"picoshot") ? L"\uE7A8" : L"\uE792");
            iconTile.Child(icon);
            top.Children().Append(iconTile);
            auto toggle = EnabledSwitch(app).as<ToggleSwitch>();
            Grid::SetColumn(toggle, 1);
            top.Children().Append(toggle);
            layout.Children().Append(top);

            StackPanel text;
            text.Margin({ 0, 12, 0, 0 });
            text.Spacing(8);
            TextBlock name;
            name.Text(app.name);
            name.Style(Application::Current().Resources().Lookup(box_value(L"CardTitleTextStyle")).as<Style>());
            std::wstring description = schema.GetNamedString(L"description").c_str();
            if (app.id == std::wstring(L"picoshot")) {
                const size_t p = description.find(L" Every key: docs/SETTINGS.md.");
                if (p != std::wstring::npos) description.erase(p);
            }
            TextBlock desc;
            desc.Text(description);
            desc.MaxLines(2);
            desc.TextTrimming(TextTrimming::CharacterEllipsis);
            desc.Style(Application::Current().Resources().Lookup(box_value(L"BodySecondaryTextStyle")).as<Style>());
            ToolTipService::SetToolTip(desc, box_value(description));
            text.Children().Append(name);
            text.Children().Append(desc);
            Grid::SetRow(text, 1);
            layout.Children().Append(text);

            StackPanel bottom;
            bottom.VerticalAlignment(VerticalAlignment::Bottom);
            bottom.Spacing(8);
            bottom.Children().Append(BuildStatusPill(runtime.statusText, runtime.kind, std::wstring(app.name) + L" status"));

            if (app.id == std::wstring(L"picoshot")) {
                HyperlinkButton viewSettings;
                viewSettings.Content(box_value(L"View all settings"));
                viewSettings.Click([](IInspectable const&, RoutedEventArgs const&) {
                    const std::wstring doc = InstallDir() + L"\\docs\\SETTINGS.md";
                    ShellExecuteW(nullptr, L"open", doc.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                });
                Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(viewSettings, L"View all PicoShot settings");
                bottom.Children().Append(viewSettings);
            }
            if (app.id == std::wstring(L"picobar")) {
                StackPanel hint;
                hint.Orientation(Orientation::Horizontal);
                hint.Spacing(6);
                FontIcon info;
                info.Glyph(L"\uE946");
                info.FontSize(12);
                TextBlock t;
                t.Text(L"Turning it off restores Windows' look after Explorer restarts or you sign out.");
                t.Style(Application::Current().Resources().Lookup(box_value(L"BodySecondaryTextStyle")).as<Style>());
                hint.Children().Append(info);
                hint.Children().Append(t);
                bottom.Children().Append(hint);
            }

            const HubApp* p = &app;
            Button settings = LinkButton(L"Settings", [this, p] {
                for (auto const& o : Nav().MenuItems())
                    if (unbox_value<hstring>(o.as<NavigationViewItem>().Tag()) == p->id) Nav().SelectedItem(o);
            });
            Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(settings, hstring(std::wstring(L"Open ") + app.name + L" settings"));
            bottom.Children().Append(settings);
            Grid::SetRow(bottom, 3);
            layout.Children().Append(bottom);

            text.Opacity(runtime.enabled ? 1.0 : 0.65);
            iconTile.Opacity(runtime.enabled ? 1.0 : 0.55);
            bottom.Opacity(runtime.enabled ? 1.0 : 0.7);
            card.Child(layout);
            Grid::SetColumn(card, i % columns);
            Grid::SetRow(card, i / columns);
            cards.Children().Append(card);
            AddCardEntranceAnimation(card, i);
            ++i;
        }
        body.Append(cards);
    }

    void MainWindow::AddExplorerCard(Panel const& body)
    {
        Border card;
        card.Style(Application::Current().Resources().Lookup(box_value(L"CardBorderStyle")).as<Style>());
        StackPanel content;
        content.Spacing(10);
        content.Children().Append(MakeText(L"Explorer", 20, true));
        auto desc = MakeText(L"Restarts Windows Explorer to apply taskbar changes immediately.");
        desc.Style(Application::Current().Resources().Lookup(box_value(L"BodySecondaryTextStyle")).as<Style>());
        content.Children().Append(desc);

        Button restart;
        restart.Style(Application::Current().Resources().Lookup(box_value(L"CardSecondaryButtonStyle")).as<Style>());
        ToolTipService::SetToolTip(restart, box_value(L"Restart taskbar, desktop and File Explorer windows."));
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(restart, L"Restart Windows Explorer");
        SetRestartButtonVisualState(restart, false);
        restart.Click([this, restart](IInspectable const&, RoutedEventArgs const&) { RestartExplorerAsync(restart); });
        content.Children().Append(restart);
        card.Child(content);
        body.Children().Append(card);
    }

    void MainWindow::SetRestartButtonVisualState(Button const& button, bool restarting)
    {
        button.IsEnabled(!restarting);
        StackPanel row;
        row.Orientation(Orientation::Horizontal);
        row.Spacing(8);
        if (restarting) {
            ProgressRing ring;
            ring.Width(14);
            ring.Height(14);
            ring.IsActive(true);
            row.Children().Append(ring);
            row.Children().Append(MakeText(L"Restarting...", 13));
        } else {
            FontIcon icon;
            icon.Glyph(L"\uE777");
            icon.FontSize(14);
            row.Children().Append(icon);
            row.Children().Append(MakeText(L"Restart Explorer", 13));
        }
        button.Content(row);
    }

    fire_and_forget MainWindow::RestartExplorerAsync(Button button)
    {
        auto lifetime = get_strong();
        winrt::apartment_context uiThread;
        if (m_restartingExplorer) co_return;
        ContentDialog ask;
        ask.XamlRoot(Content().XamlRoot());
        ask.Title(box_value(L"Restart Explorer?"));
        ask.Content(box_value(L"The taskbar, desktop and open File Explorer windows will close and reload for a few seconds. Your other apps are not affected."));
        ask.PrimaryButtonText(L"Restart");
        ask.CloseButtonText(L"Cancel");
        ask.DefaultButton(ContentDialogButton::Primary);
        if (co_await ask.ShowAsync() != ContentDialogResult::Primary) co_return;

        m_restartingExplorer = true;
        SetRestartButtonVisualState(button, true);
        LogHub(L"restart explorer requested");
        ExplorerRestartResult result{};
        try {
            co_await resume_background();
            result = ExplorerService::RestartForCurrentSession();
            co_await uiThread;
            if (result.ok) {
                ShowInfoBar(InfoBarSeverity::Success, L"Explorer restarted.");
                LogHub(L"restart explorer succeeded");
            } else {
                LogHub(L"restart explorer failed: " + result.message);
                auto weak = get_weak();
                ShowInfoBar(InfoBarSeverity::Error, result.message, [weak, button]() {
                    if (auto self = weak.get()) self->RestartExplorerAsync(button);
                });
            }
        } catch (hresult_error const& e) {
            const std::wstring msg = L"Explorer restart failed: " + std::wstring(e.message().c_str());
            LogHub(msg);
            ShowInfoBar(InfoBarSeverity::Error, msg);
        }
        SetRestartButtonVisualState(button, false);
        m_restartingExplorer = false;
        button.Focus(FocusState::Programmatic);
    }

    void MainWindow::ShowApp(HubApp const& app)
    {
        auto body = Body().Children();
        const auto schema = Schema(app);
        body.Append(BuildPageHeader(app.name, schema.GetNamedString(L"description").c_str(), false));
        body.Append(EnabledSwitch(app));

        if (app.settings) {
            const HubApp* p = &app;
            Button open = LinkButton(L"Open " + std::wstring(app.name) + L" settings", [p] { Picod(p->settings); });
            open.IsEnabled(AppEnabled(app) && PicodWindow());
            body.Append(open);
            if (!open.IsEnabled()) body.Append(MakeText(L"Turn it on to open its settings."));
            return;
        }

        IniDoc doc;
        if (!ReadIni(app, &doc)) {
            body.Append(MakeText(L"settings.ini could not be read, so it is not changed here. Fix or delete it: " + SettingsFile(app)));
            IniFree(&doc);
            return;
        }

        for (auto const& g : schema.GetNamedArray(L"groups")) {
            const auto group = g.GetObject();
            Border card;
            card.Style(Application::Current().Resources().Lookup(box_value(L"CardBorderStyle")).as<Style>());
            StackPanel stack;
            stack.Spacing(10);
            stack.Children().Append(MakeText(group.GetNamedString(L"title").c_str(), 20, true));
            if (group.HasKey(L"description")) {
                auto desc = MakeText(group.GetNamedString(L"description").c_str());
                desc.Style(Application::Current().Resources().Lookup(box_value(L"BodySecondaryTextStyle")).as<Style>());
                stack.Children().Append(desc);
            }
            for (auto const& i : group.GetNamedArray(L"items")) {
                const auto item = i.GetObject();
                auto control = Setting(app, item, IniValue(doc, item.GetNamedString(L"section").c_str(),
                                                           item.GetNamedString(L"key").c_str(),
                                                           item.GetNamedString(L"default").c_str()));
                if (auto fe = control.try_as<FrameworkElement>()) fe.Margin({ 0, 4, 0, 0 });
                stack.Children().Append(control);
            }
            card.Child(stack);
            body.Append(card);
        }
        IniFree(&doc);

        if (std::wstring(app.id) == L"picobar") AddExplorerCard(Body());

        const std::wstring file = SettingsFile(app);
        body.Append(LinkButton(L"Open settings.ini", [file] {
            ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }));
    }

    UIElement MainWindow::Setting(HubApp const& app, json::JsonObject const& item, std::wstring const& current)
    {
        const HubApp* p = &app;
        const std::wstring section = item.GetNamedString(L"section").c_str(), key = item.GetNamedString(L"key").c_str();
        const std::wstring type = item.GetNamedString(L"type").c_str();
        const auto label = box_value(item.GetNamedString(L"label"));
        auto save = [this, p, section, key](std::wstring const& v) {
            if (!SaveValue(*p, section, key, v)) {
                ShowInfoBar(InfoBarSeverity::Warning, L"The setting could not be saved.");
                return false;
            }
            return true;
        };

        if (type == L"bool") {
            ToggleSwitch ts;
            ts.Header(label);
            ts.IsOn(current == L"true");
            Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(ts, item.GetNamedString(L"label"));
            ts.Toggled([save](IInspectable const& s, RoutedEventArgs const&) { save(s.as<ToggleSwitch>().IsOn() ? L"true" : L"false"); });
            return ts;
        }
        if (type == L"choice") {
            ComboBox cb;
            cb.Header(label);
            cb.MinWidth(260);
            std::vector<std::wstring> values;
            for (auto const& c : item.GetNamedArray(L"choices")) {
                const auto pair = c.GetArray();
                values.push_back(pair.GetStringAt(0).c_str());
                cb.Items().Append(box_value(pair.GetStringAt(1)));
                if (values.back() == current) cb.SelectedIndex(int32_t(values.size() - 1));
            }
            if (cb.SelectedIndex() < 0) {
                values.push_back(current);
                cb.Items().Append(box_value(current));
                cb.SelectedIndex(int32_t(values.size() - 1));
            }
            cb.SelectionChanged([save, values](IInspectable const& s, SelectionChangedEventArgs const&) {
                const int i = s.as<ComboBox>().SelectedIndex();
                if (i >= 0) save(values[size_t(i)]);
            });
            Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(cb, item.GetNamedString(L"label"));
            return cb;
        }
        if (type == L"int") {
            NumberBox nb;
            nb.Header(label);
            nb.MinWidth(260);
            nb.HorizontalAlignment(HorizontalAlignment::Left);
            nb.Minimum(item.GetNamedNumber(L"min"));
            nb.Maximum(item.GetNamedNumber(L"max"));
            nb.SpinButtonPlacementMode(NumberBoxSpinButtonPlacementMode::Inline);
            nb.Value(_wtoi(current.c_str()));
            nb.ValueChanged([save](NumberBox const&, NumberBoxValueChangedEventArgs const& e) {
                if (!std::isnan(e.NewValue())) save(std::to_wstring(int(std::lround(e.NewValue()))));
            });
            Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(nb, item.GetNamedString(L"label"));
            return nb;
        }

        TextBox tb;
        tb.Header(label);
        tb.MinWidth(260);
        tb.HorizontalAlignment(HorizontalAlignment::Left);
        tb.Text(current);
        const bool color = type == L"color";
        if (color) tb.PlaceholderText(L"#RRGGBB");
        auto last = std::make_shared<std::wstring>(current);
        tb.LostFocus([save, color, last](IInspectable const& s, RoutedEventArgs const&) {
            auto box = s.as<TextBox>();
            std::wstring v = box.Text().c_str();
            if (v == *last) return;
            if (color && !IsColor(v)) return box.Text(*last);
            if (save(v)) *last = v;
        });
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(tb, item.GetNamedString(L"label"));
        return tb;
    }

    void MainWindow::ShowAbout()
    {
        auto body = Body().Children();
        body.Append(BuildPageHeader(L"About and updates", L"Installed versions and release checks.", false));

        Border card;
        card.Style(Application::Current().Resources().Lookup(box_value(L"CardBorderStyle")).as<Style>());
        StackPanel info;
        info.Spacing(8);
        info.Children().Append(MakeText(L"Made by neonekki"));
        const std::wstring dir = InstallDir();
        info.Children().Append(MakeText(L"Installed in " + dir));
        wchar_t hub[MAX_PATH];
        GetModuleFileNameW(nullptr, hub, MAX_PATH);
        info.Children().Append(MakeText(L"Pico Hub " + FileVersion(hub)));
        info.Children().Append(MakeText(L"Picod " + FileVersion(dir + L"\\Pico.exe")));
        for (auto const& app : kApps) info.Children().Append(MakeText(std::wstring(app.name) + L" " + FileVersion(dir + L"\\" + app.exe)));
        TextBlock status = MakeText(L"");
        Button check = LinkButton(L"Check for updates", [this, status] { CheckUpdates(status); });
        info.Children().Append(check);
        info.Children().Append(status);
        card.Child(info);
        body.Append(card);
    }

    fire_and_forget MainWindow::CheckUpdates(TextBlock status)
    {
        auto lifetime = get_strong();
        namespace http = Windows::Web::Http;
        using Windows::Foundation::Uri;
        status.Text(L"Checking...");
        try {
            http::HttpClient client;
            client.DefaultRequestHeaders().UserAgent().ParseAdd(hstring(L"PicoHub/") + kVersion);
            client.DefaultRequestHeaders().Accept().ParseAdd(L"application/vnd.github+json");
            const auto release = json::JsonObject::Parse(co_await client.GetStringAsync(Uri{ kLatestRelease }));
            const std::wstring tag = release.GetNamedString(L"tag_name").c_str();
            if (!Newer(tag, kVersion)) {
                status.Text(L"Pico " + std::wstring(kVersion) + L" is the latest version.");
                co_return;
            }
            hstring exeUrl, sumsUrl;
            for (auto const& a : release.GetNamedArray(L"assets")) {
                const auto asset = a.GetObject();
                if (asset.GetNamedString(L"name") == L"PicoSetup.exe") exeUrl = asset.GetNamedString(L"browser_download_url");
                if (asset.GetNamedString(L"name") == L"SHA256SUMS.txt") sumsUrl = asset.GetNamedString(L"browser_download_url");
            }
            if (exeUrl.empty() || sumsUrl.empty()) {
                status.Text(L"Release " + tag + L" has no PicoSetup.exe or SHA256SUMS.txt.");
                co_return;
            }

            ContentDialog ask;
            ask.XamlRoot(Content().XamlRoot());
            ask.Title(box_value(L"Pico " + tag + L" is available"));
            ScrollViewer notes;
            notes.MaxHeight(320);
            notes.Content(MakeText(release.GetNamedString(L"body", L"").c_str()));
            ask.Content(notes);
            ask.PrimaryButtonText(L"Install");
            ask.CloseButtonText(L"Not now");
            ask.DefaultButton(ContentDialogButton::Primary);
            if (co_await ask.ShowAsync() != ContentDialogResult::Primary) {
                status.Text(L"");
                co_return;
            }

            status.Text(L"Downloading " + tag + L"...");
            const std::wstring sums = (co_await client.GetStringAsync(Uri{ sumsUrl })).c_str();
            const auto exe = co_await client.GetBufferAsync(Uri{ exeUrl });
            namespace crypto = Windows::Security::Cryptography;
            const auto sha = crypto::Core::HashAlgorithmProvider::OpenAlgorithm(crypto::Core::HashAlgorithmNames::Sha256());
            const std::wstring got = crypto::CryptographicBuffer::EncodeToHexString(sha.HashData(exe)).c_str();
            const std::wstring want = ListedHash(sums, L"PicoSetup.exe");
            if (want.empty() || _wcsicmp(got.c_str(), want.c_str())) {
                status.Text(L"The download does not match its SHA256 in SHA256SUMS.txt. Nothing was installed.");
                co_return;
            }

            wchar_t temp[MAX_PATH];
            GetTempPathW(MAX_PATH, temp);
            const std::wstring dir = std::wstring(temp) + L"PicoUpdate", path = dir + L"\\PicoSetup.exe";
            CreateDirectoryW(dir.c_str(), nullptr);
            com_array<uint8_t> bytes;
            crypto::CryptographicBuffer::CopyToByteArray(exe, bytes);
            HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            DWORD wrote = 0;
            const bool saved = f != INVALID_HANDLE_VALUE && WriteFile(f, bytes.data(), DWORD(bytes.size()), &wrote, nullptr) && wrote == bytes.size();
            if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
            if (!saved) {
                status.Text(L"Could not save the installer to " + path + L".");
                co_return;
            }
            SHELLEXECUTEINFOW sei{ sizeof sei };
            sei.lpVerb = L"runas";
            sei.lpFile = path.c_str();
            sei.lpParameters = L"/SILENT /SUPPRESSMSGBOXES /NORESTART /update";   // Inno Setup: progress only, no questions
            sei.nShow = SW_SHOWNORMAL;
            status.Text(ShellExecuteExW(&sei) ? L"Installing. The Hub closes and opens again when it is done."
                                              : L"The update needs admin rights and was not installed.");
        } catch (hresult_error const& e) {
            status.Text(L"Could not check for updates: " + std::wstring(e.message().c_str()));
        }
    }
}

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
#include "resource.h"
#include "../installer/version.h"
#include "ini.h"
#include "../apps/picoshot/src/common/protocol.h"

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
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

// The Hub sits in <install>\Hub with its Windows App SDK files; the apps sit in <install>.
static std::wstring InstallDir()
{
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    *wcsrchr(p, L'\\') = 0;
    *wcsrchr(p, L'\\') = 0;
    return p;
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

// ---- Picod ----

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
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) return false;
    WaitForInputIdle(pi.hProcess, 5000);   // returns once Picod's window exists and its loop runs
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return PicodWindow() != nullptr;
}

// ---- settings.ini ----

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

// Writes one value. An unreadable file is left alone, so a hand-edited file is never lost.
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
    if (ok && app.reload) Picod(app.reload);   // nothing to tell when Picod is not running
    return ok;
}

static bool IsColor(std::wstring const& v)
{
    if (v.size() != 7 || v[0] != L'#') return false;
    for (size_t i = 1; i < 7; ++i)
        if (!iswxdigit(v[i])) return false;
    return true;
}

// ---- updates ----
// The latest release of the public releases repo: PicoSetup.exe and SHA256SUMS.txt, tagged v<version>.
static const wchar_t kLatestRelease[] = L"https://api.github.com/repos/Synergy-Tweaks/Pico-releases/releases/latest";
static const wchar_t kVersion[] = L"" PICO_VERSION_STR;

static bool Newer(std::wstring const& tag, std::wstring const& have)
{
    unsigned a[3]{}, b[3]{};
    swscanf_s(tag.c_str() + (tag.starts_with(L"v") ? 1 : 0), L"%u.%u.%u", &a[0], &a[1], &a[2]);
    swscanf_s(have.c_str(), L"%u.%u.%u", &b[0], &b[1], &b[2]);
    return std::lexicographical_compare(b, b + 3, a, a + 3);
}

// SHA256SUMS.txt lines are "<hex>  <file name>", as sha256sum writes them.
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

// ---- small XAML helpers ----

static TextBlock Text(std::wstring const& s, double size = 14, bool bold = false)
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
    b.Click([click](IInspectable const&, RoutedEventArgs const&) { click(); });
    return b;
}

namespace winrt::PicoHub::implementation
{
    MainWindow::MainWindow()
    {
        InitializeComponent();
        AppWindow().Resize({ 980, 760 });
        try { SystemBackdrop(Media::MicaBackdrop()); } catch (...) {}   // Windows 10 has no Mica

        Nav().SelectionChanged([this](NavigationView const&, NavigationViewSelectionChangedEventArgs const& e) {
            if (auto item = e.SelectedItem().try_as<NavigationViewItem>())
                ShowPage(unbox_value<hstring>(item.Tag()).c_str());
        });
        for (auto const& o : Nav().MenuItems()) {
            auto item = o.as<NavigationViewItem>();
            if (unbox_value<hstring>(item.Tag()) == g_startPage) Nav().SelectedItem(item);
        }
        if (!Nav().SelectedItem()) Nav().SelectedItem(Nav().MenuItems().GetAt(0));
    }

    void MainWindow::ShowPage(std::wstring const& id)
    {
        m_page = id;
        Body().Children().Clear();
        if (id == L"home") return ShowHome();
        if (id == L"about") return ShowAbout();
        for (auto const& app : kApps)
            if (id == app.id) return ShowApp(app);
    }

    // On/off goes through Picod: PicoStart turns the stock Start menu off and on itself (with an
    // admin prompt), and Picod starts and stops the apps. Picod is started for it if needed.
    UIElement MainWindow::EnabledSwitch(HubApp const& app)
    {
        ToggleSwitch ts;
        if (GetFileAttributesW((InstallDir() + L"\\" + app.exe).c_str()) == INVALID_FILE_ATTRIBUTES) {
            ts.OffContent(box_value(L"Not installed. Run PicoSetup.exe again to add it."));
            ts.IsEnabled(false);
            return ts;
        }
        ts.IsOn(AppEnabled(app));
        ts.Toggled([this, &app](IInspectable const& s, RoutedEventArgs const&) {
            const bool on = s.as<ToggleSwitch>().IsOn();
            if (!StartPicod() || !Picod(on ? app.on : app.off)) {
                ContentDialog d;
                d.XamlRoot(Content().XamlRoot());
                d.Title(box_value(L"Pico is not running"));
                d.Content(box_value(L"Picod could not be started from " + InstallDir() + L"."));
                d.CloseButtonText(L"OK");
                d.ShowAsync();
            }
        });
        return ts;
    }

    void MainWindow::ShowHome()
    {
        auto body = Body().Children();
        body.Append(Text(L"Pico", 28, true));
        const LRESULT status = Picod(PICOSHOT_CMD_GET_STATUS);
        if (!status) {
            body.Append(Text(L"Pico is not running. Turning an app on starts it."));
            body.Append(LinkButton(L"Start Pico", [this] { StartPicod(); ShowPage(m_page); }));
        } else {
            body.Append(Text(L"Pico is running."));
        }

        for (auto const& app : kApps) {
            StackPanel card;
            card.Spacing(4);
            card.Padding({ 0, 12, 0, 0 });
            card.Children().Append(Text(app.name, 20, true));
            card.Children().Append(Text(Schema(app).GetNamedString(L"description").c_str()));
            card.Children().Append(EnabledSwitch(app));
            std::wstring state;
            if (status && AppEnabled(app)) {
                if (app.on == PICOD_CMD_START_ON)
                    state = status & PICOD_STATUS_START_RUNNING ? L"Running." : L"On, but not running.";
                else if (app.on == PICOSHOT_CMD_ENABLE)
                    state = status & PICOSHOT_STATUS_HOTKEY_ACTIVE ? L"Ready: the capture hotkey is armed."
                          : L"On, but the hotkey is not armed (error " + std::to_wstring(PICOSHOT_STATUS_ERROR(status)) + L").";
            }
            if (!state.empty()) card.Children().Append(Text(state));
            const HubApp* p = &app;
            card.Children().Append(LinkButton(L"Settings", [this, p] {
                for (auto const& o : Nav().MenuItems())
                    if (unbox_value<hstring>(o.as<NavigationViewItem>().Tag()) == p->id) Nav().SelectedItem(o);
            }));
            body.Append(card);
        }
        body.Append(LinkButton(L"Refresh", [this] { ShowPage(m_page); }));
    }

    void MainWindow::ShowApp(HubApp const& app)
    {
        auto body = Body().Children();
        const auto schema = Schema(app);
        body.Append(Text(app.name, 28, true));
        body.Append(Text(schema.GetNamedString(L"description").c_str()));
        body.Append(EnabledSwitch(app));

        if (app.settings) {   // PicoStart: its settings page is inside the menu
            const HubApp* p = &app;
            Button open = LinkButton(L"Open " + std::wstring(app.name) + L" settings", [p] { Picod(p->settings); });
            open.IsEnabled(AppEnabled(app) && PicodWindow());
            body.Append(open);
            if (!open.IsEnabled()) body.Append(Text(L"Turn it on to open its settings."));
            return;
        }

        IniDoc doc;
        if (!ReadIni(app, &doc)) {
            body.Append(Text(L"settings.ini could not be read, so it is not changed here. Fix or delete it: " + SettingsFile(app)));
            IniFree(&doc);
            return;
        }
        for (auto const& g : schema.GetNamedArray(L"groups")) {
            const auto group = g.GetObject();
            body.Append(Text(group.GetNamedString(L"title").c_str(), 20, true));
            if (group.HasKey(L"description")) body.Append(Text(group.GetNamedString(L"description").c_str()));
            for (auto const& i : group.GetNamedArray(L"items")) {
                const auto item = i.GetObject();
                body.Append(Setting(app, item, IniValue(doc, item.GetNamedString(L"section").c_str(),
                                                        item.GetNamedString(L"key").c_str(),
                                                        item.GetNamedString(L"default").c_str())));
            }
        }
        IniFree(&doc);
        const std::wstring file = SettingsFile(app);
        body.Append(LinkButton(L"Open settings.ini", [file] {
            ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }));
    }

    // One control per schema item. Values are set before the handlers, so building a page saves nothing.
    UIElement MainWindow::Setting(HubApp const& app, json::JsonObject const& item, std::wstring const& current)
    {
        const HubApp* p = &app;
        const std::wstring section = item.GetNamedString(L"section").c_str(), key = item.GetNamedString(L"key").c_str();
        const std::wstring type = item.GetNamedString(L"type").c_str();
        const auto label = box_value(item.GetNamedString(L"label"));
        auto save = [p, section, key](std::wstring const& v) { return SaveValue(*p, section, key, v); };

        if (type == L"bool") {
            ToggleSwitch ts;
            ts.Header(label);
            ts.IsOn(current == L"true");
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
            if (cb.SelectedIndex() < 0) {   // a value the schema does not list: show it as it is
                values.push_back(current);
                cb.Items().Append(box_value(current));
                cb.SelectedIndex(int32_t(values.size() - 1));
            }
            cb.SelectionChanged([save, values](IInspectable const& s, SelectionChangedEventArgs const&) {
                const int i = s.as<ComboBox>().SelectedIndex();
                if (i >= 0) save(values[size_t(i)]);
            });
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
            return nb;
        }
        // text and color: saved when the box loses focus; a color that is not #RRGGBB is put back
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
        return tb;
    }

    void MainWindow::ShowAbout()
    {
        auto body = Body().Children();
        body.Append(Text(L"About Pico", 28, true));
        body.Append(Text(L"Made by neonekki"));
        const std::wstring dir = InstallDir();
        body.Append(Text(L"Installed in " + dir));
        wchar_t hub[MAX_PATH];
        GetModuleFileNameW(nullptr, hub, MAX_PATH);
        body.Append(Text(L"Pico Hub " + FileVersion(hub)));
        body.Append(Text(L"Picod " + FileVersion(dir + L"\\Pico.exe")));
        for (auto const& app : kApps)
            body.Append(Text(std::wstring(app.name) + L" " + FileVersion(dir + L"\\" + app.exe)));

        TextBlock status = Text(L"");
        body.Append(LinkButton(L"Check for updates", [this, status] { CheckUpdates(status); }));
        body.Append(status);
    }

    // Asks before installing. The installer is checked against SHA256SUMS.txt from the same release,
    // which catches a damaged download; it proves nothing about who built it (the files are unsigned).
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
            notes.Content(Text(release.GetNamedString(L"body", L"").c_str()));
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
            const bool saved = f != INVALID_HANDLE_VALUE && WriteFile(f, bytes.data(), bytes.size(), &wrote, nullptr) && wrote == bytes.size();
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

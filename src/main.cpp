/* SPDX-License-Identifier: GPL-3.0-only
 *
 * PicoStart — Windows 11 Start/search for SynergyOS
 * Derived from "Everything & Power Tools in the Start Menu" by bardelyne
 * https://github.com/bardelyne/start-everything
 */
#include "app_index/apps.h"
#include "calc/calc.h"
#include "everything/everything_ipc.h"
#include "everything/file_pages.h"
#include "i18n/i18n.h"
#include "platform/logger.h"
#include "resource.h"
#include "settings/settings.h"
#include "tools/math.h"

#include <commctrl.h>
#include <shellapi.h>

#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

namespace {

constexpr wchar_t kWindowClass[] = L"PicoStartMain";
constexpr UINT kHotkeyId = 1;
constexpr int kIdEdit = 1001;
constexpr int kIdList = 1002;
constexpr int kMargin = 12;
constexpr int kEditHeight = 36;
constexpr COLORREF kBg = RGB(0, 0, 0);
constexpr COLORREF kFg = RGB(235, 235, 235);
constexpr COLORREF kEditBg = RGB(18, 18, 18);

enum class HitKind { Calc, App, File };

struct Hit {
    HitKind kind = HitKind::File;
    std::wstring title;
    std::wstring subtitle;
    std::wstring openPath;
    std::wstring copyText;
    apps::App app;
    everything::Result file;
};

picostart::Settings g_settings;
everything::Client g_everything;
apps::Index g_apps;
apps::UsageCounts g_usage;
HWND g_hwnd = nullptr;
HWND g_edit = nullptr;
HWND g_list = nullptr;
HBRUSH g_bgBrush = nullptr;
HBRUSH g_editBrush = nullptr;
HFONT g_font = nullptr;
std::vector<Hit> g_hits;

void LayoutChildren(HWND hwnd) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (g_edit)
        MoveWindow(g_edit, kMargin, kMargin, w - 2 * kMargin, kEditHeight, TRUE);
    if (g_list) {
        const int top = kMargin * 2 + kEditHeight;
        MoveWindow(g_list, kMargin, top, w - 2 * kMargin, h - top - kMargin, TRUE);
    }
}

void ShowCentered(HWND hwnd) {
    const int width = g_settings.useCustomMenuSize ? g_settings.menuWidth : 660;
    const int height = g_settings.useCustomMenuSize ? g_settings.menuHeight : 660;
    const int sx = GetSystemMetrics(SM_CXSCREEN);
    const int sy = GetSystemMetrics(SM_CYSCREEN);
    SetWindowPos(hwnd, HWND_TOPMOST, (sx - width) / 2, (sy - height) / 3, width, height, SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd);
    if (g_edit) {
        SetFocus(g_edit);
        SendMessageW(g_edit, EM_SETSEL, 0, -1);
    }
}

void ToggleWindow() {
    if (!g_hwnd)
        return;
    if (IsWindowVisible(g_hwnd))
        ShowWindow(g_hwnd, SW_HIDE);
    else
        ShowCentered(g_hwnd);
}

void FillList() {
    SendMessageW(g_list, LB_RESETCONTENT, 0, 0);
    for (const auto& hit : g_hits) {
        std::wstring line = hit.title;
        if (!hit.subtitle.empty()) {
            line += L"  —  ";
            line += hit.subtitle;
        }
        SendMessageW(g_list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
    }
    if (!g_hits.empty())
        SendMessageW(g_list, LB_SETCURSEL, 0, 0);
}

std::wstring TrimQuery() {
    wchar_t buf[512]{};
    GetWindowTextW(g_edit, buf, 512);
    std::wstring query = buf;
    while (!query.empty() && (query.front() == L' ' || query.front() == L'\t'))
        query.erase(query.begin());
    while (!query.empty() && (query.back() == L' ' || query.back() == L'\t'))
        query.pop_back();
    return query;
}

void RunSearch() {
    const std::wstring query = TrimQuery();
    g_hits.clear();
    if (query.empty()) {
        FillList();
        return;
    }

    // Calc / unit conversions first (trimmed: no online cards).
    for (auto& row : calc::Rows(query, g_settings.unitConversions)) {
        Hit hit;
        hit.kind = HitKind::Calc;
        hit.title = std::move(row.title);
        hit.subtitle = std::move(row.subtitle);
        hit.copyText = std::move(row.copyText);
        g_hits.push_back(std::move(hit));
    }

    // Apps + Settings pages.
    const size_t appLimit = g_hits.empty() ? 12 : 8;
    for (auto& owned : g_apps.SearchOwned(query, appLimit, g_settings.learnFavorites ? &g_usage : nullptr)) {
        Hit hit;
        hit.kind = HitKind::App;
        hit.title = owned.app.name;
        hit.subtitle = owned.app.isSetting
                           ? (owned.app.area.empty() ? i18n::Text(i18n::Key::Settings) : owned.app.area)
                           : i18n::Text(i18n::Key::Apps);
        hit.openPath = owned.app.targetPath;
        hit.app = std::move(owned.app);
        g_hits.push_back(std::move(hit));
    }

    // Everything files (skippable).
    if (!g_settings.hideFilesPanel) {
        if (!everything::FindIpcWindow()) {
            if (g_hits.empty()) {
                Hit hit;
                hit.kind = HitKind::File;
                hit.title = i18n::Text(i18n::Key::NotRunning);
                g_hits.push_back(std::move(hit));
            }
        } else {
            std::vector<everything::Result> added;
            filepages::Session session;
            session.Reset(query, g_settings.filterNoisyPaths, g_settings.excludedPaths);
            const bool ok = session.Take(
                20, &added,
                [](const std::wstring& q, DWORD max, DWORD offset, std::vector<everything::Result>* out,
                   DWORD* total) {
                    return g_everything.QueryPage(q, max, offset, out, total, g_everything.PreferredSort());
                },
                [] { return true; });
            if (ok) {
                for (auto& file : added) {
                    Hit hit;
                    hit.kind = HitKind::File;
                    hit.title = file.name;
                    hit.subtitle = file.path;
                    hit.openPath = file.path;
                    if (!hit.openPath.empty() && hit.openPath.back() != L'\\')
                        hit.openPath.push_back(L'\\');
                    hit.openPath += file.name;
                    hit.file = std::move(file);
                    g_hits.push_back(std::move(hit));
                }
            }
        }
    }

    if (g_hits.empty()) {
        Hit hit;
        hit.kind = HitKind::File;
        hit.title = i18n::Text(i18n::Key::NoItems);
        g_hits.push_back(std::move(hit));
    }
    FillList();
}

bool LaunchApp(const apps::App& app) {
    if (g_settings.learnFavorites) {
        apps::RecordUsage(&g_usage, app.nameLower);
        apps::SaveUsage(g_usage);
    }
    if (!app.settingArguments.empty() && app.targetPath.starts_with(L"ms-settings:")) {
        // Native pagegroup activation falls back to the URI root.
        return reinterpret_cast<INT_PTR>(ShellExecuteW(g_hwnd, L"open", app.targetPath.c_str(), nullptr, nullptr,
                                                       SW_SHOWNORMAL)) > 32;
    }
    if (app.pidl) {
        SHELLEXECUTEINFOW info{sizeof(info)};
        info.fMask = SEE_MASK_IDLIST | SEE_MASK_FLAG_NO_UI;
        info.hwnd = g_hwnd;
        info.lpIDList = app.pidl.get();
        info.nShow = SW_SHOWNORMAL;
        return ShellExecuteExW(&info) == TRUE;
    }
    if (app.targetPath.empty())
        return false;
    // Packaged / AppX identities are not filesystem paths.
    if (app.targetPath.find(L":\\") == std::wstring::npos && app.targetPath.find(L'/') == std::wstring::npos &&
        !app.targetPath.starts_with(L"ms-settings:") && !app.targetPath.starts_with(L"control") &&
        !app.targetPath.starts_with(L"windowsdefender:")) {
        const std::wstring appsFolder = L"shell:AppsFolder\\" + app.targetPath;
        return reinterpret_cast<INT_PTR>(ShellExecuteW(g_hwnd, L"open", appsFolder.c_str(), nullptr, nullptr,
                                                       SW_SHOWNORMAL)) > 32;
    }
    return reinterpret_cast<INT_PTR>(ShellExecuteW(g_hwnd, L"open", app.targetPath.c_str(), nullptr, nullptr,
                                                   SW_SHOWNORMAL)) > 32;
}

void ActivateSelected() {
    const LRESULT idx = SendMessageW(g_list, LB_GETCURSEL, 0, 0);
    if (idx == LB_ERR || static_cast<size_t>(idx) >= g_hits.size())
        return;
    const Hit& hit = g_hits[static_cast<size_t>(idx)];
    switch (hit.kind) {
        case HitKind::Calc:
            if (!hit.copyText.empty())
                tools::CopyTextToClipboard(hit.copyText);
            break;
        case HitKind::App:
            LaunchApp(hit.app);
            break;
        case HitKind::File:
            if (!hit.openPath.empty()) {
                everything::RecordFileOpen(hit.openPath);
                ShellExecuteW(g_hwnd, L"open", hit.openPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            break;
    }
    ShowWindow(g_hwnd, SW_HIDE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_bgBrush = CreateSolidBrush(kBg);
            g_editBrush = CreateSolidBrush(kEditBg);
            g_font = CreateFontW(-18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
                                 L"Segoe UI Variable");
            g_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_LEFT, 0, 0, 0, 0,
                                     hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdEdit)),
                                     GetModuleHandleW(nullptr), nullptr);
            g_list = CreateWindowExW(0, L"LISTBOX", L"",
                                     WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 0, 0, 0, 0,
                                     hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdList)),
                                     GetModuleHandleW(nullptr), nullptr);
            SendMessageW(g_edit, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
            SendMessageW(g_list, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
            SendMessageW(g_edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(i18n::Text(i18n::Key::SearchAnything)));
            LayoutChildren(hwnd);
            return 0;
        }
        case WM_SIZE:
            LayoutChildren(hwnd);
            return 0;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, kFg);
            SetBkColor(hdc, msg == WM_CTLCOLOREDIT ? kEditBg : kBg);
            return reinterpret_cast<LRESULT>(msg == WM_CTLCOLOREDIT ? g_editBrush : g_bgBrush);
        }
        case WM_ERASEBKGND: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, g_bgBrush);
            return 1;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == kIdEdit && HIWORD(wParam) == EN_CHANGE) {
                RunSearch();
                return 0;
            }
            if (LOWORD(wParam) == kIdList && HIWORD(wParam) == LBN_DBLCLK) {
                ActivateSelected();
                return 0;
            }
            break;
        case WM_HOTKEY:
            if (wParam == kHotkeyId) {
                ToggleWindow();
                return 0;
            }
            break;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                ShowWindow(hwnd, SW_HIDE);
                return 0;
            }
            if (wParam == VK_RETURN) {
                ActivateSelected();
                return 0;
            }
            if (wParam == VK_DOWN && g_list) {
                SetFocus(g_list);
                if (SendMessageW(g_list, LB_GETCURSEL, 0, 0) == LB_ERR)
                    SendMessageW(g_list, LB_SETCURSEL, 0, 0);
                return 0;
            }
            break;
        case WM_DESTROY:
            if (g_bgBrush)
                DeleteObject(g_bgBrush);
            if (g_editBrush)
                DeleteObject(g_editBrush);
            if (g_font)
                DeleteObject(g_font);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool RegisterMainClass(HINSTANCE instance) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APPICON));
    wc.hIconSm = reinterpret_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
                                                    GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = kWindowClass;
    return RegisterClassExW(&wc) != 0;
}

}  // namespace

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int) {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    picostart::SetLogLevel(picostart::LogLevel::Info);
    std::wstring err;
    g_settings = picostart::Defaults();
    if (!picostart::LoadSettings(g_settings, &err)) {
        picostart::Log(picostart::LogLevel::Warn, L"Using defaults (%ls)", err.c_str());
        picostart::SaveSettings(g_settings, nullptr);
    }
    g_settings.onlineCards = false;
    everything::g_recordRunHistory = g_settings.recordRunHistory;

    if (g_settings.learnFavorites)
        g_usage = apps::LoadUsage();

    if (!RegisterMainClass(instance)) {
        picostart::Log(picostart::LogLevel::Error, L"RegisterClassExW failed (%lu)", GetLastError());
        CoUninitialize();
        return 1;
    }
    if (!g_everything.Init()) {
        picostart::Log(picostart::LogLevel::Error, L"Everything client init failed");
        CoUninitialize();
        return 1;
    }

    std::thread([] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        g_apps.Rebuild();
        CoUninitialize();
    }).detach();

    const int width = g_settings.useCustomMenuSize ? g_settings.menuWidth : 660;
    const int height = g_settings.useCustomMenuSize ? g_settings.menuHeight : 660;
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kWindowClass, L"PicoStart", WS_POPUP | WS_BORDER, 0, 0,
                             width, height, nullptr, nullptr, instance, nullptr);
    if (!g_hwnd) {
        picostart::Log(picostart::LogLevel::Error, L"CreateWindowExW failed (%lu)", GetLastError());
        CoUninitialize();
        return 1;
    }

    if (!RegisterHotKey(g_hwnd, kHotkeyId, g_settings.hotkeyModifiers, g_settings.hotkeyVk)) {
        picostart::Log(picostart::LogLevel::Warn, L"Hotkey register failed (%lu)", GetLastError());
    }

    ShowCentered(g_hwnd);
    picostart::Log(picostart::LogLevel::Info, L"PicoStart ready (calc + apps + files)");

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.hwnd != g_hwnd) {
            if (msg.wParam == VK_ESCAPE || msg.wParam == VK_RETURN || msg.wParam == VK_DOWN) {
                SendMessageW(g_hwnd, msg.message, msg.wParam, msg.lParam);
                continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    UnregisterHotKey(g_hwnd, kHotkeyId);
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}

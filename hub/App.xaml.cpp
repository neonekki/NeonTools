#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"
#include "appid.h"

#if __has_include("App.xaml.g.cpp")
#include "App.xaml.g.cpp"
#endif
#if __has_include("App.xaml.g.hpp")
#include "App.xaml.g.hpp"
#endif

using namespace winrt;
using namespace Microsoft::UI::Xaml;

std::wstring g_startPage = L"home";   // --page <app id>, from Picod's tray menu

namespace winrt::PicoHub::implementation
{
    App::App()
    {
        PicoSetAppId();   // one Task Manager group with the other Pico processes
        UnhandledException([](IInspectable const&, UnhandledExceptionEventArgs const& e)
        {
            wchar_t path[MAX_PATH] = {};
            if (!GetTempPathW(MAX_PATH, path) || wcscat_s(path, L"PicoHub.log") != 0) return;
            HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f == INVALID_HANDLE_VALUE) return;
            char buf[600];
            const int n = sprintf_s(buf, "unhandled hr=0x%08X %ls\r\n", (unsigned)e.Exception().value,
                                    e.Message().c_str());
            DWORD written = 0;
            if (n > 0) WriteFile(f, buf, (DWORD)n, &written, nullptr);
            CloseHandle(f);
        });
    }

    void App::OnLaunched(LaunchActivatedEventArgs const&)
    {
        // One Hub: a second start brings the first one forward.
        // shortcut: the second start's --page is dropped; pass it over if the tray menu needs it
        CreateMutexW(nullptr, FALSE, L"Local\\PicoHub");
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            if (HWND w = FindWindowW(L"WinUIDesktopWin32WindowClass", L"Pico Hub")) {
                ShowWindow(w, SW_RESTORE);
                SetForegroundWindow(w);
            }
            Exit();
            return;
        }
        int argc = 0;
        if (wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
            for (int i = 1; i + 1 < argc; ++i)
                if (_wcsicmp(argv[i], L"--page") == 0) g_startPage = argv[i + 1];
            LocalFree(argv);
        }
        window = make<MainWindow>();
        window.Activate();
    }
}

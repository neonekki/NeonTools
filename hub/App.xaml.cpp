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

std::wstring g_startPage = L"home";   // --page <app id>, from Neond's tray menu

static void LogLine(const char* text)
{
    wchar_t path[MAX_PATH] = {};
    if (!GetTempPathW(MAX_PATH, path) || wcscat_s(path, L"NeonHub.log") != 0) return;
    HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(f, text, (DWORD)strlen(text), &written, nullptr);
    CloseHandle(f);
}

// Names the module and offset of a native crash, which XAML's UnhandledException never sees.
static LONG WINAPI LogCrash(EXCEPTION_POINTERS* p)
{
    const void* at = p->ExceptionRecord->ExceptionAddress;
    HMODULE module = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(at), &module))
        GetModuleFileNameA(module, name, MAX_PATH);
    char buf[600];
    sprintf_s(buf, "crash code=0x%08lX in %s +0x%zX\r\n", p->ExceptionRecord->ExceptionCode, name,
              size_t(static_cast<const char*>(at) - reinterpret_cast<const char*>(module)));
    LogLine(buf);
    return EXCEPTION_CONTINUE_SEARCH;
}

namespace winrt::NeonHub::implementation
{
    App::App()
    {
        NeonSetAppId();   // one Task Manager group with the other NeonTools processes
        SetUnhandledExceptionFilter(LogCrash);
        // An error in an event handler is logged and the Hub stays open.
        UnhandledException([](IInspectable const&, UnhandledExceptionEventArgs const& e)
        {
            char buf[600];
            if (sprintf_s(buf, "unhandled hr=0x%08X %ls\r\n", (unsigned)e.Exception().value, e.Message().c_str()) > 0)
                LogLine(buf);
            e.Handled(true);
        });
    }

    void App::OnLaunched(LaunchActivatedEventArgs const&)
    {
        // One Hub: a second start brings the first one forward.
        // shortcut: the second start's --page is dropped; pass it over if the tray menu needs it
        CreateMutexW(nullptr, FALSE, L"Local\\NeonHub");
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            if (HWND w = FindWindowW(L"WinUIDesktopWin32WindowClass", L"NeonTools Hub")) {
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

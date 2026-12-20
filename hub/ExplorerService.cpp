#include "pch.h"
#include "ExplorerService.h"

namespace
{
    struct ProcessHandle
    {
        HANDLE handle{ nullptr };
        ~ProcessHandle() { if (handle) CloseHandle(handle); }
    };

    static bool WaitForShell(int tries)
    {
        for (int i = 0; i < tries; ++i) {
            Sleep(250);
            if (GetShellWindow()) return true;
        }
        return false;
    }
}

// Ends only the shell's explorer.exe, so File Explorer windows in their own process stay open.
ExplorerRestartResult ExplorerService::RestartForCurrentSession()
{
    DWORD pid = 0;
    if (HWND shell = GetShellWindow()) GetWindowThreadProcessId(shell, &pid);
    if (pid) {
        ProcessHandle process{ OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid) };
        if (!process.handle) return { false, L"Explorer could not be closed." };
        // WM_USER + 436 makes the taskbar exit cleanly, as its Ctrl+Shift right-click "Exit Explorer" does.
        if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr)) PostMessageW(tray, WM_USER + 436, 0, 0);
        if (WaitForSingleObject(process.handle, 5000) == WAIT_TIMEOUT) {
            TerminateProcess(process.handle, 1);
            WaitForSingleObject(process.handle, 2000);
        }
    }

    // Windows restarts a killed shell only when AutoRestartShell is on, and never after a clean exit.
    if (WaitForShell(8)) return { true, L"Explorer restarted." };

    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    wchar_t exe[] = L"explorer.exe";
    if (!CreateProcessW(nullptr, exe, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return { false, L"Explorer could not be started." };
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (WaitForShell(40)) return { true, L"Explorer restarted." };
    return { false, L"Explorer did not come back." };
}

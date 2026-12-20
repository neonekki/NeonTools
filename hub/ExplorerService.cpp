#include "pch.h"
#include "ExplorerService.h"

#include <tlhelp32.h>
#include <vector>

namespace
{
    struct ProcessHandle
    {
        HANDLE handle{ nullptr };
        ~ProcessHandle() { if (handle) CloseHandle(handle); }
    };

    static DWORD CurrentSessionId()
    {
        DWORD sessionId = 0;
        ProcessIdToSessionId(GetCurrentProcessId(), &sessionId);
        return sessionId;
    }

    static std::vector<DWORD> ExplorerPidsInCurrentSession()
    {
        std::vector<DWORD> pids;
        const DWORD wantedSession = CurrentSessionId();
        ProcessHandle snapshot{ CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0) };
        if (snapshot.handle == INVALID_HANDLE_VALUE) {
            snapshot.handle = nullptr;
            return pids;
        }

        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (!Process32FirstW(snapshot.handle, &pe)) return pids;

        do {
            if (_wcsicmp(pe.szExeFile, L"explorer.exe") != 0) continue;
            DWORD processSession = 0;
            if (!ProcessIdToSessionId(pe.th32ProcessID, &processSession)) continue;
            if (processSession == wantedSession) pids.push_back(pe.th32ProcessID);
        } while (Process32NextW(snapshot.handle, &pe));
        return pids;
    }

    static bool AnyExplorerInCurrentSession()
    {
        return !ExplorerPidsInCurrentSession().empty();
    }
}

ExplorerRestartResult ExplorerService::RestartForCurrentSession()
{
    const auto pids = ExplorerPidsInCurrentSession();
    for (DWORD pid : pids) {
        ProcessHandle process{ OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid) };
        if (!process.handle) continue;
        TerminateProcess(process.handle, 0);
        WaitForSingleObject(process.handle, 2000);
    }

    for (int i = 0; i < 12; ++i) {
        Sleep(250);
        if (AnyExplorerInCurrentSession()) {
            return { true, L"Explorer restarted." };
        }
    }

    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    wchar_t exe[] = L"explorer.exe";
    if (!CreateProcessW(nullptr, exe, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return { false, L"Explorer could not be started." };
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    for (int i = 0; i < 12; ++i) {
        Sleep(250);
        if (AnyExplorerInCurrentSession()) {
            return { true, L"Explorer restarted." };
        }
    }
    return { false, L"Explorer did not come back." };
}

// NeonToolsSetupHelper.exe: the steps of a NeonTools install or uninstall that Inno Setup cannot do itself.
// NeonTools.iss runs it from {tmp} (install) or a copy in {tmp} (uninstall); it shows no UI.
//
//   helper stop <dir>               close Neond, NeonStart and the Hub, unhook NeonHook.dll from explorer, end
//                                   whatever else runs from <dir>. Exit 10: Neond was running, 0: it was not.
//   helper deltree <dir>            delete <dir>; files explorer holds go at the next restart.
//   helper run-as-user <exe> [args] start exe as the signed-in user through explorer, never elevated.
//   helper stock-on <dir>           NeonStart -stock on: lift NeonStart's block of the stock Start host.
// deltree exits 3010 when a restart is needed to finish. Log: %TEMP%\NeonToolsSetup.log
#include <windows.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <wrl/client.h>
#include <stdio.h>
#include <string>
#include <vector>

#include "../apps/neonsnip/src/common/protocol.h"

using Microsoft::WRL::ComPtr;

static bool g_restartNeeded;   // a file explorer holds goes at the next restart

static void Log(const wchar_t* fmt, ...)
{
    wchar_t path[MAX_PATH], line[1024];
    if (!GetTempPathW(MAX_PATH, path) || wcscat_s(path, L"NeonToolsSetup.log")) return;
    va_list a;
    va_start(a, fmt);
    vswprintf_s(line, fmt, a);
    va_end(a);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"a, ccs=UTF-8") || !f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fwprintf(f, L"%02u:%02u:%02u %ls\n", t.wHour, t.wMinute, t.wSecond, line);
    fclose(f);
}

// ---- stopping what runs from the install folder ----

static bool InFolder(const std::wstring& path, const std::wstring& dir)
{
    return path.size() > dir.size() && path[dir.size()] == L'\\' && !_wcsnicmp(path.c_str(), dir.c_str(), dir.size());
}

// NeonHook.dll leaves explorer when asked (NeonStart.Unhook); waits for it, so its file is free.
static void UnhookStart()
{
    if (HWND shell = GetShellWindow()) PostMessageW(shell, RegisterWindowMessageW(L"NeonStart.Unhook"), 0, 0);
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD pid = 0;
    if (!tray || !GetWindowThreadProcessId(tray, &pid)) return;
    for (ULONGLONG end = GetTickCount64() + 5000; GetTickCount64() < end; Sleep(100)) {
        bool loaded = false;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
        MODULEENTRY32W me{ sizeof me };
        for (BOOL more = snap != INVALID_HANDLE_VALUE && Module32FirstW(snap, &me); more; more = Module32NextW(snap, &me))
            loaded = loaded || !_wcsicmp(me.szModule, L"NeonHook.dll");
        if (snap != INVALID_HANDLE_VALUE) CloseHandle(snap);
        if (!loaded) return Log(L"explorer has no NeonHook.dll loaded");
    }
    Log(L"explorer still has NeonHook.dll after 5 s");
}

// Closes Neond, NeonStart and the Hub, then ends anything else still running from dir.
// Returns true when Neond was running, so it can be started again after an update.
static bool StopAll(const std::wstring& dir)
{
    bool neond = false;
    if (HWND s = FindWindowW(NEONSNIP_DAEMON_WINDOW_CLASS, nullptr)) {
        neond = true;
        DWORD_PTR r;
        SendMessageTimeoutW(s, RegisterWindowMessageW(NEONSNIP_COMMAND_MESSAGE), NEONSNIP_CMD_QUIT, 0, SMTO_ABORTIFHUNG, 3000, &r);
    }
    if (HWND m = FindWindowW(L"NeonStart.Menu", nullptr)) PostMessageW(m, WM_CLOSE, 0, 0);
    if (HWND h = FindWindowW(L"WinUIDesktopWin32WindowClass", L"NeonTools Hub")) PostMessageW(h, WM_CLOSE, 0, 0);
    UnhookStart();

    std::vector<HANDLE> running;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe{ sizeof pe };
    for (BOOL more = Process32FirstW(snap, &pe); more; more = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == GetCurrentProcessId()) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
        wchar_t path[MAX_PATH];
        DWORD n = MAX_PATH;
        if (p && QueryFullProcessImageNameW(p, 0, path, &n) && InFolder(path, dir)) running.push_back(p);
        else if (p) CloseHandle(p);
    }
    CloseHandle(snap);
    if (!running.empty() && WaitForMultipleObjects((DWORD)running.size(), running.data(), TRUE, 5000) != WAIT_OBJECT_0)
        for (HANDLE p : running)
            if (WaitForSingleObject(p, 0) == WAIT_TIMEOUT) TerminateProcess(p, 1), WaitForSingleObject(p, 2000);
    for (HANDLE p : running) CloseHandle(p);
    Log(L"stopped: Neond %ls, %zu processes from %ls", neond ? L"was running" : L"was not running", running.size(), dir.c_str());
    return neond;
}

// Deletes dir and everything in it; what cannot go now goes at the next restart.
static void DeleteTree(const std::wstring& dir)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = fd.cFileName, path = dir + L"\\" + name;
            if (name == L"." || name == L"..") continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) DeleteTree(path);
            else if (!DeleteFileW(path.c_str())) MoveFileExW(path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT), g_restartNeeded = true;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (!RemoveDirectoryW(dir.c_str()) && GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES)
        MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
}

// Starts exe as the signed-in user: explorer's own ShellExecute, so it does not inherit admin rights.
static bool RunAsUser(const std::wstring& exe, const std::wstring& args)
{
    ComPtr<IShellWindows> windows;
    ComPtr<IDispatch> disp, background, app;
    ComPtr<IServiceProvider> sp;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IShellFolderViewDual> folderView;
    ComPtr<IShellDispatch2> shell;
    VARIANT empty{};
    long hwnd = 0;
    HRESULT hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows));
    if (SUCCEEDED(hr)) hr = windows->FindWindowSW(&empty, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &disp);
    if (hr == S_OK) hr = disp.As(&sp);
    if (SUCCEEDED(hr)) hr = sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser));
    if (SUCCEEDED(hr)) hr = browser->QueryActiveShellView(&view);
    if (SUCCEEDED(hr)) hr = view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background));
    if (SUCCEEDED(hr)) hr = background.As(&folderView);
    if (SUCCEEDED(hr)) hr = folderView->get_Application(&app);
    if (SUCCEEDED(hr)) hr = app.As(&shell);
    if (SUCCEEDED(hr)) {
        VARIANT vArgs{}, vDir{}, vOp{}, vShow{};
        vArgs.vt = vDir.vt = vOp.vt = VT_BSTR;
        vArgs.bstrVal = SysAllocString(args.c_str());
        vDir.bstrVal = SysAllocString(exe.substr(0, exe.rfind(L'\\')).c_str());
        vOp.bstrVal = SysAllocString(L"open");
        vShow.vt = VT_I4;
        vShow.lVal = SW_SHOWNORMAL;
        BSTR file = SysAllocString(exe.c_str());
        hr = shell->ShellExecute(file, vArgs, vDir, vOp, vShow);
        SysFreeString(file);
        VariantClear(&vArgs), VariantClear(&vDir), VariantClear(&vOp);
    }
    Log(L"start as user %ls %ls: 0x%08X", exe.c_str(), args.c_str(), (unsigned)hr);
    return SUCCEEDED(hr);
}

static void RunAndWait(const std::wstring& exe, const std::wstring& args)
{
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si{ sizeof si };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return;
    WaitForSingleObject(pi.hProcess, 15000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 3;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc < 3) return 2;
    const std::wstring verb = argv[1], arg = argv[2];
    Log(L"helper %ls %ls", verb.c_str(), arg.c_str());
    int r = 2;
    if (verb == L"stop") {
        r = StopAll(arg) ? 10 : 0;
    } else if (verb == L"deltree") {
        DeleteTree(arg);
        r = g_restartNeeded ? 3010 : 0;
    } else if (verb == L"run-as-user") {
        std::wstring args;
        for (int i = 3; i < argc; i++) args += (i > 3 ? L" " : L"") + std::wstring(argv[i]);
        r = RunAsUser(arg, args) ? 0 : 1;
    } else if (verb == L"stock-on") {
        const std::wstring exe = arg + L"\\NeonStart\\NeonTools.exe";
        if (GetFileAttributesW(exe.c_str()) != INVALID_FILE_ATTRIBUTES) RunAndWait(exe, L"-stock on");
        r = 0;
    }
    LocalFree(argv);
    Log(L"helper %ls: exit %d", verb.c_str(), r);
    return r;
}

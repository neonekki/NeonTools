// PicoSetup.exe installs Pico into C:\Program Files\Pico for every user of the PC.
// It is the only program that needs admin rights (requireAdministrator in its manifest).
//
//   PicoSetup.exe           ask, install or update, then open the Hub
//   PicoSetup.exe /update   from the Hub: no question, reopen the Hub and Pico after
//   Uninstall.exe               the same program without a payload: removes Pico
//
// The payload (pack.cpp's blob, an RCDATA resource) holds the flat out\Pico folder,
// Uninstall.exe included. Programs it starts afterwards run as the signed-in user, through
// explorer, so the Hub and Picod never run elevated.
// Log: %TEMP%\PicoSetup.log
#include <windows.h>
#include <compressapi.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <propkey.h>
#include <propvarutil.h>
#include <wrl/client.h>
#include <stdio.h>
#include <string>
#include <vector>

#include "resource.h"
#include "version.h"
#include "../libs/picolib/appid.h"
#include "../apps/picoshot/src/common/protocol.h"

using Microsoft::WRL::ComPtr;

static const wchar_t kTitle[] = L"Pico Setup";
static const wchar_t kUninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Pico";
static const wchar_t kVersion[] = L"" PICO_VERSION_STR;
static bool g_restartNeeded;   // a file explorer holds was moved aside; Windows deletes it at the next restart

static void Log(const wchar_t* fmt, ...)
{
    wchar_t path[MAX_PATH], line[1024];
    if (!GetTempPathW(MAX_PATH, path) || wcscat_s(path, L"PicoSetup.log")) return;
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

static int Message(const std::wstring& text, UINT flags) { return MessageBoxW(nullptr, text.c_str(), kTitle, flags | MB_SETFOREGROUND); }

static std::wstring KnownFolder(REFKNOWNFOLDERID id)
{
    PWSTR p = nullptr;
    std::wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) s = p;
    CoTaskMemFree(p);
    return s;
}

static std::wstring ExeDir()
{
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    *wcsrchr(p, L'\\') = 0;
    return p;
}

static std::wstring ShortcutPath() { return KnownFolder(FOLDERID_CommonPrograms) + L"\\Pico Hub.lnk"; }

// ---- stopping what runs from the install folder ----

static bool InFolder(const std::wstring& path, const std::wstring& dir)
{
    return path.size() > dir.size() && path[dir.size()] == L'\\' && !_wcsnicmp(path.c_str(), dir.c_str(), dir.size());
}

// PicoHook.dll leaves explorer when asked (PicoStart.Unhook); waits for it, so its file is free.
static void UnhookStart()
{
    if (HWND shell = GetShellWindow()) PostMessageW(shell, RegisterWindowMessageW(L"PicoStart.Unhook"), 0, 0);
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD pid = 0;
    if (!tray || !GetWindowThreadProcessId(tray, &pid)) return;
    for (ULONGLONG end = GetTickCount64() + 5000; GetTickCount64() < end; Sleep(100)) {
        bool loaded = false;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
        MODULEENTRY32W me{ sizeof me };
        for (BOOL more = snap != INVALID_HANDLE_VALUE && Module32FirstW(snap, &me); more; more = Module32NextW(snap, &me))
            loaded = loaded || !_wcsicmp(me.szModule, L"PicoHook.dll");
        if (snap != INVALID_HANDLE_VALUE) CloseHandle(snap);
        if (!loaded) return Log(L"explorer has no PicoHook.dll loaded");
    }
    Log(L"explorer still has PicoHook.dll after 5 s");
}

// Closes Picod, PicoStart and the Hub, then ends anything else still running from dir.
// Returns true when Picod was running, so it can be started again after an update.
static bool StopAll(const std::wstring& dir)
{
    bool picod = false;
    if (HWND s = FindWindowW(PICOSHOT_DAEMON_WINDOW_CLASS, nullptr)) {
        picod = true;
        DWORD_PTR r;
        SendMessageTimeoutW(s, RegisterWindowMessageW(PICOSHOT_COMMAND_MESSAGE), PICOSHOT_CMD_QUIT, 0, SMTO_ABORTIFHUNG, 3000, &r);
    }
    if (HWND m = FindWindowW(L"PicoStart.Menu", nullptr)) PostMessageW(m, WM_CLOSE, 0, 0);
    if (HWND h = FindWindowW(L"WinUIDesktopWin32WindowClass", L"Pico Hub")) PostMessageW(h, WM_CLOSE, 0, 0);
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
    Log(L"stopped: Picod %ls, %zu processes from %ls", picod ? L"was running" : L"was not running", running.size(), dir.c_str());
    return picod;
}

// ---- files ----

static bool SameContent(const std::wstring& path, const BYTE* data, size_t n)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    std::vector<BYTE> have;
    bool same = GetFileSizeEx(f, &size) && (size_t)size.QuadPart == n;
    if (same) {
        have.resize(n);
        DWORD got = 0;
        same = ReadFile(f, have.data(), (DWORD)n, &got, nullptr) && got == n && !memcmp(have.data(), data, n);
    }
    CloseHandle(f);
    return same;
}

// A file still in use (a DLL explorer holds) is moved aside and deleted at the next restart.
static void MoveAside(const std::wstring& path)
{
    const std::wstring old = path + L"." + std::to_wstring(GetTickCount64()) + L".old";
    if (MoveFileExW(path.c_str(), old.c_str(), 0)) MoveFileExW(old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    else MoveFileExW(path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    g_restartNeeded = true;
    Log(L"in use, moved aside: %ls", path.c_str());
}

static bool WriteAt(const std::wstring& path, const BYTE* data, size_t n)
{
    if (SameContent(path, data, n)) return true;   // also leaves an unchanged DLL in explorer alone
    SHCreateDirectoryExW(nullptr, path.substr(0, path.rfind(L'\\')).c_str(), nullptr);
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        MoveAside(path);
        f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    if (f == INVALID_HANDLE_VALUE) return Log(L"cannot write %ls (error %lu)", path.c_str(), GetLastError()), false;
    DWORD wrote = 0;
    const bool ok = WriteFile(f, data, (DWORD)n, &wrote, nullptr) && wrote == n;
    CloseHandle(f);
    return ok;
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

// The payload, decompressed. Empty when this exe has none (Uninstall.exe) or it is damaged.
// 0.1.0 kept each app's exe in the install root under its own name; since 0.1.1 every process is
// <app folder>\Pico.exe so Task Manager shows them as one Pico group.
static void RemoveOldLayout(const std::wstring& dir)
{
    for (const wchar_t* f : { L"Picod.exe", L"PicoShot.exe", L"PicoStart.exe", L"PicoHook.dll", L"TaskbarLite.exe", L"TaskbarLiteTap.dll",
                              L"Hub\\PicoHub.exe", L"Hub\\PicoHub.pri" }) {
        const std::wstring path = dir + L"\\" + f;
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES || DeleteFileW(path.c_str())) continue;
        MoveFileExW(path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);   // explorer still holds an old hook DLL
        g_restartNeeded = true;
    }
}

static std::vector<BYTE> Payload()
{
    std::vector<BYTE> out;
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_PAYLOAD), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    if (!r) return out;
    const void* src = LockResource(LoadResource(nullptr, r));
    const DWORD n = SizeofResource(nullptr, r);
    DECOMPRESSOR_HANDLE d;
    SIZE_T size = 0;
    if (!src || !CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &d)) return out;
    Decompress(d, src, n, nullptr, 0, &size);
    out.resize(size);
    if (!size || !Decompress(d, src, n, out.data(), size, &size)) out.clear();
    CloseDecompressor(d);
    return out;
}

// Writes every payload file under dir. Paths are checked: no "..", no drive or root.
static bool Extract(const std::vector<BYTE>& blob, const std::wstring& dir)
{
    size_t at = 12;
    if (blob.size() < at || memcmp(blob.data(), "SYNPAK1", 8)) return false;
    uint32_t count;
    memcpy(&count, blob.data() + 8, 4);
    bool ok = true;
    for (uint32_t i = 0; i < count; ++i) {
        uint16_t len;
        uint64_t size;
        if (blob.size() - at < 2) return false;
        memcpy(&len, blob.data() + at, 2);
        at += 2;
        if (blob.size() - at < len * 2u + 8u) return false;
        std::wstring rel((const wchar_t*)(blob.data() + at), len);
        at += len * 2;
        memcpy(&size, blob.data() + at, 8);
        at += 8;
        if (blob.size() - at < size || rel.empty() || rel[0] == L'\\' || rel.find(L':') != std::wstring::npos ||
            rel.find(L"..") != std::wstring::npos)
            return false;
        ok = WriteAt(dir + L"\\" + rel, blob.data() + at, (size_t)size) && ok;
        at += (size_t)size;
    }
    return ok;
}

// ---- registry, shortcut, starting programs as the user ----

static void SetString(HKEY k, const wchar_t* name, const std::wstring& v)
{
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)v.c_str(), DWORD((v.size() + 1) * sizeof(wchar_t)));
}

static std::wstring InstalledVersion()
{
    wchar_t v[64]{};
    DWORD size = sizeof v;
    return RegGetValueW(HKEY_LOCAL_MACHINE, kUninstallKey, L"DisplayVersion", RRF_RT_REG_SZ, nullptr, v, &size) == ERROR_SUCCESS ? v : L"";
}

static void Register(const std::wstring& dir)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return Log(L"cannot write the Apps entry");
    SetString(k, L"DisplayName", L"Pico");
    SetString(k, L"DisplayVersion", kVersion);
    SetString(k, L"Publisher", L"Pico");
    SetString(k, L"InstallLocation", dir);
    SetString(k, L"DisplayIcon", dir + L"\\Pico.exe");
    SetString(k, L"UninstallString", L"\"" + dir + L"\\Uninstall.exe\"");
    const DWORD one = 1, kb = 60 * 1024;   // shortcut: a fixed size estimate; count the files if it matters
    RegSetValueExW(k, L"NoModify", 0, REG_DWORD, (const BYTE*)&one, 4);
    RegSetValueExW(k, L"NoRepair", 0, REG_DWORD, (const BYTE*)&one, 4);
    RegSetValueExW(k, L"EstimatedSize", 0, REG_DWORD, (const BYTE*)&kb, 4);
    RegCloseKey(k);
}

static void Shortcut(const std::wstring& dir)
{
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    const std::wstring hub = dir + L"\\Hub\\Pico.exe";
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return;
    link->SetPath(hub.c_str());
    link->SetWorkingDirectory((dir + L"\\Hub").c_str());
    link->SetDescription(L"Pico settings");
    ComPtr<IPropertyStore> props;   // same app ID as the Hub's window, so a pinned Hub matches it
    PROPVARIANT id;
    if (SUCCEEDED(link.As(&props)) && SUCCEEDED(InitPropVariantFromString(PICO_APP_ID, &id))) {
        props->SetValue(PKEY_AppUserModel_ID, id);
        props->Commit();
        PropVariantClear(&id);
    }
    if (SUCCEEDED(link.As(&file))) file->Save(ShortcutPath().c_str(), TRUE);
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

static bool Windows10()
{
    wchar_t build[16]{};
    DWORD size = sizeof build;
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber", RRF_RT_REG_SZ, nullptr, build, &size);
    return _wtoi(build) < 22000;
}

// ---- install and uninstall ----

static int Install(const std::vector<BYTE>& payload, bool update)
{
    const std::wstring dir = KnownFolder(FOLDERID_ProgramFiles) + L"\\Pico", have = InstalledVersion();
    Log(L"install %ls over %ls into %ls%ls", kVersion, have.empty() ? L"nothing" : have.c_str(), dir.c_str(), update ? L" (update)" : L"");
    if (!update) {
        std::wstring ask = have.empty() ? L"Install Pico " + std::wstring(kVersion) + L" into " + dir + L"?"
                                        : L"Update Pico from " + have + L" to " + kVersion + L"?";
        if (Windows10()) ask += L"\n\nWindows 10 support is experimental: PicoStart and PicoBar are untested there.";
        if (Message(ask, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return 1;
    }
    const bool picodWasRunning = StopAll(dir);
    RemoveOldLayout(dir);
    if (!Extract(payload, dir)) {
        Message(L"Pico could not be fully installed. Details: %TEMP%\\PicoSetup.log", MB_ICONERROR);
        return 2;
    }
    Register(dir);
    Shortcut(dir);
    if (picodWasRunning) RunAsUser(dir + L"\\Pico.exe", L"");
    const bool hub = RunAsUser(dir + L"\\Hub\\Pico.exe", L"");
    Log(L"installed; restart needed %d", g_restartNeeded);
    if (!update || g_restartNeeded) {
        std::wstring done = L"Pico " + std::wstring(kVersion) + L" is installed.";
        if (!hub) done += L" Open Pico Hub from Start to turn the apps on.";
        if (g_restartNeeded) done += L"\n\nRestart your PC to finish: explorer still holds parts of the previous version.";
        Message(done, MB_ICONINFORMATION);
    }
    return 0;
}

static int Uninstall()
{
    const std::wstring dir = ExeDir();
    Log(L"uninstall from %ls", dir.c_str());
    if (Message(L"Remove Pico from this PC?", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return 1;
    StopAll(dir);
    // PicoStart blocks the stock Start menu while it is on; this lifts the block for every user.
    if (GetFileAttributesW((dir + L"\\PicoStart\\Pico.exe").c_str()) != INVALID_FILE_ATTRIBUTES) RunAndWait(dir + L"\\PicoStart\\Pico.exe", L"-stock on");
    RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"Pico");
    if (Message(L"Keep your Pico settings, in case you install it again?", MB_YESNO | MB_ICONQUESTION) == IDNO) {
        const std::wstring appData = KnownFolder(FOLDERID_RoamingAppData);
        for (const wchar_t* app : { L"PicoStart", L"PicoShot", L"PicoBar" }) DeleteTree(appData + L"\\" + app);
    }
    DeleteFileW(ShortcutPath().c_str());
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kUninstallKey);
    DeleteTree(dir);   // Uninstall.exe and explorer's DLLs go at the next restart
    Message(L"Pico is removed. Restart your PC to finish: the taskbar gets its Windows look back and the last files are deleted.",
            MB_ICONINFORMATION);
    return 0;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmd, int)
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 3;
    const std::vector<BYTE> payload = Payload();
    if (payload.empty()) {
        if (FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_PAYLOAD), MAKEINTRESOURCEW(10))) {
            Message(L"This installer is damaged. Download it again.", MB_ICONERROR);
            return 2;
        }
        return Uninstall();
    }
    return Install(payload, wcsstr(cmd, L"/update") != nullptr);
}

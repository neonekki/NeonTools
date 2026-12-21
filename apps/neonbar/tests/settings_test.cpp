// NeonBar settings test. Checks the INI mapping, then reads the file from inside an AppContainer,
// as ShellExperienceHost does, to prove %APPDATA% expands there and the folder grant works.
// Build and run (x64 tools prompt, from apps\neonbar):
//   cl /nologo /EHsc /DUNICODE /D_UNICODE /I..\..\libs\neonlib tests\settings_test.cpp ..\..\libs\neonlib\ini.cpp advapi32.lib userenv.lib && settings_test.exe
// It uses a scratch folder %APPDATA%\NeonBarTest and removes it and its AppContainer profile at the end.
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <userenv.h>
#include <stdio.h>
#include "../settings_ini.h"

static int g_fail = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); g_fail++; } } while (0)

static const wchar_t kDir[] = L"%APPDATA%\\NeonBarTest";
static const wchar_t kFile[] = L"%APPDATA%\\NeonBarTest\\settings.ini";

static int ReadInContainer()   // child: runs inside the AppContainer
{
    wchar_t path[MAX_PATH];
    ExpandEnvironmentStringsW(kFile, path, MAX_PATH);
    IniDoc d;
    IniInit(&d);
    const IniLoadResult r = IniLoadFile(&d, path);
    DWORD mode = 99, color = 0;
    const bool ok = r == INI_OK && IniReadDword(&d, L"PreviewMode", &mode) && IniReadDword(&d, L"MenuColor", &color);
    IniFree(&d);
    return ok && mode == 2 && color == 0x123456 ? 0 : 10 + r;
}

int wmain(int argc, wchar_t** argv)
{
    if (argc > 1 && !lstrcmpW(argv[1], L"--child")) return ReadInContainer();

    // 1. mapping round trip, and invalid values fall back to the caller's default
    IniDoc d;
    IniInit(&d);
    IniLoadText(&d, kIniTemplate);
    CHECK(IniWriteDword(&d, L"TaskbarColor", 0xABCDEF));
    CHECK(IniWriteDword(&d, L"RemoveSeparator", 0));
    CHECK(IniWriteDword(&d, L"PreviewMode", 2));
    CHECK(IniWriteDword(&d, L"MenuColor", 0x123456));
    CHECK(IniWriteDword(&d, L"BackgroundMode", 1));
    CHECK(!IniWriteDword(&d, L"PreviewMode", 7));
    DWORD v = 0;
    CHECK(IniReadDword(&d, L"TaskbarColor", &v) && v == 0xABCDEF);
    CHECK(IniReadDword(&d, L"RemoveSeparator", &v) && v == 0);
    CHECK(IniReadDword(&d, L"PreviewMode", &v) && v == 2);
    CHECK(IniReadDword(&d, L"BackgroundMode", &v) && v == 1);
    wchar_t s[32];
    CHECK(IniGet(&d, L"preview", L"mode", s, 32) && !lstrcmpW(s, L"color"));
    CHECK(IniGet(&d, L"taskbar", L"color", s, 32) && !lstrcmpW(s, L"#ABCDEF"));
    IniSet(&d, L"taskbar", L"opacity", L"250");
    CHECK(IniReadDword(&d, L"TaskbarOpacity", &v) && v == 100);   // clamped
    IniSet(&d, L"taskbar", L"opacity", L"lots");
    v = 42;
    CHECK(!IniReadDword(&d, L"TaskbarOpacity", &v) && v == 42);  // invalid: default kept
    CHECK(!IniReadDword(&d, L"NoSuchValue", &v));

    // 2. the AppContainer reads the file
    wchar_t dir[MAX_PATH], file[MAX_PATH], exe[MAX_PATH];
    ExpandEnvironmentStringsW(kDir, dir, MAX_PATH);
    ExpandEnvironmentStringsW(kFile, file, MAX_PATH);
    CreateDirectoryW(dir, nullptr);
    CHECK(IniSaveFile(&d, file));
    IniFree(&d);

    PSID all = nullptr;
    ConvertStringSidToSidW(L"S-1-15-2-1", &all);
    PACL oldDacl = nullptr, newDacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    GetNamedSecurityInfoW(dir, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &oldDacl, nullptr, &sd);
    EXPLICIT_ACCESSW ea = {};
    ea.grfAccessPermissions = GENERIC_READ;
    ea.grfAccessMode = GRANT_ACCESS;
    ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;   // same grant TaskbarLite.exe makes
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    ea.Trustee.ptstrName = (LPWSTR)all;
    CHECK(SetEntriesInAclW(1, &ea, oldDacl, &newDacl) == ERROR_SUCCESS);
    CHECK(SetNamedSecurityInfoW(dir, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, newDacl, nullptr) == ERROR_SUCCESS);
    LocalFree(newDacl);
    LocalFree(sd);

    // The exe must be readable from the container too: copy it into the granted folder.
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    swprintf(exe, MAX_PATH, L"%s\\child.exe", dir);
    CHECK(CopyFileW(self, exe, FALSE));
    {
        PACL o = nullptr, n = nullptr;
        PSECURITY_DESCRIPTOR sd2 = nullptr;
        GetNamedSecurityInfoW(exe, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &o, nullptr, &sd2);
        ea.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
        ea.grfInheritance = NO_INHERITANCE;
        SetEntriesInAclW(1, &ea, o, &n);
        SetNamedSecurityInfoW(exe, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, n, nullptr);
        LocalFree(n);
        LocalFree(sd2);
    }

    const wchar_t* name = L"NeonBar.SettingsTest";
    PSID container = nullptr;
    DeleteAppContainerProfile(name);
    HRESULT hr = CreateAppContainerProfile(name, name, name, nullptr, 0, &container);
    CHECK(SUCCEEDED(hr));
    DWORD code = 999;
    if (SUCCEEDED(hr)) {
        SECURITY_CAPABILITIES caps = {};
        caps.AppContainerSid = container;
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        auto list = (LPPROC_THREAD_ATTRIBUTE_LIST)HeapAlloc(GetProcessHeap(), 0, size);
        InitializeProcThreadAttributeList(list, 1, 0, &size);
        UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &caps, sizeof(caps), nullptr, nullptr);
        STARTUPINFOEXW si = {};
        si.StartupInfo.cb = sizeof(si);
        si.lpAttributeList = list;
        PROCESS_INFORMATION pi = {};
        wchar_t cmd[MAX_PATH + 16];
        swprintf(cmd, MAX_PATH + 16, L"\"%s\" --child", exe);
        if (CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &si.StartupInfo, &pi)) {
            WaitForSingleObject(pi.hProcess, 10000);
            GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        } else {
            printf("CreateProcess in AppContainer failed (%lu)\n", GetLastError());
        }
        DeleteProcThreadAttributeList(list);
        HeapFree(GetProcessHeap(), 0, list);
        FreeSid(container);
        DeleteAppContainerProfile(name);
    }
    printf("AppContainer read: exit code %lu (0 = read the right values)\n", code);
    CHECK(code == 0);

    DeleteFileW(exe);
    DeleteFileW(file);
    RemoveDirectoryW(dir);
    LocalFree(all);
    printf(g_fail ? "%d FAILED\n" : "ALL PASSED\n", g_fail);
    return g_fail;
}

#include "startup.h"
#include "common/paths.h"
#include <windows.h>
#include <strsafe.h>

static const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t kValue[] = L"NeonTools";

// Setup's "Start NeonTools when anyone signs in" task writes the same value under HKLM. Then that one starts
// Neond for every user, and a per-user value would only start a second copy that exits at once.
static bool MachineRun()
{
    return RegGetValueW(HKEY_LOCAL_MACHINE, kRunKey, kValue, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

bool StartupApply(bool enable)
{
    if (MachineRun()) enable = false;
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE,
                        nullptr, &key, nullptr) != ERROR_SUCCESS)
        return false;
    bool ok;
    if (enable) {
        wchar_t want[MAX_PATH + 32];
        StringCchPrintfW(want, ARRAYSIZE(want), L"\"%s\\NeonTools.exe\"", PathExeDir());
        wchar_t have[MAX_PATH + 32];
        DWORD size = sizeof(have), type = 0;
        LSTATUS st = RegQueryValueExW(key, kValue, nullptr, &type, (BYTE*)have, &size);
        bool same = st == ERROR_SUCCESS && type == REG_SZ && lstrcmpiW(have, want) == 0;
        ok = same || RegSetValueExW(key, kValue, 0, REG_SZ, (const BYTE*)want,
                                    (DWORD)((lstrlenW(want) + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    } else {
        LSTATUS st = RegDeleteValueW(key, kValue);
        ok = st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND;
    }
    RegCloseKey(key);
    return ok;
}

bool StartupIsRegistered()
{
    return MachineRun() || RegGetValueW(HKEY_CURRENT_USER, kRunKey, kValue, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

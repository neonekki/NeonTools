// Typed values on top of ini.h: true/false, integers, #RRGGBB colors and named choices.
// A value that does not parse counts as missing, so the caller keeps its default.
#pragma once
#include "ini.h"
#include <stdlib.h>
#include <wchar.h>

inline bool IniGetBool(const IniDoc* d, const wchar_t* sec, const wchar_t* key, bool* out)
{
    wchar_t v[16];
    if (!IniGet(d, sec, key, v, 16)) return false;
    if (!_wcsicmp(v, L"true")) { *out = true; return true; }
    if (!_wcsicmp(v, L"false")) { *out = false; return true; }
    return false;
}

// Out-of-range values are clamped.
inline bool IniGetInt(const IniDoc* d, const wchar_t* sec, const wchar_t* key, int lo, int hi, int* out)
{
    wchar_t v[24], *end;
    if (!IniGet(d, sec, key, v, 24) || !v[0]) return false;
    long n = wcstol(v, &end, 10);
    if (*end) return false;
    *out = n < lo ? lo : n > hi ? hi : (int)n;
    return true;
}

// #RRGGBB, returned as 0xRRGGBB.
inline bool IniGetColor(const IniDoc* d, const wchar_t* sec, const wchar_t* key, unsigned* out)
{
    wchar_t v[16], *end;
    if (!IniGet(d, sec, key, v, 16) || v[0] != L'#' || wcslen(v) != 7) return false;
    unsigned long n = wcstoul(v + 1, &end, 16);
    if (*end) return false;
    *out = (unsigned)n;
    return true;
}

// names[i] is the text for value i.
inline bool IniGetChoice(const IniDoc* d, const wchar_t* sec, const wchar_t* key, const wchar_t* const* names, int count, int* out)
{
    wchar_t v[64];
    if (!IniGet(d, sec, key, v, 64)) return false;
    for (int i = 0; i < count; i++)
        if (!_wcsicmp(v, names[i])) { *out = i; return true; }
    return false;
}

inline bool IniSetBool(IniDoc* d, const wchar_t* sec, const wchar_t* key, bool v) { return IniSet(d, sec, key, v ? L"true" : L"false"); }

inline bool IniSetInt(IniDoc* d, const wchar_t* sec, const wchar_t* key, int v)
{
    wchar_t s[16];
    swprintf(s, 16, L"%d", v);
    return IniSet(d, sec, key, s);
}

inline bool IniSetColor(IniDoc* d, const wchar_t* sec, const wchar_t* key, unsigned rgb)
{
    wchar_t s[16];
    swprintf(s, 16, L"#%06X", rgb & 0xFFFFFF);
    return IniSet(d, sec, key, s);
}

#include "core/filename.h"

static bool Append(wchar_t* out, int cch, int* len, const wchar_t* s)
{
    int l = lstrlenW(s);
    if (*len + l >= cch) return false;
    CopyMemory(out + *len, s, (size_t)l * sizeof(wchar_t));
    *len += l;
    out[*len] = 0;
    return true;
}

static bool AppendNum(wchar_t* out, int cch, int* len, int v, int digits)
{
    wchar_t fmt[8], buf[16];
    wsprintfW(fmt, L"%%0%dd", digits);
    wsprintfW(buf, fmt, v);
    return Append(out, cch, len, buf);
}

bool ExpandPattern(const wchar_t* p, const NameTokens* t, int n, wchar_t* out, int cch)
{
    int len = 0;
    if (cch < 1) return false;
    out[0] = 0;
    while (*p) {
        if (*p == L'{') {
            const wchar_t* end = p + 1;
            while (*end && *end != L'}') end++;
            if (*end == L'}') {
                int tl = (int)(end - p - 1);
                const wchar_t* name = p + 1;
                bool ok = true, known = true;
                auto is = [&](const wchar_t* s) {
                    return tl == lstrlenW(s) && CompareStringOrdinal(name, tl, s, tl, FALSE) == CSTR_EQUAL;
                };
                if (is(L"yyyy")) ok = AppendNum(out, cch, &len, t->time.wYear, 4);
                else if (is(L"MM")) ok = AppendNum(out, cch, &len, t->time.wMonth, 2);
                else if (is(L"dd")) ok = AppendNum(out, cch, &len, t->time.wDay, 2);
                else if (is(L"HH")) ok = AppendNum(out, cch, &len, t->time.wHour, 2);
                else if (is(L"mm")) ok = AppendNum(out, cch, &len, t->time.wMinute, 2);
                else if (is(L"ss")) ok = AppendNum(out, cch, &len, t->time.wSecond, 2);
                else if (is(L"ms")) ok = AppendNum(out, cch, &len, t->time.wMilliseconds, 3);
                else if (is(L"n")) ok = AppendNum(out, cch, &len, n, 1);
                else if (is(L"mode")) ok = Append(out, cch, &len, t->mode ? t->mode : L"");
                else if (is(L"monitor")) ok = AppendNum(out, cch, &len, t->monitor, 1);
                else known = false;
                if (!ok) return false;
                if (known) {
                    p = end + 1;
                    continue;
                }
            }
        }
        if (len + 1 >= cch) return false;
        out[len++] = *p++;
        out[len] = 0;
    }
    return true;
}

bool PatternHasCounter(const wchar_t* p)
{
    for (; *p; p++)
        if (p[0] == L'{' && p[1] == L'n' && p[2] == L'}') return true;
    return false;
}

void DateSubfolder(const SYSTEMTIME* t, wchar_t out[8])
{
    wsprintfW(out, L"%04d-%02d", t->wYear, t->wMonth);
}

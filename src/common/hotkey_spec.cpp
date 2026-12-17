#include "common/hotkey_spec.h"

struct NamedKey { const wchar_t* name; UINT vk; };

static const NamedKey kKeys[] = {
    { L"PrintScreen", VK_SNAPSHOT }, { L"PrtSc", VK_SNAPSHOT }, { L"Pause", VK_PAUSE },
    { L"Insert", VK_INSERT }, { L"Delete", VK_DELETE }, { L"Home", VK_HOME }, { L"End", VK_END },
    { L"PageUp", VK_PRIOR }, { L"PageDown", VK_NEXT }, { L"Space", VK_SPACE },
};

static bool Eq(const wchar_t* a, int n, const wchar_t* b)
{
    return lstrlenW(b) == n && CompareStringOrdinal(a, n, b, n, TRUE) == CSTR_EQUAL;
}

static UINT KeyFromToken(const wchar_t* t, int n)
{
    if (n == 1) {
        wchar_t c = t[0];
        if (c >= L'a' && c <= L'z') c = (wchar_t)(c - L'a' + L'A');
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) return (UINT)c;
        return 0;
    }
    if ((t[0] == L'F' || t[0] == L'f') && n <= 3) {
        int num = 0;
        for (int i = 1; i < n; i++) {
            if (t[i] < L'0' || t[i] > L'9') return 0;
            num = num * 10 + (t[i] - L'0');
        }
        if (num >= 1 && num <= 24) return VK_F1 + (UINT)(num - 1);
        return 0;
    }
    for (const NamedKey& k : kKeys)
        if (Eq(t, n, k.name)) return k.vk;
    return 0;
}

bool ParseHotkey(const wchar_t* text, HotkeySpec* out)
{
    UINT mods = 0, vk = 0;
    const wchar_t* p = text;
    for (;;) {
        while (*p == L' ' || *p == L'\t') p++;
        const wchar_t* s = p;
        while (*p && *p != L'+') p++;
        const wchar_t* e = p;
        while (e > s && (e[-1] == L' ' || e[-1] == L'\t')) e--;
        int n = (int)(e - s);
        if (n == 0) return false;   // empty token: "Win+" or "++"
        UINT m = Eq(s, n, L"Win") || Eq(s, n, L"Windows") ? MOD_WIN
               : Eq(s, n, L"Ctrl") || Eq(s, n, L"Control") ? MOD_CONTROL
               : Eq(s, n, L"Alt") ? MOD_ALT
               : Eq(s, n, L"Shift") ? MOD_SHIFT : 0;
        if (m) {
            if (mods & m) return false;   // repeated modifier
            mods |= m;
        } else {
            if (vk) return false;         // second key
            vk = KeyFromToken(s, n);
            if (!vk) return false;
        }
        if (!*p) break;
        p++;   // skip '+'
    }
    if (!vk) return false;
    bool typingKey = (vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || vk == VK_SPACE;
    if (typingKey && !(mods & (MOD_WIN | MOD_CONTROL | MOD_ALT))) return false;
    out->mods = mods;
    out->vk = vk;
    return true;
}

bool FormatHotkey(const HotkeySpec* spec, wchar_t* out, int cch)
{
    wchar_t buf[64] = L"";
    if (spec->mods & MOD_WIN) lstrcatW(buf, L"Win+");
    if (spec->mods & MOD_CONTROL) lstrcatW(buf, L"Ctrl+");
    if (spec->mods & MOD_ALT) lstrcatW(buf, L"Alt+");
    if (spec->mods & MOD_SHIFT) lstrcatW(buf, L"Shift+");
    wchar_t key[16] = L"";
    UINT vk = spec->vk;
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) { key[0] = (wchar_t)vk; key[1] = 0; }
    else if (vk >= VK_F1 && vk <= VK_F24) wsprintfW(key, L"F%u", vk - VK_F1 + 1);
    else {
        for (const NamedKey& k : kKeys) if (k.vk == vk) { lstrcpyW(key, k.name); break; }
        if (!key[0]) wsprintfW(key, L"VK%02X", vk);
    }
    lstrcatW(buf, key);
    if (lstrlenW(buf) >= cch) return false;
    lstrcpyW(out, buf);
    return true;
}

bool IsWindowsSnipHotkey(const HotkeySpec* spec)
{
    return spec->mods == (MOD_WIN | MOD_SHIFT) && spec->vk == 'S';
}

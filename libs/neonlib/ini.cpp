#include "ini.h"

static const int kMaxFileBytes = 1024 * 1024;

static void* Alloc(size_t bytes) { return HeapAlloc(GetProcessHeap(), 0, bytes); }
static void Free(void* p) { if (p) HeapFree(GetProcessHeap(), 0, p); }

static bool IsWs(wchar_t c) { return c == L' ' || c == L'\t'; }

void IniInit(IniDoc* doc)
{
    static wchar_t empty[1] = { 0 };
    doc->text = empty;
    doc->len = 0;
    doc->cap = 0;   // 0 marks the shared empty buffer
    doc->bom = false;
}

void IniFree(IniDoc* doc)
{
    if (doc->cap) Free(doc->text);
    IniInit(doc);
}

static bool Reserve(IniDoc* doc, int chars)   // chars excludes the terminator
{
    if (doc->cap > chars) return true;
    int cap = doc->cap ? doc->cap : 256;
    while (cap <= chars) cap *= 2;
    wchar_t* p = (wchar_t*)Alloc((size_t)cap * sizeof(wchar_t));
    if (!p) return false;
    CopyMemory(p, doc->text, (size_t)(doc->len + 1) * sizeof(wchar_t));
    if (doc->cap) Free(doc->text);
    doc->text = p;
    doc->cap = cap;
    return true;
}

// Replaces text[start, end) with ins[0, insLen).
static bool Splice(IniDoc* doc, int start, int end, const wchar_t* ins, int insLen)
{
    int newLen = doc->len - (end - start) + insLen;
    if (!Reserve(doc, newLen)) return false;
    MoveMemory(doc->text + start + insLen, doc->text + end, (size_t)(doc->len - end + 1) * sizeof(wchar_t));
    CopyMemory(doc->text + start, ins, (size_t)insLen * sizeof(wchar_t));
    doc->len = newLen;
    return true;
}

bool IniLoadText(IniDoc* doc, const wchar_t* text)
{
    IniFree(doc);
    int n = lstrlenW(text);
    if (!Reserve(doc, n)) return false;
    CopyMemory(doc->text, text, (size_t)(n + 1) * sizeof(wchar_t));
    doc->len = n;
    return true;
}

bool IniLoadUtf8(IniDoc* doc, const char* bytes, int count)
{
    IniFree(doc);
    bool bom = count >= 3 && (BYTE)bytes[0] == 0xEF && (BYTE)bytes[1] == 0xBB && (BYTE)bytes[2] == 0xBF;
    if (bom) { bytes += 3; count -= 3; }
    doc->bom = bom;
    if (count == 0) return true;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, count, nullptr, 0);
    if (n <= 0 || !Reserve(doc, n)) { doc->bom = false; return false; }
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, count, doc->text, n);
    doc->text[n] = 0;
    doc->len = n;
    return true;
}

IniLoadResult IniLoadFile(IniDoc* doc, const wchar_t* path)
{
    IniFree(doc);
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        return (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) ? INI_MISSING : INI_READ_ERROR;
    }
    LARGE_INTEGER size;
    IniLoadResult result = INI_READ_ERROR;
    if (GetFileSizeEx(f, &size) && size.QuadPart <= kMaxFileBytes) {
        DWORD n = (DWORD)size.QuadPart, got = 0;
        char* buf = (char*)Alloc(n ? n : 1);
        if (buf && ReadFile(f, buf, n, &got, nullptr) && got == n)
            result = IniLoadUtf8(doc, buf, (int)n) ? INI_OK : INI_BAD_ENCODING;
        Free(buf);
    }
    CloseHandle(f);
    if (result != INI_OK) IniFree(doc);
    return result;
}

bool IniSaveFile(const IniDoc* doc, const wchar_t* path)
{
    int n = doc->len ? WideCharToMultiByte(CP_UTF8, 0, doc->text, doc->len, nullptr, 0, nullptr, nullptr) : 0;
    char* buf = (char*)Alloc((size_t)n + 3);
    if (!buf) return false;
    int off = 0;
    if (doc->bom) { CopyMemory(buf, "\xEF\xBB\xBF", 3); off = 3; }
    if (n) WideCharToMultiByte(CP_UTF8, 0, doc->text, doc->len, buf + off, n, nullptr, nullptr);

    wchar_t tmp[MAX_PATH + 8];
    if (lstrlenW(path) >= MAX_PATH) { Free(buf); return false; }
    lstrcpyW(tmp, path);
    lstrcatW(tmp, L".tmp");
    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) { Free(buf); return false; }
    DWORD written = 0;
    BOOL ok = WriteFile(f, buf, (DWORD)(n + off), &written, nullptr) && written == (DWORD)(n + off);
    ok = ok && FlushFileBuffers(f);
    CloseHandle(f);
    Free(buf);
    if (ok) {
        // ReplaceFileW keeps the original file's attributes and ACL. MoveFileExW covers a missing target.
        ok = ReplaceFileW(path, tmp, nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)
          || MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    }
    if (!ok) DeleteFileW(tmp);
    return ok != FALSE;
}

enum LineKind { LINE_BLANK, LINE_COMMENT, LINE_SECTION, LINE_KEY, LINE_OTHER };

struct Line {
    int start, end, next;        // end excludes the line break, next is the start of the next line
    LineKind kind;
    int nameStart, nameEnd;      // section or key name, trimmed
    int valStart, valEnd;        // value, trimmed, without inline comment
};

static void ParseLine(const wchar_t* t, int len, int pos, Line* L)
{
    L->start = pos;
    int e = pos;
    while (e < len && t[e] != L'\n') e++;
    L->next = e < len ? e + 1 : len;
    if (e > pos && t[e - 1] == L'\r') e--;
    L->end = e;
    L->kind = LINE_OTHER;
    L->nameStart = L->nameEnd = L->valStart = L->valEnd = pos;

    int i = pos;
    while (i < e && IsWs(t[i])) i++;
    if (i == e) { L->kind = LINE_BLANK; return; }
    if (t[i] == L';' || t[i] == L'#') { L->kind = LINE_COMMENT; return; }
    if (t[i] == L'[') {
        int j = i + 1, k = j;
        while (k < e && t[k] != L']') k++;
        if (k == e) return;
        while (j < k && IsWs(t[j])) j++;
        int ke = k;
        while (ke > j && IsWs(t[ke - 1])) ke--;
        L->kind = LINE_SECTION;
        L->nameStart = j;
        L->nameEnd = ke;
        return;
    }
    int eq = i;
    while (eq < e && t[eq] != L'=') eq++;
    if (eq == e) return;
    int ne = eq;
    while (ne > i && IsWs(t[ne - 1])) ne--;
    if (ne == i) return;
    int vs = eq + 1;
    while (vs < e && IsWs(t[vs])) vs++;
    int ve = e;
    for (int k = vs; k < e; k++) {
        if (t[k] == L';' && IsWs(t[k - 1])) { ve = k; break; }
    }
    while (ve > vs && IsWs(t[ve - 1])) ve--;
    L->kind = LINE_KEY;
    L->nameStart = i;
    L->nameEnd = ne;
    L->valStart = vs;
    L->valEnd = ve;
}

static bool NameEq(const wchar_t* t, int s, int e, const wchar_t* name)
{
    int n = lstrlenW(name);
    return n == e - s && CompareStringOrdinal(t + s, n, name, n, TRUE) == CSTR_EQUAL;
}

struct FindResult {
    bool sectionFound;
    int insertPos;     // just after the last key line (or header) of the first matching section
    bool keyFound;
    Line key;
};

static void Find(const IniDoc* doc, const wchar_t* section, const wchar_t* key, FindResult* r)
{
    r->sectionFound = false;
    r->keyFound = false;
    r->insertPos = doc->len;
    bool inSection = false, inFirstBlock = false;
    for (int pos = 0; pos < doc->len;) {
        Line L;
        ParseLine(doc->text, doc->len, pos, &L);
        if (L.kind == LINE_SECTION) {
            inSection = NameEq(doc->text, L.nameStart, L.nameEnd, section);
            inFirstBlock = inSection && !r->sectionFound;
            if (inFirstBlock) { r->sectionFound = true; r->insertPos = L.next; }
        } else if (L.kind == LINE_KEY && inSection) {
            if (inFirstBlock) r->insertPos = L.next;
            if (NameEq(doc->text, L.nameStart, L.nameEnd, key)) {   // the first one wins; insertPos is not needed then
                r->keyFound = true;
                r->key = L;
                return;
            }
        }
        pos = L.next;
    }
}

bool IniGet(const IniDoc* doc, const wchar_t* section, const wchar_t* key, wchar_t* out, int cch)
{
    FindResult r;
    Find(doc, section, key, &r);
    if (!r.keyFound || cch <= 0) return false;
    int n = r.key.valEnd - r.key.valStart;
    if (n > cch - 1) n = cch - 1;
    CopyMemory(out, doc->text + r.key.valStart, (size_t)n * sizeof(wchar_t));
    out[n] = 0;
    return true;
}

static const wchar_t* LineBreak(const IniDoc* doc)
{
    for (int i = 0; i < doc->len; i++)
        if (doc->text[i] == L'\n') return (i > 0 && doc->text[i - 1] == L'\r') ? L"\r\n" : L"\n";
    return L"\r\n";
}

bool IniSet(IniDoc* doc, const wchar_t* section, const wchar_t* key, const wchar_t* value)
{
    // Reject what the parser could not read back: line breaks, and " ;" which starts a comment.
    for (const wchar_t* p = value; *p; p++) {
        if (*p == L'\r' || *p == L'\n') return false;
        if (*p == L';' && p > value && IsWs(p[-1])) return false;
    }
    int vlen = lstrlenW(value);
    FindResult r;
    Find(doc, section, key, &r);

    if (r.keyFound) {
        wchar_t buf[1100];
        if (vlen > 1024) return false;
        lstrcpyW(buf, value);
        int n = vlen;
        // An empty old value sits right before its comment: keep a space so the comment stays a comment.
        if (vlen && r.key.valEnd < r.key.end && doc->text[r.key.valEnd] == L';') buf[n++] = L' ';
        return Splice(doc, r.key.valStart, r.key.valEnd, buf, n);
    }

    const wchar_t* br = LineBreak(doc);
    wchar_t buf[1400];
    if (vlen > 1024 || lstrlenW(key) > 120 || lstrlenW(section) > 120) return false;
    buf[0] = 0;
    int at = r.insertPos;
    bool needBreak = at > 0 && doc->text[at - 1] != L'\n';
    if (r.sectionFound) {
        if (needBreak) lstrcatW(buf, br);
    } else {
        at = doc->len;
        needBreak = at > 0 && doc->text[at - 1] != L'\n';
        if (needBreak) lstrcatW(buf, br);
        if (at > 0) lstrcatW(buf, br);   // blank line before the new section
        lstrcatW(buf, L"[");
        lstrcatW(buf, section);
        lstrcatW(buf, L"]");
        lstrcatW(buf, br);
    }
    lstrcatW(buf, key);
    lstrcatW(buf, L"=");
    lstrcatW(buf, value);
    lstrcatW(buf, br);
    return Splice(doc, at, at, buf, lstrlenW(buf));
}

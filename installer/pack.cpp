// pack.exe <folder> <out.bin>: every file under <folder> in one LZMS-compressed blob, which
// setup.rc embeds in PicoSetup.exe. Blob before compression:
//   "SYNPAK1\0", uint32 file count, then per file: uint16 path length (UTF-16 units),
//   the path relative to <folder>, uint64 size, the bytes.
// Build: cl /nologo /EHsc /O2 /MT pack.cpp cabinet.lib
#include <windows.h>
#include <compressapi.h>
#include <stdio.h>
#include <string>
#include <vector>

static std::vector<BYTE> g_blob;
static uint32_t g_count;

static void Put(const void* p, size_t n) { g_blob.insert(g_blob.end(), (const BYTE*)p, (const BYTE*)p + n); }

static bool Walk(const std::wstring& root, const std::wstring& rel)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((root + rel + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { ok = Walk(root, rel + name + L"\\") && ok; continue; }
        const std::wstring path = rel + name;
        HANDLE f = CreateFileW((root + path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        LARGE_INTEGER size{};
        if (f == INVALID_HANDLE_VALUE || !GetFileSizeEx(f, &size)) { fwprintf(stderr, L"cannot read %ls\n", path.c_str()); ok = false; continue; }
        const uint16_t len = (uint16_t)path.size();
        const uint64_t n = (uint64_t)size.QuadPart;
        Put(&len, 2);
        Put(path.c_str(), len * 2);
        Put(&n, 8);
        const size_t at = g_blob.size();
        g_blob.resize(at + (size_t)n);
        DWORD got = 0;
        ok = ReadFile(f, g_blob.data() + at, (DWORD)n, &got, nullptr) && got == n && ok;
        CloseHandle(f);
        ++g_count;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 3) { fwprintf(stderr, L"usage: pack <folder> <out.bin>\n"); return 2; }
    Put("SYNPAK1", 8);
    Put(&g_count, 4);   // patched below
    if (!Walk(std::wstring(argv[1]) + L"\\", L"")) return 1;
    memcpy(g_blob.data() + 8, &g_count, 4);

    COMPRESSOR_HANDLE c;
    SIZE_T outSize = 0;
    if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &c)) return 1;
    Compress(c, g_blob.data(), g_blob.size(), nullptr, 0, &outSize);
    std::vector<BYTE> out(outSize);
    if (!Compress(c, g_blob.data(), g_blob.size(), out.data(), out.size(), &outSize)) { fwprintf(stderr, L"compress failed %lu\n", GetLastError()); return 1; }
    CloseCompressor(c);

    FILE* f = nullptr;
    if (_wfopen_s(&f, argv[2], L"wb") || !f || fwrite(out.data(), 1, outSize, f) != outSize) return 1;
    fclose(f);
    wprintf(L"packed %u files, %.1f MB -> %.1f MB\n", g_count, g_blob.size() / 1048576.0, outSize / 1048576.0);
    return 0;
}

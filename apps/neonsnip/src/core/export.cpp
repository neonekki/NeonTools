#include "core/export.h"
#include <wincodec.h>
#include <ocidl.h>
#include "common/settings.h"
#include "core/filename.h"

template <class T> static void Release(T*& p)
{
    if (p) { p->Release(); p = nullptr; }
}

// ---- encoding (WIC) ----

static HRESULT SetJpegQuality(IPropertyBag2* props, int quality)
{
    PROPBAG2 opt = {};
    opt.pstrName = (LPOLESTR)L"ImageQuality";
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_R4;
    v.fltVal = quality / 100.0f;
    return props->Write(1, &opt, &v);
}

HRESULT EncodeImage(const Image* img, int format, int jpegQuality, EncodedImage* out)
{
    out->mem = nullptr;
    out->size = 0;
    IWICImagingFactory* f = nullptr;
    IWICBitmap* bmp = nullptr;
    IWICFormatConverter* conv = nullptr;
    IStream* stream = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;
    const GUID& container = format == FORMAT_JPG ? GUID_ContainerFormatJpeg
                          : format == FORMAT_BMP ? GUID_ContainerFormatBmp : GUID_ContainerFormatPng;
    // 24-bit output for every format: the screen has no alpha, and all three encoders take it.
    WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
    STATSTG st = {};

    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    if (SUCCEEDED(hr))
        hr = f->CreateBitmapFromMemory((UINT)img->w, (UINT)img->h, GUID_WICPixelFormat32bppBGR, (UINT)img->w * 4,
                                       (UINT)img->w * 4 * (UINT)img->h, (BYTE*)img->px, &bmp);
    if (SUCCEEDED(hr)) hr = CreateStreamOnHGlobal(nullptr, FALSE, &stream);
    if (SUCCEEDED(hr)) hr = f->CreateEncoder(container, nullptr, &enc);
    if (SUCCEEDED(hr)) hr = enc->Initialize(stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = enc->CreateNewFrame(&frame, &props);
    if (SUCCEEDED(hr) && format == FORMAT_JPG) hr = SetJpegQuality(props, jpegQuality);
    if (SUCCEEDED(hr)) hr = frame->Initialize(props);
    if (SUCCEEDED(hr)) hr = frame->SetSize((UINT)img->w, (UINT)img->h);
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&pf);
    if (SUCCEEDED(hr)) hr = f->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr))
        hr = conv->Initialize(bmp, pf, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(hr)) hr = frame->WriteSource(conv, nullptr);
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = enc->Commit();
    if (SUCCEEDED(hr)) hr = stream->Stat(&st, STATFLAG_NONAME);
    if (SUCCEEDED(hr)) hr = GetHGlobalFromStream(stream, &out->mem);
    if (SUCCEEDED(hr)) {
        out->size = (SIZE_T)st.cbSize.QuadPart;
    } else if (stream) {
        HGLOBAL h = nullptr;
        if (SUCCEEDED(GetHGlobalFromStream(stream, &h)) && h) GlobalFree(h);
        out->mem = nullptr;
    }
    Release(props);
    Release(frame);
    Release(enc);
    Release(stream);   // fDeleteOnRelease is FALSE: the HGLOBAL survives
    Release(conv);
    Release(bmp);
    Release(f);
    return hr;
}

void EncodedFree(EncodedImage* e)
{
    if (e->mem) GlobalFree(e->mem);
    e->mem = nullptr;
    e->size = 0;
}

// ---- clipboard ----

static HGLOBAL CopyGlobal(const EncodedImage* e)
{
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, e->size);
    if (!h) return nullptr;
    void* dst = GlobalLock(h);
    const void* src = GlobalLock(e->mem);
    if (dst && src) CopyMemory(dst, src, e->size);
    if (src) GlobalUnlock(e->mem);
    if (dst) GlobalUnlock(h);
    if (!dst || !src) { GlobalFree(h); return nullptr; }
    return h;
}

// CF_DIBV5: 32 bpp BI_RGB, bottom-up, alpha 255. Windows derives CF_DIB and CF_BITMAP
// from it for programs that ask for those.
static HGLOBAL MakeDibV5(const Image* img)
{
    SIZE_T pixels = (SIZE_T)img->w * img->h * 4;
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPV5HEADER) + pixels);
    if (!h) return nullptr;
    BYTE* p = (BYTE*)GlobalLock(h);
    if (!p) { GlobalFree(h); return nullptr; }
    BITMAPV5HEADER* bh = (BITMAPV5HEADER*)p;
    ZeroMemory(bh, sizeof(*bh));
    bh->bV5Size = sizeof(*bh);
    bh->bV5Width = img->w;
    bh->bV5Height = img->h;   // positive: bottom-up, the layout every reader handles
    bh->bV5Planes = 1;
    bh->bV5BitCount = 32;
    bh->bV5Compression = BI_RGB;
    bh->bV5SizeImage = (DWORD)pixels;
    bh->bV5CSType = LCS_sRGB;
    bh->bV5Intent = LCS_GM_IMAGES;
    DWORD* dst = (DWORD*)(p + sizeof(*bh));
    for (int y = 0; y < img->h; y++) {
        const DWORD* src = img->px + (size_t)(img->h - 1 - y) * img->w;
        DWORD* row = dst + (size_t)y * img->w;
        for (int x = 0; x < img->w; x++) row[x] = src[x] | 0xFF000000u;
    }
    GlobalUnlock(h);
    return h;
}

ClipResult ClipboardPutImage(HWND owner, const Image* img, int formats, const EncodedImage* png)
{
    HGLOBAL hPng = nullptr, hDib = nullptr;
    if (formats & CLIP_PNG) {
        EncodedImage own = {};
        if (png && png->mem) {
            hPng = CopyGlobal(png);
        } else if (SUCCEEDED(EncodeImage(img, FORMAT_PNG, 0, &own))) {
            hPng = own.mem;
        }
        if (!hPng) return CLIP_FAILED;
    }
    if (formats & CLIP_DIB) {
        hDib = MakeDibV5(img);
        if (!hDib) {
            if (hPng) GlobalFree(hPng);
            return CLIP_FAILED;
        }
    }

    // Another program can hold the clipboard open for a moment. Retry for about half a second.
    bool open = false;
    for (int i = 0; i < 25 && !(open = OpenClipboard(owner) != FALSE); i++) Sleep(20);
    if (!open) {
        if (hPng) GlobalFree(hPng);
        if (hDib) GlobalFree(hDib);
        return CLIP_BUSY;
    }
    EmptyClipboard();
    bool ok = true;
    if (hPng) {
        UINT cf = RegisterClipboardFormatW(L"PNG");
        if (cf && SetClipboardData(cf, hPng)) hPng = nullptr;   // the clipboard owns it now
        else ok = false;
    }
    if (hDib) {
        if (SetClipboardData(CF_DIBV5, hDib)) hDib = nullptr;
        else ok = false;
    }
    CloseClipboard();
    if (hPng) GlobalFree(hPng);
    if (hDib) GlobalFree(hDib);
    return ok ? CLIP_OK : CLIP_FAILED;
}

// ---- files ----

static bool BuildPath(wchar_t* out, int cch, const wchar_t* dir, const wchar_t* name, int suffix, const wchar_t* ext)
{
    wchar_t sfx[16] = L"";
    if (suffix > 1) wsprintfW(sfx, L"_%d", suffix);
    if (lstrlenW(dir) + 1 + lstrlenW(name) + lstrlenW(sfx) + 1 + lstrlenW(ext) >= cch) return false;
    wsprintfW(out, L"%s\\%s%s.%s", dir, name, sfx, ext);
    return true;
}

DWORD SaveUnique(const wchar_t* dir, const wchar_t* pattern, const NameTokens* tokens,
                 const wchar_t* ext, const void* bytes, SIZE_T size, wchar_t* outPath, int cch)
{
    bool counter = PatternHasCounter(pattern);
    wchar_t name[MAX_PATH];
    DWORD err = ERROR_FILE_EXISTS;
    for (int k = 1; k <= 9999; k++) {
        // With {n} the counter lives in the name; without it, _k is appended.
        if (!ExpandPattern(pattern, tokens, counter ? k : 1, name, MAX_PATH)) return ERROR_FILENAME_EXCED_RANGE;
        if (!BuildPath(outPath, cch, dir, name, counter ? 1 : k, ext)) return ERROR_FILENAME_EXCED_RANGE;
        HANDLE h = CreateFileW(outPath, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            err = GetLastError();
            if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS) continue;
            return err;
        }
        DWORD written = 0;
        BOOL ok = WriteFile(h, bytes, (DWORD)size, &written, nullptr) && written == size;
        err = ok ? ERROR_SUCCESS : GetLastError();
        CloseHandle(h);
        if (!ok) {
            DeleteFileW(outPath);
            if (err == ERROR_SUCCESS) err = ERROR_WRITE_FAULT;
        }
        return err;
    }
    return err;
}

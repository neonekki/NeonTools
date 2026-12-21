#include "app/saveas.h"
#include <shobjidl.h>
#include "common/log.h"
#include "common/paths.h"
#include "common/protocol.h"
#include "core/export.h"

static const COMDLG_FILTERSPEC kTypes[] = {
    { L"PNG image", L"*.png" },
    { L"JPEG image", L"*.jpg;*.jpeg" },
    { L"Bitmap image", L"*.bmp" },
};

static int FormatForType(UINT index)   // 1-based dialog file type
{
    return index == 2 ? FORMAT_JPG : index == 3 ? FORMAT_BMP : FORMAT_PNG;
}

static UINT TypeForFormat(int format)
{
    return format == FORMAT_JPG ? 2 : format == FORMAT_BMP ? 3 : 1;
}

// FORMAT_* from the extension of path, -1 if it has none of ours.
static int FormatForPath(const wchar_t* path)
{
    const wchar_t* dot = nullptr;
    for (const wchar_t* p = path; *p; p++) {
        if (*p == L'.') dot = p;
        else if (*p == L'\\' || *p == L'/') dot = nullptr;
    }
    if (!dot) return -1;
    if (!lstrcmpiW(dot, L".png")) return FORMAT_PNG;
    if (!lstrcmpiW(dot, L".jpg") || !lstrcmpiW(dot, L".jpeg")) return FORMAT_JPG;
    if (!lstrcmpiW(dot, L".bmp")) return FORMAT_BMP;
    return -1;
}

static DWORD WriteWhole(const wchar_t* path, const void* p, DWORD size)
{
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD written = 0, err = ERROR_SUCCESS;
    if (!WriteFile(f, p, size, &written, nullptr) || written != size) err = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
    if (!CloseHandle(f) && err == ERROR_SUCCESS) err = GetLastError();
    if (err != ERROR_SUCCESS) DeleteFileW(path);   // no half-written image left behind
    return err;
}

static void SetStartFolder(IFileSaveDialog* d, const wchar_t* folder)
{
    if (!folder[0]) return;
    IShellItem* item = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(folder, nullptr, IID_PPV_ARGS(&item)))) {
        d->SetFolder(item);
        item->Release();
    }
}

SaveAsResult SaveAsDialog(HWND owner, const Settings& s, const Image& img, const NameTokens& tokens,
                          wchar_t folder[MAX_PATH], wchar_t outPath[MAX_PATH], EncodedImage* png)
{
    outPath[0] = 0;
    IFileSaveDialog* d = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d));
    if (FAILED(hr)) {
        NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Save As could not open the file dialog (0x%08lX).", (unsigned long)hr);
        return SAVEAS_FAILED;
    }
    wchar_t name[MAX_PATH];
    if (!ExpandPattern(s.filenamePattern, &tokens, 1, name, MAX_PATH)) lstrcpyW(name, L"NeonSnip");
    wchar_t start[MAX_PATH] = L"";
    if (folder[0]) lstrcpynW(start, folder, MAX_PATH);
    else if (PathExpandFolder(s.folder, start, MAX_PATH)) PathEnsureDir(start);
    else start[0] = 0;

    DWORD opts = 0;
    d->GetOptions(&opts);
    d->SetOptions(opts | FOS_OVERWRITEPROMPT | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOREADONLYRETURN);
    d->SetTitle(L"Save screenshot as");
    d->SetFileTypes(ARRAYSIZE(kTypes), kTypes);
    d->SetFileTypeIndex(TypeForFormat(s.format));
    d->SetDefaultExtension(s.format == FORMAT_JPG ? L"jpg" : s.format == FORMAT_BMP ? L"bmp" : L"png");
    d->SetFileName(name);
    SetStartFolder(d, start);

    hr = d->Show(owner);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        d->Release();
        return SAVEAS_CANCELLED;
    }
    IShellItem* item = nullptr;
    PWSTR path = nullptr;
    if (SUCCEEDED(hr)) hr = d->GetResult(&item);
    if (SUCCEEDED(hr)) hr = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
    UINT type = 1;
    d->GetFileTypeIndex(&type);
    if (item) item->Release();
    d->Release();
    if (FAILED(hr) || !path) {
        NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Screenshot not saved: the file dialog failed (0x%08lX).", (unsigned long)hr);
        if (path) CoTaskMemFree(path);
        return SAVEAS_FAILED;
    }
    lstrcpynW(outPath, path, MAX_PATH);
    CoTaskMemFree(path);

    int format = FormatForPath(outPath);
    if (format < 0) format = FormatForType(type);
    EncodedImage bytes = {};
    hr = EncodeImage(&img, format, s.jpegQuality, &bytes);
    if (FAILED(hr)) {
        NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Screenshot not saved: encoding failed (0x%08lX).", (unsigned long)hr);
        return SAVEAS_FAILED;
    }
    const void* p = GlobalLock(bytes.mem);
    DWORD err = p ? WriteWhole(outPath, p, (DWORD)bytes.size) : ERROR_NOT_ENOUGH_MEMORY;
    if (p) GlobalUnlock(bytes.mem);
    if (err == ERROR_SUCCESS && format == FORMAT_PNG) *png = bytes;
    else EncodedFree(&bytes);
    if (err != ERROR_SUCCESS) {
        NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Screenshot not saved to %s (error %lu).", outPath, err);
        return SAVEAS_FAILED;
    }
    // The folder part, for save_as_remember_last_folder.
    lstrcpynW(folder, outPath, MAX_PATH);
    wchar_t* slash = nullptr;
    for (wchar_t* q = folder; *q; q++)
        if (*q == L'\\') slash = q;
    if (slash) *slash = 0;
    LogDebug(L"saved as %s", outPath);
    return SAVEAS_SAVED;
}

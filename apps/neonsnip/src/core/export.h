// Encoding, clipboard and file output. No UI here: every function returns a result code
// and the caller decides how to show it.
#pragma once
#include <windows.h>
#include "core/capture.h"

// Encoded bytes in an HGLOBAL (movable). The clipboard can take ownership of mem.
struct EncodedImage {
    HGLOBAL mem;
    SIZE_T size;
};

// format: FORMAT_PNG, FORMAT_JPG or FORMAT_BMP from settings.h. Needs COM initialized.
// Returns the failing HRESULT, S_OK on success.
HRESULT EncodeImage(const Image* img, int format, int jpegQuality, EncodedImage* out);
void EncodedFree(EncodedImage* e);

// Puts the image on the clipboard. formats: CLIP_PNG and/or CLIP_DIB from settings.h.
// png holds already encoded PNG bytes, or is null and then it is encoded here when
// CLIP_PNG is asked for. The clipboard gets its own copies: png stays the caller's.
// The clipboard keeps the data after this process exits. owner must be a live window.
enum ClipResult { CLIP_OK, CLIP_BUSY, CLIP_FAILED };
ClipResult ClipboardPutImage(HWND owner, const Image* img, int formats, const EncodedImage* png);

struct NameTokens;

// Saves bytes as dir\<pattern expanded>.ext and never overwrites: the file is created with
// CREATE_NEW. A pattern with {n} tries n = 1, 2, 3 and so on. A pattern without {n} tries
// the plain name, then appends _2, _3 and so on. outPath receives the full path.
// Returns ERROR_SUCCESS or the Win32 error of the last attempt.
DWORD SaveUnique(const wchar_t* dir, const wchar_t* pattern, const NameTokens* tokens,
                 const wchar_t* ext, const void* bytes, SIZE_T size, wchar_t* outPath, int cch);

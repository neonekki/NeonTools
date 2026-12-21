// Screen capture. Everything is in physical pixels: the process is per-monitor DPI aware
// v2, so monitor rectangles and cursor positions are physical virtual-screen coordinates.
#pragma once
#include <windows.h>

// 32-bit BGRX pixels, top-down, stride = w * 4. The fourth byte is undefined: GDI leaves
// it 0. Renderers and encoders treat the image as opaque.
struct Image {
    int w, h;
    DWORD* px;
    HBITMAP dib;        // owner of px when the image is a DIB section, else null (px from VirtualAlloc)
};

bool ImageAlloc(Image* img, int w, int h);   // zero-filled (black)
void ImageFree(Image* img);

struct MonitorFrame {
    RECT rc;            // monitor rectangle in virtual-screen pixels
    UINT dpi;           // effective DPI, 96 = 100%
    bool primary;
    Image img;          // rc-sized copy of the screen
};

const int kMaxMonitors = 16;

// One capture method. v1 ships GDI; DXGI Desktop Duplication can be added later
// without touching the overlay.
class ICaptureBackend {
public:
    // Grabs every monitor. Returns the number of frames filled, 0 on failure.
    virtual int GrabAll(MonitorFrame* out, int max, bool includeCursor) = 0;
};

ICaptureBackend* GdiCaptureBackend();

// Frames come out in a fixed order: the primary monitor first, then left to right, then
// top to bottom. Monitor numbers ({monitor}, and the Fullscreen list in Phase 3) follow it.

void FramesFree(MonitorFrame* frames, int count);

// Copies the virtual-screen rectangle r out of the frames. Pixels that no monitor covers
// (gaps between monitors of different sizes) are black. Alpha is set to 255.
bool FramesCrop(const MonitorFrame* frames, int count, RECT r, Image* out);

// 1-based index of the frame that holds most of r (the {monitor} file name token).
int FramesBestMonitor(const MonitorFrame* frames, int count, RECT r);

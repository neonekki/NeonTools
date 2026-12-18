// Pixels for the blur tool: pixelated or blurred copies of the captured screen.
//
// The effect reads the screen through a PixelSource, never the annotations drawn under it,
// so the overlay and the export compute the same pixels. Results are cached per source,
// rectangle, mode and strength, because the overlay repaints the same shape many times.
#pragma once
#include <windows.h>
#include "tools/canvas.h"

// Effect pixels of r: a w * h buffer, w = r width, owned by the cache. Valid until the next
// EffectGet or EffectReset. Null when out of memory or r is empty. Pixelate blocks are
// aligned to grid, the shape's own corner, so clipping r does not move them.
const DWORD* EffectGet(const PixelSource* src, RECT r, POINT grid, int mode, int strength);

// Frees every cached buffer. Call when the source changes or goes away.
void EffectReset();

// The effect itself, on a w * h buffer in place. Pixelate averages blocks of strength
// pixels aligned to the top left; blur runs three box passes of radius strength / 2 in
// each direction, which is close to a Gaussian. Edges repeat the outermost pixels.
// gx, gy: how far the buffer's top left is past the block grid's origin.
bool EffectApply(DWORD* px, int w, int h, int mode, int strength, int gx = 0, int gy = 0);

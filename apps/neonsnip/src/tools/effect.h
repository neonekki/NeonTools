// Pixels for the blur tool: pixelated or blurred copies of the captured screen.
//
// The effect reads through a PixelSource: the screen plus the annotations drawn before the
// blur (DrawShapes in render.h), so the overlay and the export compute the same pixels.
// Results are cached per source, revision, rectangle, mode and strength, because the
// overlay repaints the same shape many times. A source may call EffectGet from its Read
// (a blur under a blur); the entry being filled is skipped meanwhile.
#pragma once
#include <windows.h>
#include "tools/canvas.h"

// Effect pixels of r: a w * h buffer, w = r width, owned by the cache. Valid until the next
// EffectGet or EffectReset. Null when out of memory or r is empty. Pixelate blocks are
// aligned to grid, the shape's own corner, so clipping r does not move them. owner names the
// shape: a new rectangle for the same owner reuses its buffer, so a drag does not fill the cache.
const DWORD* EffectGet(const PixelSource* src, RECT r, POINT grid, int mode, int strength,
                       const void* owner = nullptr);

// Frees every cached buffer. Call when the source changes or goes away.
void EffectReset();

// The effect itself, on a w * h buffer in place. Pixelate averages blocks of strength
// pixels aligned to the top left; blur runs three box passes of radius strength / 2 in
// each direction, which is close to a Gaussian. Edges repeat the outermost pixels.
// gx, gy: how far the buffer's top left is past the block grid's origin.
bool EffectApply(DWORD* px, int w, int h, int mode, int strength, int gx = 0, int gy = 0);

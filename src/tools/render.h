// Draws annotation shapes into a finished image, for export.
#pragma once
#include "core/capture.h"
#include "tools/tool.h"

// img holds the virtual-screen rectangle that starts at origin; shapes are clipped to it.
// Works in bands of rows, so the extra memory is one band. Returns false when GDI or
// memory fails; img may then be partly drawn.
bool RenderShapes(const Shape* shapes, int count, Image* img, POINT origin);

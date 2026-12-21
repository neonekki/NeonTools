// The animation styles (Settings::anim), as data. main.cpp plays them on the compositor, so they run at the display's refresh
// rate (360 Hz on a 360 Hz monitor) while NeonStart itself stays idle.
#pragma once
#include "neonstart.h"

// A cubic bezier with a duration in ms, or with zeta > 0 a spring: damping ratio (1: no overshoot) and period in ms.
struct Curve {
  int time;
  float x1, y1, x2, y2, zeta = 0;
};
constexpr Curve Sprung(float zeta, int period) { return {period, 0, 0, 1, 1, zeta}; }

struct Style {
  wchar_t const* name;
  // The panel starts `rise` DIPs lower, at scale sx × sy and tilted by `tilt` degrees around its bottom edge. unfold: it is
  // revealed from the taskbar up (Bar: from the middle out).
  Curve open;
  float rise, sx, sy, tilt;
  bool unfold;
  int fade, out;  // ms: opacity on open, and the whole close
  // Contents land one by one, `step` ms apart, from (dx, dy) and scale `size`. 0: they come with the panel.
  int step;
  float dx, dy, size;
  Curve item;
  Curve move, page, fit;  // the hover highlight, pages and popups, Bar's resize
  bool stretch;           // the highlight spans both items on its way to the next
  float pop;              // scale of the hovered item's icon
};

constexpr Curve kGlideMove{90, .2f, 0, 0, 1}, kGlidePage{140, .1f, .9f, .2f, 1}, kGlideFit{180, .16f, 1, .3f, 1};
constexpr Curve kLiveMove{150, .2f, 1.25f, .4f, 1}, kLivePage{220, .2f, 1.3f, .35f, 1}, kLiveFit{260, .2f, 1.15f, .35f, 1};

// The first 4 are the original styles; "2" marks their remakes on springs. Order: kMotions in prefs.cpp, enum Motion in main.cpp.
constexpr Style kStyles[kMotionCount] = {
    {L"Instant", kGlidePage, 0, 1, 1, 0, false, 0, 0, 0, 0, 0, 1, kGlidePage, kGlideMove, kGlidePage, kGlideFit, false, 1},
    {L"Snappy", kGlidePage, 12, 1, 1, 0, false, 90, 90, 0, 0, 0, 1, kGlidePage, kGlideMove, kGlidePage, kGlideFit, false, 1.08f},
    {L"Springy", {220, .2f, 1.6f, .4f, 1}, 12, 1, 1, 0, false, 90, 90, 0, 0, 0, 1, kLivePage, kLiveMove, kLivePage, kLiveFit, false, 1.12f},
    {L"Cascade", {280, .1f, .9f, .2f, 1}, 70, 1, 1, 0, false, 160, 90, 0, 0, 0, 1, kGlidePage, kGlideMove, kGlidePage, kGlideFit, false, 1.08f},
    {L"Snappy 2", Sprung(1, 150), 12, .985f, .985f, 0, false, 70, 80, 5, 0, 8, 1, Sprung(1, 150), Sprung(1, 90), Sprung(1, 140), Sprung(1, 160), false, 1.1f},
    {L"Springy 2", Sprung(.6f, 260), 12, .93f, .93f, 0, false, 80, 100, 9, 0, 14, .94f, Sprung(.58f, 260), Sprung(.62f, 170), Sprung(.66f, 230), Sprung(.7f, 230), true, 1.18f},
    {L"Cascade 2", Sprung(.85f, 300), 48, 1, 1, 0, false, 130, 120, 14, 0, 30, .88f, Sprung(.62f, 330), Sprung(.8f, 150), Sprung(.8f, 230), Sprung(.85f, 230), false, 1.15f},
    {L"Fluid", Sprung(.88f, 340), 8, .9f, .9f, 0, false, 110, 140, 8, 0, 12, .97f, Sprung(.85f, 320), Sprung(.85f, 190), Sprung(.88f, 280), Sprung(.88f, 280), true, 1.14f},
    {L"Jelly", Sprung(.4f, 300), 6, 1.05f, .84f, 0, false, 70, 110, 10, 0, 10, .86f, Sprung(.42f, 280), Sprung(.45f, 200), Sprung(.48f, 260), Sprung(.55f, 260), true, 1.24f},
    {L"Zoom", Sprung(.82f, 280), 0, .35f, .35f, 0, false, 110, 130, 8, 0, 0, .6f, Sprung(.7f, 260), Sprung(.85f, 140), Sprung(.8f, 220), Sprung(.85f, 220), false, 1.2f},
    {L"Unfold", Sprung(1, 330), 0, 1, 1, 0, true, 40, 130, 12, 0, 18, 1, Sprung(.9f, 280), Sprung(.95f, 140), Sprung(1, 230), Sprung(1, 230), false, 1.1f},
    {L"Wave", Sprung(.9f, 240), 14, 1, 1, 0, false, 110, 110, 12, -46, 0, 1, Sprung(.66f, 340), Sprung(.7f, 170), Sprung(.75f, 250), Sprung(.8f, 230), true, 1.14f},
    {L"Flip", Sprung(.72f, 380), 0, 1, 1, 62, false, 90, 140, 10, 0, 16, 1, Sprung(.75f, 300), Sprung(.8f, 150), Sprung(.75f, 240), Sprung(.85f, 230), false, 1.15f},
    {L"Bounce", Sprung(.55f, 340), 120, 1, 1, 0, false, 80, 130, 10, 0, 22, .92f, Sprung(.45f, 300), Sprung(.5f, 180), Sprung(.52f, 250), Sprung(.6f, 240), false, 1.22f},
};
static_assert(kStyles[kMotionCount - 1].name != nullptr);

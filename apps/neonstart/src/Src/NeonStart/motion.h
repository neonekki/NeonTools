// The animation styles (Settings::anim), as data. main.cpp plays them on the compositor, so they run at the display's refresh
// rate (360 Hz on a 360 Hz monitor) while NeonStart itself stays idle.
#pragma once
#include "neonstart.h"

struct Spring {
  float zeta;  // damping ratio. 1: no overshoot, .7: 5%
  int period;  // ms, about the time until it rests
};

struct Style {
  wchar_t const* name;
  // The panel starts `rise` DIPs lower at `scale`. unfold: it is revealed from the taskbar up (Bar: from the middle out).
  Spring open{1, 150};
  float rise = 0, scale = 1;
  bool unfold = false;
  int fade = 0, out = 0;  // ms: opacity on open, and the whole close
  // Contents land one by one, `step` ms apart, from `dy` DIPs lower and scale `size`. 0: they come with the panel.
  int step = 0;
  float dy = 0, size = 1;
  Spring item{1, 150};
  Spring move{1, 90}, page{1, 140};  // the highlights; pages, popups, switches and Bar's resize
  float pop = 1;                     // scale of the hovered item's icon
};

// Order: kMotions in prefs.cpp. Everything rests within about 300 ms of the key press: longer reads as lag.
constexpr Style kStyles[kMotionCount] = {
    {L"Instant"},
    {L"Snappy", {1, 130}, 10, .985f, false, 50, 60, 0, 0, 1, {1, 120}, {1, 70}, {1, 110}, 1.06f},
    {L"Springy", {.7f, 200}, 14, .96f, false, 60, 80, 4, 10, .96f, {.7f, 190}, {.75f, 120}, {.75f, 170}, 1.12f},
    {L"Cascade", {.9f, 200}, 48, 1, false, 80, 80, 7, 20, .96f, {.85f, 210}, {.9f, 100}, {.9f, 160}, 1.1f},
    {L"Fluid", {.92f, 210}, 8, .94f, false, 80, 90, 4, 8, 1, {.9f, 200}, {.9f, 120}, {.92f, 170}, 1.08f},
    {L"Unfold", {1, 220}, 0, 1, true, 30, 90, 5, 12, 1, {.95f, 190}, {1, 90}, {1, 150}, 1.08f},
};
static_assert(kStyles[kMotionCount - 1].name != nullptr);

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
  // The panel starts `rise` DIPs lower at (`scale`, `scaleY`). bloom: initial height fraction (1: none, 0: full unfold).
  Spring open{1, 150};
  float rise = 0, scale = 1, scaleY = 1, bloom = 1;
  bool unfold = false;
  int fade = 0, out = 0;  // ms: opacity on open, and the whole close
  // Contents land one by one, `step` ms apart, from `dy` DIPs lower and scale `size`. 0: they come with the panel.
  int step = 0;
  float dy = 0, size = 1;
  Spring item{1, 150};
  Spring move{1, 90}, page{1, 140};    // highlights and selection pill; pages, popups, switches
  Spring fit{1, 140}, scroll{1, 150};  // Bar's expand resize; velocity-preserving momentum scroll
  float pop = 1;                       // scale of the hovered item's icon
};

// Order: kMotions in prefs.cpp. Fast, responsive elastic springs (Vain Start feel) that rest within ~220 ms.
constexpr Style kStyles[kMotionCount] = {
    {L"Instant"},
    {L"Snappy", {.74f, 150}, 12, .975f, .92f, .78f, false, 55, 90, 3, 6, .985f, {.80f, 140}, {.78f, 82}, {.78f, 138}, {.74f, 150}, {.95f, 150}, 1.07f},
    {L"Springy", {.66f, 180}, 16, .955f, .89f, .72f, false, 60, 95, 5, 10, .96f, {.68f, 175}, {.70f, 100}, {.72f, 158}, {.68f, 170}, {.92f, 165}, 1.12f},
    {L"Cascade", {.80f, 170}, 34, .985f, .95f, .82f, false, 65, 95, 6, 15, .965f, {.80f, 175}, {.82f, 92}, {.82f, 148}, {.78f, 160}, {.95f, 155}, 1.10f},
    {L"Fluid", {.88f, 180}, 10, .95f, .94f, .84f, false, 70, 100, 4, 8, .99f, {.88f, 170}, {.86f, 98}, {.88f, 150}, {.86f, 165}, {.97f, 165}, 1.08f},
    {L"Unfold", {.80f, 175}, 6, .985f, .96f, 0.f, true, 35, 95, 4, 10, .98f, {.82f, 160}, {.80f, 88}, {.80f, 145}, {.76f, 155}, {.95f, 155}, 1.08f},
};
static_assert(kStyles[kMotionCount - 1].name != nullptr);

#pragma once

#include "vf/vf_api.h"

#include "core/types.h"

#include <string>

// The time of day of the world: the resource core:day, the sun and the moon (docs/architecture/03, ADR-081).
// The engine moves the clock; when it starts, how long a day is and what a night means is the game's.
struct VfEngine;

namespace vf {

// The sun is above the horizon between these hours, 60 % of a day.
constexpr f64 kSunrise = 4.8, kSunset = 19.2;

VfDay default_day(); // stands still: the light of the world stays as it is without a clock

// 0 at night, 1 by day, in between around sunrise and sunset. Only + - * /: part of the world's hash.
f32 daylight_at(f64 hour);

// Towards the sun, unit length: +X (east) at sunrise, highest in the middle of the day, -X at sunset. The
// moon stands opposite. For pictures, not for the simulation.
struct SunPlace {
    f32 x, y, z;
};
SunPlace sun_at(f64 hour);

void register_day(VfEngine& e);
VfDay* day_of(VfEngine& e); // nullptr: an engine without it (tests)
void run_day(VfEngine& e);  // one tick

} // namespace vf

#pragma once

#include "vf/vf_api.h"

#include "core/math.h"
#include "core/types.h"

#include <map>
#include <string>
#include <string_view>

struct VfEngine;

// The weather of the world: the resource core:weather and the kinds of the content packs
// (docs/architecture/06-world-systems.md, "Погода"; ADR-094). Part of the simulation: it follows from the
// seed and the ticks alone. What it looks and sounds like is in app/weather_view.h and app/sounds.cpp.
namespace vf {

struct WeatherDef { // [name] in <pack>/weather/*.toml
    std::string name;
    VfStringId id = 0;
    f32 clouds = 0, rain = 0, wind = 0, fog = 0; // 0..1
    f32 storm = 0;                               // strikes of lightning per minute
    f32 chance = 1;                              // against the others
    f32 minutes[2] = {4, 10};
    std::string sound;   // a loop, heard while it lasts
    std::string thunder; // after a strike
};

struct WeatherRuntime {
    std::map<std::string, WeatherDef, std::less<>> defs;
    VfResourceId resource = 0;
    // The last strike, for the picture.
    u64 strike_run = 0; // VfEngine::ticks_run; 0: none yet
    f64 strike[3] = {};
    struct Thunder { // on its way to the ears
        u64 due = 0; // ticks_run
        VfStringId sound = 0;
        f64 pos[3] = {};
    };
    Thunder thunder;
    std::map<std::string, f32, std::less<>> heard; // sound -> 0..1, eases in and out
};

constexpr f64 kCloudSpeed = 9; // metres per second in the strongest wind
constexpr f32 kRains = 0.1f;   // less than that is only a few drops: nothing gets wet or goes out

VfWeather default_weather(); // none, and it stays so
void register_weather(VfEngine& e);
VfWeather* weather_of(VfEngine& e); // nullptr: an engine without it (tests)
const VfWeather* weather_of(const VfEngine& e);
[[nodiscard]] bool load_weather(VfEngine& e, std::string* error); // of all packs; all or nothing
void run_weather(VfEngine& e);                                    // one tick
void forget_weather(VfEngine& e);                                 // the world was replaced

// The weather becomes this one, at once or in the usual time. `def` null: none.
void set_weather(VfEngine& e, const WeatherDef* def, bool at_once);
f32 pick_minutes(const VfEngine& e, const WeatherDef* def); // how long it lasts, by the dice of the world

// What comes down in a column: VF_FALLS_*, by the biome.
u32 falls_at(const VfEngine& e, i32 x, i32 z);
// On one voxel: nothing under a roof.
VfWeatherAt weather_at(const VfEngine& e, IVec3 at);
// One above the highest block in [low, high) that rain does not go through; `low` - 1: none.
i32 roof_of(const VfEngine& e, i32 x, i32 z, i32 low, i32 high);

} // namespace vf

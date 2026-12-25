// The weather: world.weather, world.weather.set (docs/architecture/06, "Погода"; ADR-094).
#include "app/engine.h"
#include "app/weather.h"
#include "command/commands.h"
#include "command/params.h"
#include "core/strings.h"
#include "voxel/volume.h"

#include <cmath>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

constexpr const char* kFalls[] = {"none", "rain", "snow"};

void write_weather(const VfEngine& e, JsonWriter& out) {
    const VfWeather& w = *weather_of(e);
    const auto number = [&](const char* key, f64 v) {
        out.key(key);
        out.f64(std::round(v * 1e3) / 1e3);
    };
    out.key("now");
    out.string(w.now != 0 ? strings::get(w.now) : std::string_view());
    out.key("on");
    out.boolean(w.on != 0);
    number("clouds", w.clouds);
    number("rain", w.rain);
    number("fog", w.fog);
    number("wet", w.wet);
    out.key("wind");
    out.begin_array();
    out.f64(std::round(static_cast<f64>(w.wind_x) * 1e3) / 1e3);
    out.f64(std::round(static_cast<f64>(w.wind_z) * 1e3) / 1e3);
    out.end_array();
    number("minutes_left", w.on != 0 ? static_cast<f64>(w.left) / 60 : 0);
}

VfResult world_weather(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {"pos"}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    yyjson_val* v = params::get(p, "pos");
    VfIVec3 at{};
    if (v) {
        i32* to[3] = {&at.x, &at.y, &at.z};
        bool ok = yyjson_is_arr(v) && yyjson_arr_size(v) == 3;
        for (usize i = 0; ok && i < 3; ++i) {
            yyjson_val* n = yyjson_arr_get(v, i);
            ok = yyjson_is_int(n) && std::abs(yyjson_get_num(n)) < voxel::kCoordLimit;
            *to[i] = ok ? static_cast<i32>(yyjson_get_num(n)) : 0;
        }
        if (!ok) {
            *error = "'pos' must be [x, y, z], the integer position of a voxel";
            return VF_ERR_INVALID_ARG;
        }
        if (!e.voxels.world.find_chunk(world::VoxelWorld::chunk_of({at.x, at.y, at.z})).valid()) {
            *error = "the voxel is not loaded";
            return VF_ERR_NOT_LOADED;
        }
    }
    out.begin_object();
    write_weather(e, out);
    out.key("kinds");
    out.begin_array();
    for (const auto& [name, d] : e.weather.defs) {
        out.string(name);
    }
    out.end_array();
    if (v) {
        const VfWeatherAt here = weather_at(e, {at.x, at.y, at.z});
        out.key("here");
        out.begin_object();
        out.key("falls");
        out.string(kFalls[here.falls]);
        out.key("amount"); // 0 under a roof
        out.f64(std::round(static_cast<f64>(here.amount) * 1e3) / 1e3);
        out.end_object();
    }
    out.end_object();
    return VF_OK;
}

VfResult world_weather_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view name;
    bool on = weather_of(e)->on != 0, at_once = false;
    if (!params::check_keys(p, {"name", "on", "minutes", "at_once"}, error) ||
        !params::get_str(p, "name", &name, error, false) || !params::get_bool(p, "on", on, &on, error) ||
        !params::get_bool(p, "at_once", false, &at_once, error)) {
        return VF_ERR_INVALID_ARG;
    }
    yyjson_val* m = params::get(p, "minutes");
    const f64 minutes = m && yyjson_is_num(m) ? yyjson_get_num(m) : -1;
    if (m && !(minutes >= 0 && minutes <= 1e5)) {
        *error = "'minutes' must be a number from 0 to 100000";
        return VF_ERR_INVALID_ARG;
    }
    if (yyjson_val* n = params::get(p, "name")) {
        (void)n;
        const auto it = e.weather.defs.find(name);
        if (!name.empty() && it == e.weather.defs.end()) {
            *error = std::format("no weather '{}' (see 'kinds' of world.weather)", name);
            return VF_ERR_NOT_FOUND;
        }
        set_weather(e, name.empty() ? nullptr : &it->second, at_once);
    }
    VfWeather& w = *weather_of(e);
    w.on = on ? 1 : 0;
    if (m) {
        w.left = static_cast<f32>(minutes * 60);
    }
    out.begin_object();
    write_weather(e, out);
    out.end_object();
    return VF_OK;
}

} // namespace

void register_weather_commands(VfEngine& e) {
    e.commands.add_native(
        {"world.weather", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "The weather (resource core:weather): now, on (it changes by itself), clouds, rain, fog, wet 0..1, "
         "wind [x, z], minutes_left, and the kinds of the packs (<pack>/weather/*.toml). With 'pos' also "
         "what "
         "falls on that voxel: none, rain or snow by the biome, amount 0 under a roof.",
         R"({"type":"object","properties":{"pos":{"type":"array","items":{"type":"integer"},"minItems":3,"maxItems":3}},"additionalProperties":false})",
         world_weather});
    e.commands.add_native(
        {"world.weather.set", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED,
         "Changes the weather; what is left out stays. A world begins without any and with on = false. name: "
         "a "
         "kind of the packs, \"\" for none; it comes within about 20 seconds, with at_once now. minutes: "
         "until "
         "the next one, which comes only with on = true. Saved with the world.",
         R"({"type":"object","properties":{"name":{"type":"string","description":"\"pack:rain\", \"\": none"},"on":{"type":"boolean","description":"it changes by itself"},"minutes":{"type":"number","minimum":0},"at_once":{"type":"boolean","default":false}},"additionalProperties":false})",
         world_weather_set});
}

} // namespace vf

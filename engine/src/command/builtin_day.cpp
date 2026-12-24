// The time of day: world.time, world.time.set (docs/architecture/03, ADR-081).
#include "app/day.h"
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <yyjson.h>

namespace vf {
namespace {

void write_time(const VfDay& d, JsonWriter& out) {
    const auto rounded = [&](const char* key, f64 v, f64 per) {
        out.key(key);
        out.f64(std::round(v * per) / per);
    };
    out.begin_object();
    out.key("on");
    out.boolean(d.on != 0);
    rounded("hour", std::min(d.hour, 23.9999), 1e4);
    out.key("day");
    out.u64(d.day);
    rounded("length", d.length, 1e3);
    rounded("daylight", d.daylight, 1e3);
    out.key("sun_height"); // degrees above the horizon
    out.f64(std::round(std::asin(static_cast<f64>(sun_at(d.hour).y)) * 180 / std::numbers::pi * 10) / 10);
    out.end_object();
}

VfResult world_time(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    write_time(*day_of(e), out);
    return VF_OK;
}

VfResult world_time_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {"hour", "day", "length", "on"}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    VfDay d = *day_of(e);
    const auto number = [&](const char* key, f64 min, f64 max, f64* v) {
        yyjson_val* n = params::get(p, key);
        if (!n) {
            return true;
        }
        const f64 x = yyjson_is_num(n) ? yyjson_get_num(n) : -1;
        if (!(x >= min && x <= max)) {
            *error = std::format("'{}' must be a number from {} to {}", key, min, max);
            return false;
        }
        *v = x;
        return true;
    };
    f64 length = d.length;
    u64 day = d.day;
    bool on = d.on != 0;
    if (!number("hour", 0, 24, &d.hour) || !number("length", 1, 1e7, &length) ||
        !params::get_u64(p, "day", day, 0, 0xFFFF'FFFF, &day, error) ||
        !params::get_bool(p, "on", on, &on, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (d.hour >= 24) {
        d.hour = 0;
    }
    d.length = static_cast<f32>(length);
    d.day = static_cast<u32>(day);
    d.on = on ? 1 : 0;
    d.daylight = on ? daylight_at(d.hour) : 1.0f;
    *day_of(e) = d;
    write_time(d, out);
    return VF_OK;
}

VfResult world_light(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {"pos"}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    yyjson_val* v = params::get(p, "pos");
    i32 at[3] = {};
    bool ok = yyjson_is_arr(v) && yyjson_arr_size(v) == 3;
    for (usize i = 0; ok && i < 3; ++i) {
        yyjson_val* n = yyjson_arr_get(v, i);
        ok = yyjson_is_int(n) && std::abs(yyjson_get_num(n)) < voxel::kCoordLimit;
        at[i] = ok ? static_cast<i32>(yyjson_get_num(n)) : 0;
    }
    if (!ok) {
        *error = "'pos' must be [x, y, z], the integer position of a voxel";
        return VF_ERR_INVALID_ARG;
    }
    u8 l[4];
    if (!world::LightProbe(e.voxels.world, e.voxels.light).read({at[0], at[1], at[2]}, l)) {
        *error = "the voxel is not loaded";
        return VF_ERR_NOT_LOADED;
    }
    const f64 daylight = static_cast<f64>(day_of(e)->daylight);
    out.begin_object();
    out.key("sky");
    out.u64(l[0]);
    out.key("lamps");
    out.begin_array();
    for (u32 c = 1; c < 4; ++c) {
        out.u64(l[c]);
    }
    out.end_array();
    out.key("daylight");
    out.f64(std::round(daylight * 1e3) / 1e3);
    out.key("level");
    out.f64(std::round(std::max(l[0] * daylight, static_cast<f64>(std::max({l[1], l[2], l[3]}))) * 10) / 10);
    out.end_object();
    return VF_OK;
}

} // namespace

void register_day_commands(VfEngine& e) {
    e.commands.add_native(
        {"world.time", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "The time of day (resource core:day): on: the clock goes; hour 0..24, day, length of a day in "
         "seconds, daylight 0 (night) .. 1, sun_height in degrees (below 0: under the horizon).",
         R"({"type":"object","properties":{},"additionalProperties":false})", world_time});
    e.commands.add_native(
        {"world.light", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "The light at a voxel, 0..15: sky (as by day), lamps [r, g, b]; level: how bright it is now, the "
         "brighter of the sky times daylight and the lamps. The voxel of a solid block is dark: ask for the "
         "air beside it.",
         R"({"type":"object","properties":{"pos":{"type":"array","items":{"type":"integer"},"minItems":3,"maxItems":3}},"required":["pos"],"additionalProperties":false})",
         world_light});
    e.commands.add_native(
        {"world.time.set", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED,
         "Sets the time of day; what is left out stays. A world begins with on = false: the clock stands and "
         "the light does not depend on it. The time is saved with the world.",
         R"({"type":"object","properties":{"hour":{"type":"number","minimum":0,"maximum":24},"day":{"type":"integer","minimum":0},"length":{"type":"number","minimum":1,"description":"seconds in a day"},"on":{"type":"boolean","description":"the clock goes"}},"additionalProperties":false})",
         world_time_set});
}

} // namespace vf

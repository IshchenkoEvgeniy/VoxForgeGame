#include "app/weather.h"

#include "app/engine.h"
#include "core/assert.h"
#include "core/log.h"
#include "core/noise.h"
#include "core/strings.h"
#include "voxel/volume.h"
#include "world/light_probe.h"
#include "world/voxel_content.h"
#include "worldgen/terrain.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <iterator>
#include <toml++/toml.hpp>

namespace vf {
namespace {

constexpr u64 kSalt = 0x77656174686572ull;
constexpr f32 kChange = 20;          // seconds from one weather to the next
constexpr f32 kSoak = 25, kDry = 90; // seconds to get wet and dry again
constexpr i32 kStrikeAside = 96;     // voxels from a source of interest
constexpr f32 kSoundSpeed = 340;     // metres per second

constexpr VfStr text(std::string_view s) {
    return VfStr{s.data(), s.size()};
}
u64 dice(const VfEngine& e, u64 what) {
    return noise::mix(noise::mix(e.world_seed ^ kSalt) + what * 0x9E37'79B9'7F4A'7C15ull);
}
f32 part_of(u64 h) { // 0..1
    return static_cast<f32>(h >> 40) / static_cast<f32>(1u << 24);
}
const WeatherDef* def_of(const VfEngine& e, VfStringId id) {
    for (const auto& [name, d] : e.weather.defs) {
        if (d.id == id) {
            return &d;
        }
    }
    return nullptr;
}

struct Wanted {
    f32 clouds = 0, rain = 0, fog = 0, wind_x = 0, wind_z = 0;
};
Wanted wanted(const VfEngine& e, const VfWeather& w) {
    const WeatherDef* d = def_of(e, w.now);
    if (!d) {
        return {};
    }
    // Every weather has a direction of its own. No sine: this is part of the hash of the world.
    f32 x = part_of(dice(e, w.changes * 4 + 1)) * 2 - 1, z = part_of(dice(e, w.changes * 4 + 2)) * 2 - 1;
    const f32 length = std::sqrt(x * x + z * z);
    x = length > 0.01f ? x / length : 1;
    z = length > 0.01f ? z / length : 0;
    return {d->clouds, d->rain, d->fog, x * d->wind, z * d->wind};
}

void approach(f32* v, f32 to, f32 step) {
    *v = *v < to ? std::min(to, *v + step) : std::max(to, *v - step);
}

const WeatherDef* choose(const VfEngine& e, const VfWeather& w) {
    f32 sum = 0;
    const auto weight = [&](const WeatherDef& d) { return d.id == w.now ? 0.0f : d.chance; };
    for (const auto& [name, d] : e.weather.defs) {
        sum += weight(d);
    }
    f32 at = part_of(dice(e, w.changes * 4)) * sum;
    for (const auto& [name, d] : e.weather.defs) {
        at -= weight(d);
        if (weight(d) > 0 && at <= 0) {
            return &d;
        }
    }
    return def_of(e, w.now); // the only one
}

void strike(VfEngine& e, const WeatherDef& d) {
    const std::vector<worldgen::Interest> sources = e.voxels.streamer.sources();
    if (sources.empty()) {
        return;
    }
    const u64 h = dice(e, e.tick ^ 0x5A5A'0000'0000ull);
    const IVec3 at = sources[h % sources.size()].pos;
    const auto aside = [&](u32 shift) {
        return static_cast<i32>((h >> shift & 0xFFFF) % (2 * kStrikeAside + 1)) - kStrikeAside;
    };
    const i32 x = at.x + aside(16), z = at.z + aside(32);
    if (falls_at(e, x, z) == VF_FALLS_NONE) {
        return;
    }
    const i32 low = at.y - 128, y = roof_of(e, x, z, low, at.y + 160);
    if (y < low) {
        return; // nothing is loaded there
    }
    VfLightning l{};
    l.pos = {x + 0.5, static_cast<f64>(y), z + 0.5};
    l.power = part_of(noise::mix(h));
    WeatherRuntime& r = e.weather;
    r.strike_run = e.ticks_run;
    r.strike[0] = l.pos.x, r.strike[1] = l.pos.y, r.strike[2] = l.pos.z;
    if (!d.thunder.empty()) {
        const f64 dx = l.pos.x - at.x, dy = l.pos.y - at.y, dz = l.pos.z - at.z;
        const f32 far = static_cast<f32>(std::sqrt(dx * dx + dy * dy + dz * dz));
        r.thunder = {e.ticks_run + static_cast<u64>(far / kSoundSpeed * static_cast<f32>(e.args.tick_rate)) +
                         1,
                     strings::intern(d.thunder),
                     {l.pos.x, l.pos.y, l.pos.z}};
    }
    if (EventChannel* c = e.events.get(e.entities.lightning)) {
        e.events.begin_merge(e.tick);
        (void)e.events.append(*c, &l, 1);
        e.events.end_merge();
    }
}

bool read_def(const toml::table& t, std::string_view pack, WeatherDef* d, std::string* why) {
    for (const auto& [key, v] : t) {
        const std::string_view k = key.str();
        const auto number = v.value<f64>();
        const auto in = [&](f32* to, f64 lo, f64 hi) {
            if (!v.is_number() || !(*number >= lo && *number <= hi)) {
                *why = std::format("'{}' expects a number from {} to {}", k, lo, hi);
                return;
            }
            *to = static_cast<f32>(*number);
        };
        const auto sound = [&](std::string* to) {
            *to = v.value_or(std::string());
            if (to->empty()) {
                *why = std::format("'{}' expects the name of a sound", k);
            } else if (to->find(':') == to->npos) {
                *to = std::format("{}:{}", pack, *to);
            }
        };
        if (k == "clouds") {
            in(&d->clouds, 0, 1);
        } else if (k == "rain") {
            in(&d->rain, 0, 1);
        } else if (k == "wind") {
            in(&d->wind, 0, 1);
        } else if (k == "fog") {
            in(&d->fog, 0, 1);
        } else if (k == "storm") {
            in(&d->storm, 0, 60);
        } else if (k == "chance") {
            in(&d->chance, 0, 1000);
        } else if (k == "minutes") {
            const toml::array* a = v.as_array();
            const f64 lo = a && a->size() == 2 ? (*a)[0].value_or(-1.0) : -1;
            const f64 hi = a && a->size() == 2 ? (*a)[1].value_or(-1.0) : -1;
            if (!(lo >= 0.1 && hi >= lo && hi <= 10000)) {
                *why = "'minutes' expects [least, most], 0.1..10000";
            }
            d->minutes[0] = static_cast<f32>(lo);
            d->minutes[1] = static_cast<f32>(hi);
        } else if (k == "sound") {
            sound(&d->sound);
        } else if (k == "thunder") {
            sound(&d->thunder);
        } else {
            *why = std::format("does not know '{}' (clouds, rain, wind, fog, storm, chance, minutes, sound, "
                               "thunder)",
                               k);
        }
        if (!why->empty()) {
            return false;
        }
    }
    return true;
}

} // namespace

VfWeather default_weather() {
    return {};
}

void register_weather(VfEngine& e) {
    const auto field = [](std::string_view name, u32 type, usize offset, std::string_view doc) {
        VfFieldDesc f{};
        f.name = text(name);
        f.type = type;
        f.offset = static_cast<u32>(offset);
        f.array_len = 1;
        f.doc = text(doc);
        return f;
    };
    const VfFieldDesc fields[] = {
        field("drift_x", VF_FIELD_F64, offsetof(VfWeather, drift_x), "metres the clouds have gone"),
        field("drift_z", VF_FIELD_F64, offsetof(VfWeather, drift_z), ""),
        field("now", VF_FIELD_STRING_ID, offsetof(VfWeather, now), "pack:name; empty: none"),
        field("on", VF_FIELD_U32, offsetof(VfWeather, on), "1: it changes by itself"),
        field("clouds", VF_FIELD_F32, offsetof(VfWeather, clouds), "0..1"),
        field("rain", VF_FIELD_F32, offsetof(VfWeather, rain), "0..1, snow where the biome has it"),
        field("fog", VF_FIELD_F32, offsetof(VfWeather, fog), "0..1"),
        field("wet", VF_FIELD_F32, offsetof(VfWeather, wet), "0..1: what lies under the open sky"),
        field("wind_x", VF_FIELD_F32, offsetof(VfWeather, wind_x), "-1..1"),
        field("wind_z", VF_FIELD_F32, offsetof(VfWeather, wind_z), "-1..1"),
        field("left", VF_FIELD_F32, offsetof(VfWeather, left), "seconds until the next one"),
        field("changes", VF_FIELD_U32, offsetof(VfWeather, changes), "how often it has changed")};
    VfTypeDesc desc{};
    desc.struct_size = sizeof(VfTypeDesc);
    desc.name = text(VF_RESOURCE_WEATHER);
    desc.version = 1;
    desc.size = sizeof(VfWeather);
    desc.align = alignof(VfWeather);
    desc.fields = fields;
    desc.field_count = static_cast<u32>(std::size(fields));
    desc.doc = text("Weather of the world (read-only for games, set it with world.weather.set). Saved.");
    const VfWeather initial = default_weather();
    std::string error;
    VF_VERIFY(e.resources.add(desc, &initial, &e.weather.resource, &error) == VF_OK,
              "core:weather registration failed");
}

VfWeather* weather_of(VfEngine& e) {
    ResourceEntry* r = e.resources.get(e.weather.resource);
    return r ? static_cast<VfWeather*>(r->data) : nullptr;
}
const VfWeather* weather_of(const VfEngine& e) {
    return weather_of(const_cast<VfEngine&>(e)); // `get` only looks it up
}

bool load_weather(VfEngine& e, std::string* error) {
    std::map<std::string, WeatherDef, std::less<>> defs;
    for (const std::string& dir : e.args.content) {
        world::ContentPack pack;
        std::vector<world::ContentFile> files;
        if (!world::read_pack_manifest(dir, &pack, error) ||
            !world::read_content_folder(dir + "/weather/", &files, error)) {
            return false;
        }
        for (const world::ContentFile& f : files) {
            const toml::parse_result parsed = toml::parse(f.text, f.path);
            if (!parsed) {
                *error = std::format("{}:{}: {}", f.path, parsed.error().source().begin.line,
                                     parsed.error().description());
                return false;
            }
            for (const auto& [key, node] : parsed.table()) {
                WeatherDef d;
                d.name = std::format("{}:{}", pack.name, key.str());
                d.id = strings::intern(d.name);
                std::string why;
                const toml::table* t = node.as_table();
                if (!world::is_voxel_identifier(key.str()) || !t) {
                    why = "must be a table [name], the name of a-z, 0-9 and _";
                } else if (read_def(*t, pack.name, &d, &why)) {
                    for (const auto& [sound, loop] :
                         {std::pair{&d.sound, true}, std::pair{&d.thunder, false}}) {
                        const auto it = e.sounds.defs.find(*sound);
                        if (!sound->empty() && (it == e.sounds.defs.end() || it->second.loop != loop)) {
                            why = std::format("needs '{}' as a sound with loop = {}", *sound, loop);
                        }
                    }
                    if (why.empty() && !defs.emplace(d.name, d).second) {
                        why = "is there twice";
                    }
                }
                if (!why.empty()) {
                    *error = std::format("{}:{}: '{}' {}", f.path, key.source().begin.line, key.str(), why);
                    return false;
                }
            }
        }
    }
    e.weather.defs = std::move(defs);
    return true;
}

void forget_weather(VfEngine& e) {
    e.weather.strike_run = 0;
    e.weather.thunder = {};
    e.weather.heard.clear();
}

f32 pick_minutes(const VfEngine& e, const WeatherDef* d) {
    const VfWeather* w = weather_of(e);
    return d ? d->minutes[0] + (d->minutes[1] - d->minutes[0]) * part_of(dice(e, w->changes * 4 + 3)) : 0;
}

void set_weather(VfEngine& e, const WeatherDef* def, bool at_once) {
    VfWeather& w = *weather_of(e);
    w.now = def ? def->id : 0;
    ++w.changes;
    w.left = pick_minutes(e, def) * 60;
    if (at_once) {
        const Wanted to = wanted(e, w);
        w.clouds = to.clouds, w.rain = to.rain, w.fog = to.fog, w.wind_x = to.wind_x, w.wind_z = to.wind_z;
        w.wet = to.rain > kRains ? 1.0f : 0.0f;
    }
}

void run_weather(VfEngine& e) {
    VfWeather* w = weather_of(e);
    if (!w) {
        return;
    }
    const f32 dt = e.dt;
    if (w->on != 0 && !e.weather.defs.empty()) {
        w->left -= dt;
        if (w->left <= 0) {
            set_weather(e, choose(e, *w), false);
        }
    }
    const Wanted to = wanted(e, *w);
    const f32 step = dt / kChange;
    approach(&w->clouds, to.clouds, step);
    // The rain waits for its clouds and is gone before them.
    approach(&w->rain, std::min(to.rain, w->clouds >= to.clouds * 0.8f ? 1.0f : 0.0f), step);
    approach(&w->fog, to.fog, step);
    approach(&w->wind_x, to.wind_x, step);
    approach(&w->wind_z, to.wind_z, step);
    approach(&w->wet, w->rain > kRains ? 1.0f : 0.0f, w->rain > kRains ? dt * w->rain / kSoak : dt / kDry);
    w->drift_x += static_cast<f64>(w->wind_x) * kCloudSpeed * static_cast<f64>(dt);
    w->drift_z += static_cast<f64>(w->wind_z) * kCloudSpeed * static_cast<f64>(dt);
    const WeatherDef* d = def_of(e, w->now);
    if (d && d->storm > 0 && w->rain > kRains &&
        part_of(dice(e, e.tick ^ 0x1234'0000'0000ull)) < d->storm / 60 * dt) {
        strike(e, *d);
    }
    if (WeatherRuntime::Thunder& t = e.weather.thunder; t.sound != 0 && e.ticks_run >= t.due) {
        VfSound s{};
        s.pos = {t.pos[0], t.pos[1], t.pos[2]};
        s.sound = t.sound;
        s.volume = s.pitch = 1;
        t.sound = 0;
        std::string error;
        (void)play_sound(e, s, &error); // the pack was checked
    }
    // For the ears; not part of the world.
    for (const auto& [name, other] : e.weather.defs) {
        if (!other.sound.empty()) {
            approach(&e.weather.heard[other.sound], d && d->sound == other.sound ? 1.0f : 0.0f, step);
        }
    }
}

u32 falls_at(const VfEngine& e, i32 x, i32 z) {
    const worldgen::Terrain* t = e.voxels.streamer.terrain();
    const i32 biome = t ? worldgen::biome_at(*t, e.voxels.streamer.seed(), x, z) : -1;
    return biome < 0 ? u32{VF_FALLS_RAIN} : u32{t->biomes[static_cast<usize>(biome)].falls};
}

VfWeatherAt weather_at(const VfEngine& e, IVec3 at) {
    const VfWeather* w = weather_of(e);
    VfWeatherAt out{0, falls_at(e, at.x, at.z)};
    u8 light[4] = {};
    if (w && w->rain > 0 && out.falls != VF_FALLS_NONE &&
        world::LightProbe(e.voxels.world, e.voxels.light).read(at, light) && light[0] == 15) {
        out.amount = w->rain;
    }
    return out;
}

i32 roof_of(const VfEngine& e, i32 x, i32 z, i32 low, i32 high) {
    const world::VoxelWorld& w = e.voxels.world;
    i32 y = high - 1;
    while (y >= low) {
        const world::Chunk* c = w.resolve(w.find_chunk(world::VoxelWorld::chunk_of({x, y, z})));
        const world::ChannelData* data = c ? c->channel(world::kBlocks) : nullptr;
        const i32 bottom = std::max(low, y & ~voxel::kBrickMask);
        if (!data) { // not loaded or nothing but air
            y = bottom - 1;
            continue;
        }
        for (; y >= bottom; --y) {
            const u32 state = data->get(voxel::local_index(static_cast<u32>(x & voxel::kBrickMask),
                                                           static_cast<u32>(y & voxel::kBrickMask),
                                                           static_cast<u32>(z & voxel::kBrickMask)));
            if ((e.voxels.registry.flags(static_cast<world::VoxelState>(state)) &
                 (world::kVoxelSolid | world::kVoxelFluid)) != 0) {
                return y + 1;
            }
        }
    }
    return low - 1;
}

} // namespace vf

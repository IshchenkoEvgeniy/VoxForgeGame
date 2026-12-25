#include "app/weather_view.h"

#include "app/engine.h"
#include "voxel/volume.h"
#include "world/light_probe.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>

namespace vf {
namespace {

constexpr i32 kSide = render::kRoofs, kGrid = render::kLightGrid;
constexpr u32 kColumnsAFrame = 192;
constexpr i32 kAbove = 96, kBelow = 40; // voxels from the eye that are looked at
constexpr f32 kFlash = 0.5f;            // seconds
constexpr f64 kLightsWithin = 96;       // metres from the eye

IVec3 cell_of(const f64 p[3]) {
    return {static_cast<i32>(std::floor(p[0])), static_cast<i32>(std::floor(p[1])),
            static_cast<i32>(std::floor(p[2]))};
}

void look_at_roofs(VfEngine& e, IVec3 eye) {
    AirView& v = e.air;
    const IVec3 corner{eye.x - kSide / 2, 0, eye.z - kSide / 2};
    const IVec3 moved = corner - v.roofs_at;
    // Without a window every picture stands alone: all of it is new.
    const bool all = !v.known || !e.window || std::abs(moved.x) >= kSide || std::abs(moved.z) >= kSide;
    const auto look = [&](i32 x, i32 z) {
        v.ring[static_cast<usize>((x & (kSide - 1)) + kSide * (z & (kSide - 1)))] =
            roof_of(e, x, z, eye.y - kBelow, eye.y + kAbove);
    };
    const auto new_column = [&](i32 x, i32 z) {
        return x < v.roofs_at.x || x >= v.roofs_at.x + kSide || z < v.roofs_at.z || z >= v.roofs_at.z + kSide;
    };
    for (i32 z = corner.z; z < corner.z + kSide; ++z) {
        for (i32 x = corner.x; x < corner.x + kSide; ++x) {
            if (all || new_column(x, z)) {
                look(x, z);
            }
        }
    }
    if (!all) {
        for (u32 i = 0; i < kColumnsAFrame; ++i, ++v.turn) {
            const i32 at = static_cast<i32>(v.turn % (kSide * kSide));
            look(corner.x + at % kSide, corner.z + at / kSide);
        }
    }
    v.roofs_at = corner;
    v.known = true;
    for (i32 z = 0; z < kSide; ++z) {
        for (i32 x = 0; x < kSide; ++x) {
            v.roofs[static_cast<usize>(x + kSide * z)] = v.ring[static_cast<usize>(
                ((corner.x + x) & (kSide - 1)) + kSide * ((corner.z + z) & (kSide - 1)))];
        }
    }
}

// The biomes in a square around: at a border rain turns into snow step by step.
void mix_biomes(VfEngine& e, IVec3 at) {
    AirView& v = e.air;
    const IVec3 place{at.x >> 2, 0, at.z >> 2};
    if (v.mixed && place == v.mixed_at && v.mixed_epoch == e.packs.epoch) {
        return;
    }
    v.mixed = true;
    v.mixed_at = place;
    v.mixed_epoch = e.packs.epoch;
    u32 of[3] = {};
    for (i32 z = -2; z <= 2; ++z) {
        for (i32 x = -2; x <= 2; ++x) {
            ++of[falls_at(e, at.x + x * 12, at.z + z * 12)];
        }
    }
    v.rain = static_cast<f32>(of[VF_FALLS_RAIN]) / 25;
    v.snow = static_cast<f32>(of[VF_FALLS_SNOW]) / 25;
}

void read_opaque(const VfEngine& e, IVec3 corner, u8* out) {
    const world::VoxelWorld& w = e.voxels.world;
    const IVec3 first = world::VoxelWorld::chunk_of(corner);
    const IVec3 last = world::VoxelWorld::chunk_of(corner + IVec3{kGrid - 1, kGrid - 1, kGrid - 1});
    for (i32 cy = first.y; cy <= last.y; ++cy) {
        for (i32 cz = first.z; cz <= last.z; ++cz) {
            for (i32 cx = first.x; cx <= last.x; ++cx) {
                const world::Chunk* c = w.resolve(w.find_chunk({cx, cy, cz}));
                const world::ChannelData* d = c ? c->channel(world::kBlocks) : nullptr;
                const IVec3 o{cx * voxel::kBrickSize, cy * voxel::kBrickSize, cz * voxel::kBrickSize};
                const auto from = [](i32 origin, i32 at) { return std::max(origin, at); };
                const auto to = [](i32 origin, i32 at) {
                    return std::min(origin + i32{voxel::kBrickSize}, at + kGrid);
                };
                for (i32 y = from(o.y, corner.y); y < to(o.y, corner.y); ++y) {
                    for (i32 z = from(o.z, corner.z); z < to(o.z, corner.z); ++z) {
                        for (i32 x = from(o.x, corner.x); x < to(o.x, corner.x); ++x) {
                            const u32 state = d ? d->get(voxel::local_index(static_cast<u32>(x - o.x),
                                                                            static_cast<u32>(y - o.y),
                                                                            static_cast<u32>(z - o.z)))
                                                : 0;
                            out[(x - corner.x) + kGrid * ((z - corner.z) + kGrid * (y - corner.y))] =
                                e.voxels.light[state].cost == 255 ? 1 : 0;
                        }
                    }
                }
            }
        }
    }
}

} // namespace

void spread_light(const u8* opaque, i32 radius, u8* reach) {
    constexpr i32 kMiddle = kGrid / 2;
    static_assert(kGrid == 32);
    radius = std::clamp(radius, 1, kMiddle - 1);
    f32 seen[kGrid][kGrid][kGrid]; // y, z, x; 128 KB
    std::fill_n(reach, usize{kGrid} * kGrid * kGrid, u8{0});
    // Every cell sees what its neighbours towards the light see, weighted by the direction: soft shadows.
    for (i32 ay = 0; ay <= radius; ++ay) {
        for (i32 az = 0; az <= radius; ++az) {
            for (i32 ax = 0; ax <= radius; ++ax) {
                for (i32 k = 0; k < 8; ++k) {
                    const i32 sx = (k & 1) != 0 ? 1 : -1, sy = (k & 2) != 0 ? 1 : -1,
                              sz = (k & 4) != 0 ? 1 : -1;
                    if ((ax == 0 && sx < 0) || (ay == 0 && sy < 0) || (az == 0 && sz < 0)) {
                        continue; // the same cell twice
                    }
                    const i32 x = kMiddle + ax * sx, y = kMiddle + ay * sy, z = kMiddle + az * sz;
                    const i32 sum = ax + ay + az, at = x + kGrid * (z + kGrid * y);
                    f32 v = 1;
                    if (sum != 0) { // the light itself shines, even out of a wall
                        v = 0;
                        if (opaque[at] == 0) {
                            v += ax > 0 ? static_cast<f32>(ax) * seen[y][z][x - sx] : 0;
                            v += ay > 0 ? static_cast<f32>(ay) * seen[y - sy][z][x] : 0;
                            v += az > 0 ? static_cast<f32>(az) * seen[y][z - sz][x] : 0;
                            v /= static_cast<f32>(sum);
                        }
                    }
                    seen[y][z][x] = v;
                    if (opaque[at] == 0 || sum == 0) {
                        reach[at] = static_cast<u8>(1 + v * 254);
                    }
                }
            }
        }
    }
}

void show_weather(VfEngine& e, render::AirScene* out) {
    const VfWeather* w = weather_of(e);
    if (!w) {
        return;
    }
    const render::Vec3 eye = e.view.camera.eye();
    const f64 eyes[3] = {static_cast<f64>(eye.x), static_cast<f64>(eye.y), static_cast<f64>(eye.z)};
    const IVec3 at = cell_of(eyes);
    out->clouds = w->clouds;
    out->fog = w->fog;
    out->wind[0] = w->wind_x, out->wind[1] = w->wind_z;
    const f64 since = static_cast<f64>(e.view.tick_part) * static_cast<f64>(e.dt);
    out->drift[0] = w->drift_x + static_cast<f64>(w->wind_x) * kCloudSpeed * since;
    out->drift[1] = w->drift_z + static_cast<f64>(w->wind_z) * kCloudSpeed * since;
    if (w->rain > 0 || w->wet > 0) {
        mix_biomes(e, at);
        out->wet = w->wet * e.air.rain;
        out->white = w->wet * e.air.snow;
    }
    if (w->rain > 0 && !e.view.cut && !e.view.camera.ortho) {
        out->rain = w->rain * e.air.rain;
        out->snow = w->rain * e.air.snow;
        look_at_roofs(e, at);
        out->roofs_at = e.air.roofs_at;
        out->roofs = e.air.roofs;
    } else {
        e.air.known = false;
    }
    if (const WeatherRuntime& r = e.weather; r.strike_run != 0) {
        const f32 age = (static_cast<f32>(e.ticks_run - r.strike_run) + e.view.tick_part) * e.dt;
        if (age < kFlash) {
            out->flash = (1 - age / kFlash) * (0.65f + 0.35f * std::cos(age * 55));
            out->bolt = age < kFlash * 0.6f;
            std::copy(std::begin(r.strike), std::end(r.strike), std::begin(out->bolt_at));
            out->bolt_look = static_cast<f32>(r.strike_run % 97) / 97;
        }
    }
}

void show_lights(VfEngine& e, render::AirScene* out) {
    struct Found {
        f64 rank;
        VfEntity id;
        f64 pos[3];
        VfPointLight light;
    };
    std::vector<Found> found;
    const render::Vec3 eye = e.view.camera.eye();
    const f64 part = static_cast<f64>(e.view.tick_part);
    e.world.query_each(e.entities.q_lights, [&](const VfEntity* ids, u32 count, void* const* columns) {
        const auto* lights = static_cast<const VfPointLight*>(columns[0]);
        const auto* now = static_cast<const VfTransform*>(columns[1]);
        const auto* before = static_cast<const VfTransform*>(columns[2]); // same layout as core:previous
        for (u32 i = 0; i < count; ++i) {
            const VfPointLight& l = lights[i];
            if (!(l.radius > 0)) {
                continue;
            }
            const VfDVec3& a = now[i].pos;
            VfDVec3 p = a;
            if (before) {
                const VfDVec3& b = before[i].pos;
                if (std::abs(a.x - b.x) + std::abs(a.y - b.y) + std::abs(a.z - b.z) < 4) { // not a jump
                    p = {b.x + (a.x - b.x) * part, b.y + (a.y - b.y) * part, b.z + (a.z - b.z) * part};
                }
            }
            Found f{0,
                    ids[i],
                    {p.x + static_cast<f64>(l.offset.x), p.y + static_cast<f64>(l.offset.y),
                     p.z + static_cast<f64>(l.offset.z)},
                    l};
            f.light.radius = std::min(l.radius, static_cast<f32>(VF_LIGHT_MAX_RADIUS));
            f.rank = std::hypot(f.pos[0] - static_cast<f64>(eye.x), f.pos[1] - static_cast<f64>(eye.y),
                                f.pos[2] - static_cast<f64>(eye.z)) -
                     static_cast<f64>(f.light.radius);
            if (f.rank < kLightsWithin) {
                found.push_back(f);
            }
        }
    });
    const auto nearer = [](const Found& a, const Found& b) {
        return a.rank != b.rank ? a.rank < b.rank : a.id < b.id;
    };
    const usize n = std::min<usize>(found.size(), render::kAirLights);
    std::partial_sort(found.begin(), found.begin() + static_cast<std::ptrdiff_t>(n), found.end(), nearer);
    found.resize(n);
    std::vector<AirView::Light>& kept = e.air.lights;
    std::erase_if(kept, [&](const AirView::Light& l) {
        return std::ranges::none_of(found, [&](const Found& f) { return f.id == l.id; });
    });
    ++e.air.light_turn;
    const f64 seconds = (static_cast<f64>(e.tick) + part) * static_cast<f64>(e.dt);
    for (usize i = 0; i < found.size(); ++i) {
        const Found& f = found[i];
        auto it = std::ranges::find(kept, f.id, &AirView::Light::id);
        const bool fresh = it == kept.end();
        if (fresh) {
            kept.push_back({f.id, {}, std::vector<u8>(usize{kGrid} * kGrid * kGrid), false});
            it = kept.end() - 1;
        }
        const IVec3 cell = cell_of(f.pos);
        const IVec3 corner = cell - IVec3{kGrid / 2, kGrid / 2, kGrid / 2};
        // Again when it goes to another voxel, and one of them each frame: the world around may have changed.
        if (fresh || !e.window || !(it->cell == cell) || e.air.light_turn % found.size() == i) {
            std::vector<u8> opaque(usize{kGrid} * kGrid * kGrid);
            read_opaque(e, corner, opaque.data());
            spread_light(opaque.data(), static_cast<i32>(std::ceil(f.light.radius)) + 1, it->reach.data());
            it->cell = cell;
        }
        render::AirLight l;
        std::copy(std::begin(f.pos), std::end(f.pos), std::begin(l.pos));
        const f64 phase = static_cast<f64>(f.id % 64);
        const f64 dance = std::sin(seconds * 11 + phase) * 0.5 + std::sin(seconds * 17.3 + phase * 2) * 0.3 +
                          std::sin(seconds * 29.1 + phase * 3) * 0.2;
        const f32 bright =
            1 - std::clamp(f.light.flicker, 0.0f, 1.0f) * 0.22f * (1 + static_cast<f32>(dance));
        l.color = render::Vec3{f.light.color.x, f.light.color.y, f.light.color.z} * bright;
        l.radius = f.light.radius;
        l.corner = corner;
        out->lights.push_back(l);
    }
    for (usize i = 0; i < found.size(); ++i) { // `kept` does not grow any more
        out->lights[i].reach = std::ranges::find(kept, found[i].id, &AirView::Light::id)->reach;
    }
}

f32 weather_volume(VfEngine& e, std::string_view sound, f32 heard, const f64 ears[3]) {
    const auto def =
        std::ranges::find_if(e.weather.defs, [&](const auto& d) { return d.second.sound == sound; });
    if (!(heard > 0) || def == e.weather.defs.end()) {
        return 0;
    }
    f32 falls = 1;
    if (def->second.rain > 0) { // wind is heard in every land, rain where it rains
        const IVec3 at = cell_of(ears);
        mix_biomes(e, at);
        falls = e.air.rain + 0.3f * e.air.snow;
    }
    u8 light[4] = {};
    (void)world::LightProbe(e.voxels.world, e.voxels.light).read(cell_of(ears), light);
    const f32 open = static_cast<f32>(light[0]) / 15;
    return heard * falls * (0.08f + 0.92f * open * open);
}

} // namespace vf

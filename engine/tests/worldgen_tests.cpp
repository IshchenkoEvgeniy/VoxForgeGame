// Native tests of terrain generation and streaming (phase 4, W5): determinism of noise, chunks and
// ticks, recipe errors, seams between chunks, parking of edited chunks, saves with a generator.
#include "core/noise.h"
#include "platform/platform.h"
#include "test.h"
#include "world/voxel_content.h"
#include "world/world_save.h"
#include "worldgen/streamer.h"
#include "worldgen/terrain.h"

#include <algorithm>
#include <format>
#include <string>
#include <vector>

using namespace vf;
using namespace vf::world;
using namespace vf::noise;
using namespace vf::worldgen;

namespace {

struct Content {
    VoxelRegistry registry;
    std::vector<Terrain> terrains;
    std::vector<std::string> errors;
    bool ok = false;

    explicit Content(const char* worldgen_text = nullptr, const char* structures_text = nullptr) {
        ContentPack pack;
        std::string error;
        if (!read_content_pack("engine/tests/content/core", &pack, &error)) {
            errors.push_back(error);
            return;
        }
        if (worldgen_text) {
            pack.worldgen = {{"w.toml", worldgen_text}};
        }
        if (structures_text) {
            pack.structures = {{"s.toml", structures_text}};
        }
        const ContentPack packs[] = {std::move(pack)};
        ok =
            load_voxel_types(packs, &registry, &errors) && load_terrains(packs, registry, &terrains, &errors);
    }
    const Terrain& get(std::string_view name) const {
        return *std::find_if(terrains.begin(), terrains.end(),
                             [&](const Terrain& t) { return t.name == name; });
    }
};

bool has_error(const Content& c, std::string_view part) {
    return std::any_of(c.errors.begin(), c.errors.end(),
                       [&](const std::string& e) { return e.find(part) != std::string::npos; });
}

void test_noise(vf::test::Runner& t) {
    for (const i32 scale : {3, 24, 80}) { // a grid is the same noise, faster
        i32 grid[9 * 9 * 9];
        noise3_grid(7, {-50, 13, -9}, {4, 8, 4}, 9, scale, grid);
        u32 other = 0;
        for (i32 i = 0; i < 9 * 9 * 9; ++i) {
            other += grid[i] != noise3(7, -50 + i % 9 * 4, 13 + i / 81 * 8, -9 + i / 9 % 9 * 4, scale);
        }
        VF_CHECK(t, other == 0);
    }
    VF_CHECK(t, floor_div(-1, 8) == -1 && floor_div(-8, 8) == -1 && floor_div(-9, 8) == -2 &&
                    floor_div(7, 8) == 0);
    i32 lo = 0, hi = 0, step2 = 0, step3 = 0;
    for (i32 i = -20000; i < 20000; ++i) {
        const i32 a = noise2(7, i, i / 3, 64), b = noise3(7, i, i / 5, -i / 7, 64);
        lo = std::min({lo, a, b});
        hi = std::max({hi, a, b});
        step2 = std::max(step2, std::abs(a - noise2(7, i + 1, i / 3, 64)));
        step3 = std::max(step3, std::abs(b - noise3(7, i + 1, i / 5, -i / 7, 64)));
    }
    VF_CHECK(t, lo >= -kOne && hi <= kOne && lo < -kOne / 2 && hi > kOne / 2);
    VF_CHECK(t, step2 < kOne / 10 && step3 < kOne / 10); // smooth, also across cells and zero
    VF_CHECK(t, noise2(7, 64, -128, 64) == 0 && noise3(7, 64, 0, -128, 64) == 0);
    VF_CHECK(t, noise2(7, 10, 10, 64) != noise2(8, 10, 10, 64));
    // Far away: no overflow.
    const i32 far_value = fractal2(7, (1 << 24) - 1, -(1 << 24), 65536, 8);
    VF_CHECK(t, far_value >= -kOne && far_value <= kOne);
}

void test_recipes(vf::test::Runner& t) {
    const Content good;
    VF_CHECK(t, good.ok && good.terrains.size() == 5 && good.terrains[2].name == "core:flat");
    VF_CHECK(t, good.get("core:hills").fingerprint != good.get("core:flat").fingerprint);

    const Content bad(R"([a]
rock = "core:nothing"
height = { base = 1, scale = 1 }
colour = 3

[b]
rock = "core:granite"
veins = [{ state = "core:basalt", radius = [3, 40], y = [0, 10] }]
)");
    VF_CHECK(t, !bad.ok && bad.terrains.empty());
    VF_CHECK(t,
             has_error(bad, "w.toml:2: ") && has_error(bad, "w.toml:3: 'scale' expects an integer 2..65536"));
    VF_CHECK(t, has_error(bad, "w.toml:4: unknown key 'colour'"));
    VF_CHECK(t, has_error(bad, "missing 'height'") && has_error(bad, "'radius' expects [low, high]"));

    const Content more(R"([hills]
rock = "core:granite"
height = { base = 40 }
mountains = { amplitude = 5000 }
peaks = { surface = [] }
cliffs = { state = "core:basalt", slope = 5 }
)");
    VF_CHECK(t, !more.ok && has_error(more, "'amplitude' expects an integer") &&
                    has_error(more, "'from' expects an integer") &&
                    has_error(more, "'slope' expects an integer"));

    const Content changed("[hills]\nrock = \"core:granite\"\nheight = { base = 41 }\n");
    VF_CHECK(t, changed.ok && changed.terrains[0].fingerprint != good.get("core:hills").fingerprint);
}

void test_terrain(vf::test::Runner& t) {
    const Content c;
    const Terrain& hills = c.get("core:hills");
    const ChannelRegistry channels;
    VoxelState granite = 0, grass = 0, water = 0;
    std::string error;
    VF_CHECK(t, c.registry.find_state("core:granite", &granite, &error) &&
                    c.registry.find_state("core:log", &grass, &error) &&
                    c.registry.find_state("core:lamp", &water, &error));

    // Four chunks up and down, 6 x 6: any order gives the same world.
    VoxelWorld a(channels), b(channels), other(channels);
    std::vector<IVec3> coords;
    for (i32 i = 0; i < 6 * 6 * 6; ++i) {
        coords.push_back({i % 6 - 3, i / 36 - 2, i / 6 % 6 - 3});
    }
    bool ok = true;
    for (usize i = 0; i < coords.size(); ++i) {
        ok = ok && a.insert_chunk(generate_chunk(hills, 1, channels, coords[i]));
        ok = ok && b.insert_chunk(generate_chunk(hills, 1, channels, coords[coords.size() - 1 - i]));
        ok = ok && other.insert_chunk(generate_chunk(hills, 2, channels, coords[i]));
    }
    VF_CHECK(t, ok && a.hash() == b.hash() && a.hash() != other.hash());
    // Changes of this value change every existing world: raise kTerrainVersion then.
    VF_CHECK(t, a.hash() == 0xEAD9181CC3C6855Eull);

    // Surface, fluid and air are where the height says.
    u32 wrong = 0, columns_under_water = 0, caves = 0;
    for (i32 z = -96; z < 96; z += 3) {
        for (i32 x = -96; x < 96; x += 3) {
            const i32 h = terrain_height(hills, 1, x, z);
            u32 v = 0;
            for (i32 y = -64; y < 128; ++y) {
                (void)a.get({x, y, z}, kBlocks, &v);
                if (y >= h) {
                    wrong += v != (y < 32 ? water : kAir);
                } else if (v == kAir) {
                    ++caves;
                    wrong += h < 32 && y >= h - 8; // the sea does not leak
                } else {
                    wrong += v == water || (y == h - 1) != (v == grass);
                }
            }
            columns_under_water += h < 32;
        }
    }
    VF_CHECK(t, wrong == 0);
    VF_CHECK(t, columns_under_water > 0 && caves > 100);

    // No seams: as many voxels change across a chunk border as across the planes next to it.
    const auto changes = [&](int axis, i32 at) { // between the planes at - 1 and at
        u32 n = 0;
        for (i32 i = 0; i < 64 * 64; ++i) {
            const i32 u = i % 64 - 32, w = i / 64 - 64;
            const IVec3 q = axis == 0 ? IVec3{at, w, u} : axis == 1 ? IVec3{u, at, w} : IVec3{u, w, at};
            const IVec3 p = q - IVec3{axis == 0, axis == 1, axis == 2};
            u32 x = 0, y = 0;
            n += !a.get(p, kBlocks, &x) || !a.get(q, kBlocks, &y) || x != y;
        }
        return n;
    };
    for (int axis = 0; axis < 3; ++axis) {
        for (const i32 at : {-32, 0}) {
            u32 near = 0;
            for (const i32 d : {-2, -1, 1, 2}) {
                near = std::max(near, changes(axis, at + d));
            }
            VF_CHECK(t, near > 0 && changes(axis, at) <= near * 2);
        }
    }
}

// Mountains, their other surface and cliffs; the same across chunk borders.
void test_caves(vf::test::Runner& t) {
    const auto recipe = [](const char* more) {
        return std::string("[deep]\nrock = \"core:granite\"\nheight = { base = 60 }\n") + more;
    };
    const std::string plain = recipe("caves = { scale = 64, width = 6 }\n");
    const std::string rich = recipe(
        R"(caves = { scale = 64, width = 6, halls = { scale = 80, from = 40, y = [-200, 0] }, clefts = { scale = 100, width = 3, from = -20, y = [10, 100] }, floor = [{ state = "core:lamp", chance = 200 }], ceiling = [{ state = "core:log", chance = 200, clumps = 20 }] }
veins = [{ state = "core:basalt", radius = [3, 3], per_chunk = 4, y = [-1024, 40], chance = 50, density = 40 }]
)");
    const Content a(plain.c_str()), c(rich.c_str());
    VF_CHECK(t, a.ok && c.ok);
    if (!a.ok || !c.ok) {
        return;
    }
    const ChannelRegistry channels;
    VoxelState lamp = 0, log = 0, basalt = 0;
    std::string error;
    VF_CHECK(t, c.registry.find_state("core:lamp", &lamp, &error) &&
                    c.registry.find_state("core:log", &log, &error) &&
                    c.registry.find_state("core:basalt", &basalt, &error));
    VoxelWorld old(channels), w(channels);
    for (i32 i = 0; i < 6 * 6 * 6; ++i) {
        const IVec3 at{i % 6 - 3, i / 36 - 4, i / 6 % 6 - 3};
        (void)old.insert_chunk(generate_chunk(a.get("core:deep"), 5, channels, at));
        (void)w.insert_chunk(generate_chunk(c.get("core:deep"), 5, channels, at));
    }
    u32 floating = 0, lamps = 0, logs = 0, ore = 0, halls = 0, clefts = 0, between = 0, closed = 0;
    for (i32 y = -126; y < 62; ++y) {
        for (i32 z = -94; z < 94; ++z) {
            for (i32 x = -94; x < 94; ++x) {
                u32 was = 0, v = 0, below = 0, above = 0;
                (void)old.get({x, y, z}, kBlocks, &was);
                (void)w.get({x, y, z}, kBlocks, &v);
                (void)w.get({x, y - 1, z}, kBlocks, &below);
                (void)w.get({x, y + 1, z}, kBlocks, &above);
                // Chunks know nothing of each other: over a border too everything has something to hold on
                // to.
                floating += v == lamp && (below == kAir || below == lamp || below == log);
                floating += v == log && (above == kAir || above == lamp || above == log);
                lamps += v == lamp;
                logs += v == log;
                ore += v == basalt;
                const bool open = v == kAir || v == lamp || v == log;
                closed += was == kAir && !open; // the tunnels stay where they were
                const bool more = open && was != kAir;
                (y < 0 ? halls : y < 10 ? between : clefts) += more;
            }
        }
    }
    VF_CHECK(t, floating == 0 && closed == 0 && between == 0);
    VF_CHECK(t, lamps > 100 && logs > 100 && logs < lamps);
    VF_CHECK(t, halls > 1000 && clefts > 1000);
    // A ball of radius 3 has 123 voxels: 4 places in 6 * 6 * 5 chunks and a bit, half of them, 40% filled.
    VF_CHECK(t, ore > 8000 && ore < 20000);
    const Content bad(recipe("caves = { hall = 1 }\n").c_str());
    VF_CHECK(t, !bad.ok && has_error(bad, "hall"));
}

void test_mountains(vf::test::Runner& t) {
    const Content c(R"([alps]
rock = "core:granite"
height = { base = 20, amplitude = 10, scale = 128 }
mountains = { amplitude = 90, scale = 256, from = -20 }
surface = [{ state = "core:log", depth = 2 }]
peaks = { from = 60, surface = [{ state = "core:lamp", depth = 1 }] }
cliffs = { state = "core:basalt", slope = 100 }
)");
    VF_CHECK(t, c.ok);
    if (!c.ok) {
        return;
    }
    const Terrain& alps = c.get("core:alps");
    const ChannelRegistry channels;
    VoxelState grass = 0, snow = 0, cliff = 0;
    std::string error;
    VF_CHECK(t, c.registry.find_state("core:log", &grass, &error) &&
                    c.registry.find_state("core:lamp", &snow, &error) &&
                    c.registry.find_state("core:basalt", &cliff, &error));
    VoxelWorld w(channels);
    for (i32 i = 0; i < 12 * 12 * 5; ++i) {
        (void)w.insert_chunk(generate_chunk(alps, 3, channels, {i % 12 - 6, i / 144 - 1, i / 12 % 12 - 6}));
    }
    u32 wrong = 0, low = 0, high = 0, steep = 0;
    i32 top = 0;
    for (i32 z = -190; z < 190; ++z) {
        for (i32 x = -190; x < 190; ++x) {
            const i32 h = terrain_height(alps, 3, x, z);
            const i64 dx = terrain_height(alps, 3, x + 1, z) - terrain_height(alps, 3, x - 1, z);
            const i64 dz = terrain_height(alps, 3, x, z + 1) - terrain_height(alps, 3, x, z - 1);
            u32 v = 0, above = 0;
            (void)w.get({x, h - 1, z}, kBlocks, &v);
            (void)w.get({x, h, z}, kBlocks, &above);
            const bool is_steep = dx * dx + dz * dz > 4;
            wrong +=
                above != kAir || (v == cliff) != is_steep || (h <= 52 && v == snow) || (h > 68 && v == grass);
            low += v == grass;
            high += v == snow;
            steep += v == cliff;
            top = std::max(top, h);
        }
    }
    VF_CHECK(t, wrong == 0);
    VF_CHECK(t, low > 1000 && high > 1000 && steep > 1000 && top > 80 && top <= 120);
}

struct Rig {
    const Content& content;
    ChannelRegistry channels;
    VoxelWorld world{channels};
    jobs::Pool pool;
    Streamer streamer;
    std::string error;

    Rig(const Content& c, u32 threads, const char* terrain = "core:hills") : content(c) {
        pool.start(threads);
        streamer.set_generator(terrain ? &c.get(terrain) : nullptr, 5, pool);
    }
    ~Rig() { streamer.restart(pool); }
    bool source(const char* name, IVec3 pos, i32 radius, i32 height) {
        return streamer.set_source({name, pos, radius, height}, &error);
    }
    bool settle() {
        for (int i = 0; i < 2000; ++i) {
            streamer.tick(world, pool);
            if (streamer.idle() && i > 64) { // unloading needs a few ticks more
                return true;
            }
        }
        return false;
    }
};

// Everything that a tick can see: which chunks are loaded and what they hold.
u64 loaded_hash(const VoxelWorld& w) {
    u64 h = w.hash(w.chunk_count());
    for (const ChunkHandle c : w.sorted_chunks()) {
        const IVec3 p = w.resolve(c)->coord();
        h = hash3(h, p.x, p.y, p.z);
    }
    return h;
}

void test_biomes(vf::test::Runner& t) {
    const Content c;
    VF_CHECK(t, c.ok);
    if (!c.ok) {
        return;
    }
    const Terrain& land = c.get("core:woods");
    const ChannelRegistry channels;
    std::string error;
    const auto state = [&](const char* name) {
        VoxelState s = 0;
        VF_CHECK(t, c.registry.find_state(name, &s, &error));
        return s;
    };
    const VoxelState log = state("core:log"), grass = state("core:lamp[lit=true]"),
                     patch = state("core:lamp[level=3]"), reed = state("core:lamp[level=1]"),
                     reed_top = state("core:lamp[level=2]");
    VoxelWorld a(channels), b(channels);
    constexpr i32 kSide = 8;
    bool ok = true;
    for (i32 i = 0; i < kSide * kSide * 4; ++i) {
        const auto at = [](i32 k) {
            return IVec3{k % kSide - 4, k / (kSide * kSide) - 2, k / kSide % kSide - 4};
        };
        ok = ok && a.insert_chunk(generate_chunk(land, 5, channels, at(i)));
        ok = ok && b.insert_chunk(generate_chunk(land, 5, channels, at(kSide * kSide * 4 - 1 - i)));
    }
    VF_CHECK(t, ok && a.hash() == b.hash());
    const auto get = [&](i32 x, i32 y, i32 z) {
        u32 v = 0;
        (void)a.get({x, y, z}, kBlocks, &v);
        return v;
    };
    u32 trees = 0, broken = 0, across = 0, flowers = 0, patches = 0, reeds = 0, wrong = 0, seen[2] = {};
    for (i32 z = -120; z < 120; ++z) {
        for (i32 x = -120; x < 120; ++x) {
            const i32 h = terrain_height(land, 5, x, z), id = biome_at(land, 5, x, z);
            const u32 v = get(x, h, z), ground = get(x, h - 1, z);
            ++seen[id];
            patches += ground == patch;
            wrong += ground == patch && id != 1;
            flowers += v == grass;
            wrong += v == grass && (id != 0 || ground == kAir);
            reeds += v == reed;
            wrong += (v == reed) != (get(x, h + 1, z) == reed_top) || (v == reed && id != 1);
            // On a slope a trunk stands in the ground by up to three voxels.
            i32 y = h;
            if (v != log || ground == log) {
                continue;
            }
            ++trees;
            while (get(x, y + 1, z) == log) {
                ++y;
            }
            across += (x - 3) >> 5 != (x + 3) >> 5 || h >> 5 != (y + 1) >> 5;
            for (i32 dx = -3; dx <= 3; ++dx) {
                // Another trunk or the hill may stand there, air may not.
                broken += get(x + dx, y + 1, z) == kAir;
            }
            wrong += id != 0;
        }
    }
    VF_CHECK(t, trees > 200 && across > 20 && broken == 0);
    VF_CHECK(t, flowers > 100 && reeds > 50 && patches > 100 && wrong == 0);
    VF_CHECK(t, seen[0] > 5000 && seen[1] > 5000);

    // Another tree is another land: a save must notice.
    const Content other(nullptr, "[tree]\nblocks = { \"core:log\" = [0, 0, 0, 1] }\n");
    VF_CHECK(t, other.ok && other.get("core:woods").fingerprint != land.fingerprint);
    // Lands may share biomes.
    const Content shared(R"([a]
rock = "core:granite"
height = { base = 1 }
biomes = "core:b"
[b]
rock = "core:granite"
height = { base = 1 }
[[b.biomes]]
name = "wood"
climate = [0, 0]
plants = [{ structures = ["core:tree"], chance = 5 }]
[c]
rock = "core:granite"
height = { base = 1 }
biomes = "core:b"
)");
    VF_CHECK(t, shared.ok && shared.get("core:a").biomes.size() == 1 &&
                    shared.get("core:c").structures.size() == 1);
    const Content nobody("[a]\nrock = \"core:granite\"\nheight = { base = 1 }\nbiomes = \"core:x\"\n");
    VF_CHECK(t, !nobody.ok && has_error(nobody, "w.toml:4: 'biomes' names no terrain with its own biomes"));

    const Content bad(R"([a]
rock = "core:granite"
height = { base = 1 }
[[a.biomes]]
name = "x"
climate = [0, 300]
plants = [{ structures = ["core:bush"], chance = 5 }]
)",
                      "[tree]\nblocks = { \"core:log\" = [30, 0, 0, 1], \"core:nothing\" = [0, 0, 0, 1] }\n");
    VF_CHECK(t, !bad.ok && has_error(bad, "s.toml:2: 'core:log' expects [x, y, z, length") &&
                    has_error(bad, "core:nothing") && has_error(bad, "'climate' expects") &&
                    has_error(bad, "unknown structure 'core:bush'"));
}

// The land far away is the land one walks to: the same heights, trees where chunks put them.
void test_far_land(vf::test::Runner& t) {
    std::string tree = "[tree]\nblocks = { \"core:granite\" = [";
    for (i32 i = 0; i < 40; ++i) { // 5 x 5 x 8
        tree += std::format("{}-2, {}, {}, 5", i != 0 ? ", " : "", i / 5, i % 5 - 2);
    }
    const Content c(R"([c]
rock = "core:granite"
height = { base = 40, amplitude = 20, scale = 200 }
grid = 8
[[c.biomes]]
name = "wood"
climate = [0, 0]
plants = [{ structures = ["core:tree"], chance = 500 }]
)",
                    (tree + "] }\n").c_str());
    VF_CHECK(t, c.ok);
    if (!c.ok) {
        return;
    }
    const Terrain& land = c.get("core:c");
    VF_CHECK(t, land.structures[0].area == 25 && land.structures[0].height == 8);
    // A box of 5 x 5 x 8 in cells of two: a top and four walls, nothing below, no trunk of its own.
    VF_CHECK(t, land.structures[0].shape[0].size() == 5);
    constexpr i32 kSide = 16;
    for (const i32 step : {2, 4, 8, 16, 32}) {
        std::vector<world::FarCell> a(kSide * kSide), b(kSide * kSide);
        std::vector<world::FarTree> trees, other;
        sample_far(land, 7, -3 * step, 5 * step, step, kSide, a.data(), &trees);
        sample_far(land, 7, -2 * step, 5 * step, step, kSide, b.data(), &other); // one cell further
        u32 crowns = 0;
        for (i32 z = 0; z < kSide; ++z) {
            for (i32 x = 0; x < kSide; ++x) {
                const world::FarCell& f = a[static_cast<usize>(x + z * kSide)];
                const i32 wx = (x - 3) * step + step / 2, wz = (z + 5) * step + step / 2;
                VF_CHECK(t, f.ground == terrain_height(land, 7, wx, wz) && f.state != kAir);
                crowns += f.cover != 0 ? 1 : 0;
                if (x > 0) { // tiles agree about the cells between them
                    const world::FarCell& g = b[static_cast<usize>(x - 1 + z * kSide)];
                    VF_CHECK(t, f.ground == g.ground && std::abs(f.tall - g.tall) <= 1 &&
                                    std::abs(f.cover - g.cover) <= 1);
                }
            }
        }
        VF_CHECK(t, (step >= kFarTrees) == (crowns > kSide) && (step >= kFarTrees) == trees.empty());
        // They stand where chunks have them, and both squares know those between them.
        const ChannelRegistry channels;
        u32 there = 0, both = 0, shared = 0;
        for (const world::FarTree& f : trees) {
            const IVec3 chunk{floor_div(f.x, 32), floor_div(f.y + 3, 32), floor_div(f.z, 32)};
            const auto made = generate_chunk(land, 7, channels, chunk);
            u32 state = 0;
            state = made->get(channels, kBlocks,
                              voxel::local_index(static_cast<u32>(f.x & 31), static_cast<u32>((f.y + 3) & 31),
                                                 static_cast<u32>(f.z & 31)));
            there += state != kAir;
            if (f.x >= -2 * step) {
                ++shared;
                both += std::any_of(other.begin(), other.end(), [&](const world::FarTree& o) {
                    return o.x == f.x && o.z == f.z && o.y == f.y;
                });
            }
        }
        VF_CHECK(t, there * 10 >= trees.size() * 9 && both == shared);
    }
}

void test_streaming_threads(vf::test::Runner& t) {
    const Content c;
    std::vector<u64> expected;
    for (const u32 threads : {1u, 4u, 8u}) {
        Rig r(c, threads);
        std::vector<u64> seen;
        for (i32 tick = 0; tick < 120; ++tick) {
            const i32 x = tick * 11 + (tick >= 20 ? 3000 : 0); // a jump while chunks are in flight
            VF_CHECK(t, r.source("a", {x, 40, -tick * 5}, 4, 2));
            if (tick == 30) {
                VF_CHECK(t, r.source("b", {-300, 0, 200}, 3, 1));
            }
            if (tick == 70) {
                VF_CHECK(t, r.streamer.remove_source("b"));
            }
            if (tick % 7 == 0) { // edits what is there; some of it is parked later
                (void)r.world.fill_box({{x - 20, 0, 0}, {x + 20, 50, 9}}, kBlocks, 2);
            }
            r.streamer.tick(r.world, r.pool);
            seen.push_back(loaded_hash(r.world));
        }
        VF_CHECK(t, r.streamer.stats().cancelled > 0 && r.streamer.stats().unloaded > 0);
        VF_CHECK(t, r.streamer.stats().parked > 0);
        if (expected.empty()) {
            expected = seen;
        }
        VF_CHECK(t, seen == expected);
    }
}

void test_streaming(vf::test::Runner& t) {
    const Content c;
    Rig r(c, 4);
    r.streamer.tick(r.world, r.pool);
    VF_CHECK(t, r.world.chunk_count() == 0 && r.streamer.idle()); // nobody is interested

    VF_CHECK(t, r.source("cam", {0, 0, 0}, 3, 1));
    r.streamer.tick(r.world, r.pool);
    VF_CHECK(t, r.streamer.in_flight() == kLoadsPerTick && r.world.chunk_count() == 0);
    for (u32 i = 0; i < kLatency; ++i) {
        r.streamer.tick(r.world, r.pool);
    }
    VF_CHECK(t, r.world.chunk_count() == kLoadsPerTick && r.world.find_chunk({0, 0, 0}).valid());
    VF_CHECK(t, r.settle() && r.world.chunk_count() == 29 * 3); // 29 columns in radius 3

    // An edited chunk survives being out of interest; a generated one is made anew.
    const u64 before = r.world.hash();
    VF_CHECK(t, r.world.set({1, 1, 1}, kBlocks, 3));
    const u64 edited = r.world.hash();
    VF_CHECK(t, edited != before && r.source("cam", {3200, 0, 0}, 3, 1) && r.settle());
    VF_CHECK(t, r.world.parked_count() == 1 && r.world.chunk_count() == 29 * 3);
    u32 v = 0;
    VF_CHECK(t, !r.world.get({1, 1, 1}, kBlocks, &v) && !r.world.set({1, 1, 1}, kBlocks, 1));
    VF_CHECK(t, r.source("cam", {0, 0, 0}, 3, 1) && r.settle());
    VF_CHECK(t, r.world.parked_count() == 0 && r.world.hash() == edited);

    // Commands: a box at once, creation over a parked chunk brings it back.
    VF_CHECK(t, r.streamer.load_box(r.world, r.pool, {{0, 0, 0}, {5, 0, 0}}) == 2);
    r.world.park_chunk(r.world.find_chunk({0, 0, 0}));
    VF_CHECK(t, r.world.create_chunk({0, 0, 0}).valid() && r.world.get({1, 1, 1}, kBlocks, &v) && v == 3);

    // Hysteresis: a step to the next chunk unloads nothing.
    const u64 unloaded = r.streamer.stats().unloaded;
    VF_CHECK(t, r.source("cam", {32, 0, 0}, 3, 1) && r.settle() && r.streamer.stats().unloaded == unloaded);

    VF_CHECK(t, !r.source("big", {0, 0, 0}, 64, 64) && r.error.find("the limit is") != std::string::npos);
    VF_CHECK(t, r.streamer.sources().size() == 1 && !r.streamer.remove_source("big"));
    // Above and below the world there is nothing to load.
    VF_CHECK(t, r.source("cam", {0, 1023, 0}, 0, 3) && r.settle());
    VF_CHECK(t, r.world.find_chunk({0, 31, 0}).valid() && !r.world.find_chunk({0, 32, 0}).valid());
}

void test_save(vf::test::Runner& t) {
    const Content c;
    Rig r(c, 4);
    const std::string dir = platform::temp_dir() + "vf_worldgen_" + std::to_string(platform::process_id());
    VF_CHECK(t, r.source("cam", {0, 40, 0}, 3, 1) && r.settle());
    VF_CHECK(t, take_snapshot(r.world, true).chunks.empty()); // nothing was edited
    VF_CHECK(t, r.world.set({5, 40, 5}, kBlocks, 3));
    VF_CHECK(t, r.world.fill_box({{64, 32, 0}, {95, 63, 31}}, kBlocks, kAir)); // dug out completely
    r.world.park_chunk(r.world.find_chunk({0, 1, 0}));

    SaveRequest q;
    q.dir = dir;
    q.registry = &c.registry;
    q.meta.name = "g";
    q.meta.generator = {"core:hills", 5, c.get("core:hills").fingerprint};
    SaveResult saved;
    const WorldSnapshot s = take_snapshot(r.world, true);
    VF_CHECK(t, s.chunks.size() == 2 && write_save(q, s, &r.pool, &saved, &r.error)); // the parked one too
    VF_CHECK(t, take_snapshot(r.world, false).chunks.empty());
    mark_unsaved(r.world, s);
    VF_CHECK(t, r.world.find_any({0, 1, 0})->unsaved());

    Rig copy(c, 4);
    LoadedWorld loaded;
    const DecodeContext ctx{&c.registry, &copy.channels, false};
    VF_CHECK(t, read_save(dir, ctx, copy.world.height(), nullptr, &loaded, &copy.error));
    VF_CHECK(t, loaded.manifest.generator.terrain == "core:hills" && loaded.manifest.generator.seed == 5 &&
                    loaded.manifest.generator.fingerprint == q.meta.generator.fingerprint);
    for (auto& chunk : loaded.chunks) {
        VF_CHECK(t, chunk->modified() && !chunk->unsaved() && copy.world.insert_chunk(std::move(chunk)));
    }
    VF_CHECK(t, copy.source("cam", {0, 40, 0}, 3, 1) && copy.settle());
    (void)r.world.unpark_chunk({0, 1, 0});
    VF_CHECK(t, loaded_hash(copy.world) == loaded_hash(r.world));

    SaveManifest m;
    VF_CHECK(t, !manifest_from_toml("format = 1\nname = \"a\"\nseed = \"1\"\ntick = 0\ngeneration = 1\n"
                                    "regions = []\n[generator]\nterrain = \"core:hills\"\nseed = 5\n",
                                    "m", &m, &r.error));
    for (const std::string& f : platform::dir_list(dir + "/regions")) {
        (void)platform::file_delete(dir + "/regions/" + f);
    }
    (void)platform::file_delete(dir + "/world.toml");
    (void)platform::dir_remove_empty(dir + "/regions");
    (void)platform::dir_remove_empty(dir);
}

} // namespace

void run_worldgen_tests(vf::test::Runner& t) {
    t.begin("worldgen: noise");
    test_noise(t);
    t.begin("worldgen: recipes");
    test_recipes(t);
    t.begin("worldgen: terrain");
    test_terrain(t);
    t.begin("worldgen: mountains");
    test_mountains(t);
    t.begin("worldgen: caves");
    test_caves(t);
    t.begin("worldgen: biomes and structures");
    test_biomes(t);
    t.begin("worldgen: far land");
    test_far_land(t);
    t.begin("worldgen: streaming threads");
    test_streaming_threads(t);
    t.begin("worldgen: streaming");
    test_streaming(t);
    t.begin("worldgen: save");
    test_save(t);
}

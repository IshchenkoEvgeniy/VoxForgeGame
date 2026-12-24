// Fluids that flow (engine/src/sim/fluids) and the surface they get (engine/src/render/fluid_mesh).
#include "app/engine.h"
#include "render/fluid_mesh.h"
#include "render/world_textures.h"
#include "test.h"

#include <memory>
#include <string>
#include <vector>

namespace {

using namespace vf;
using vf::test::Runner;

struct World {
    std::unique_ptr<VfEngine> holder = std::make_unique<VfEngine>();
    VfEngine& e = *holder;
    bool ok = false;

    explicit World(u32 threads = 1) {
        e.jobs.start(threads);
        e.command_buffer.reset(&e.world, 0, true);
        register_entity_types(e);
        const std::string packs[] = {"examples/content/nature"};
        ok = load_voxel_content(e, packs);
        for (i32 i = 0; i < 8; ++i) {
            e.voxels.world.create_chunk({(i & 1) - 1, (i >> 1 & 1) - 1, (i >> 2) - 1});
        }
        fill({{-32, -8, -32}, {31, -1, 31}}, "nature:stone");
    }
    u32 state(const std::string& name) {
        world::VoxelState s = 0;
        std::string error;
        ok = ok && e.voxels.registry.find_state(name, &s, &error);
        return s;
    }
    void fill(IBox box, const std::string& name) {
        world::EditBuffer edits;
        edits.fill({box, world::kBlocks, state(name)});
        const world::EditBuffer* list[] = {&edits};
        (void)apply_voxel_edits(e, list);
    }
    void put(IVec3 p, const std::string& name) { fill({p, p}, name); }
    std::string at(IVec3 p) {
        u32 s = 0;
        return e.voxels.world.get(p, world::kBlocks, &s) ? e.voxels.registry.state_name(s) : "not loaded";
    }
    u32 run(u32 ticks = 2000) { // until everything stands; returns the ticks
        for (u32 i = 0; i < ticks; ++i) {
            if (e.voxels.fluids.pending() == e.voxels.fluids.waiting()) {
                return i;
            }
            ++e.tick;
            run_fluids(e);
        }
        return ticks;
    }
};

constexpr const char* kSource = "nature:water[level=source]";
constexpr const char* kAirName = "core:air";

void run_spreading(Runner& t) {
    t.begin("fluids: spreads, falls and dries up");
    World w;
    w.put({0, 0, 0}, "nature:water");
    VF_CHECK(t, w.ok);
    VF_CHECK(t, w.run() < 100);
    VF_CHECK(t, w.at({0, 0, 0}) == kSource);
    VF_CHECK(t, w.at({1, 0, 0}) == "nature:water[level=7]");
    VF_CHECK(t, w.at({3, 0, 4}) == "nature:water[level=1]");
    VF_CHECK(t, w.at({4, 0, 4}) == kAirName);
    VF_CHECK(t, w.at({8, 0, 0}) == kAirName);
    const u64 looked = w.e.voxels.fluids.looked_at();
    (void)w.run(50);
    VF_CHECK(t, w.e.voxels.fluids.looked_at() == looked); // standing water costs nothing

    w.fill({{3, -6, 0}, {3, -1, 0}}, "core:air"); // a shaft in its way
    VF_CHECK(t, w.run() < 200);
    VF_CHECK(t, w.at({3, -1, 0}) == "nature:water[level=falling]");
    VF_CHECK(t, w.at({3, -6, 0}) == "nature:water[level=falling]");

    w.put({0, 0, 0}, "core:air");
    VF_CHECK(t, w.run() < 300);
    const bool gone = [&] {
        for (i32 z = -9; z <= 9; ++z) {
            for (i32 x = -9; x <= 9; ++x) {
                if (w.at({x, 0, z}) != kAirName) {
                    return false;
                }
            }
        }
        return w.at({3, -6, 0}) == kAirName;
    }();
    VF_CHECK(t, gone);
}

void run_sources(Runner& t) {
    t.begin("fluids: a ditch between two sources fills up, lava does not renew");
    World w;
    w.fill({{0, -1, 0}, {2, -1, 0}}, "core:air");
    w.put({0, -1, 0}, "nature:water");
    w.put({2, -1, 0}, "nature:water");
    (void)w.run();
    VF_CHECK(t, w.at({1, -1, 0}) == kSource);
    w.fill({{0, -1, 9}, {2, -1, 9}}, "core:air");
    w.put({0, -1, 9}, "nature:lava");
    w.put({2, -1, 9}, "nature:lava");
    (void)w.run();
    VF_CHECK(t, w.at({1, -1, 9}) == "nature:lava[level=3]");
    // Two fluids do not mix.
    w.fill({{0, -1, 20}, {3, -1, 20}}, "core:air");
    w.put({0, -1, 20}, "nature:water");
    w.put({3, -1, 20}, "nature:lava");
    (void)w.run();
    VF_CHECK(t, w.at({1, -1, 20}).starts_with("nature:water") && w.at({2, -1, 20}).starts_with("nature:"));
}

void run_edges(Runner& t) {
    t.begin("fluids: waits at chunks that are not loaded, goes on when they are");
    World w;
    w.put({30, 0, 0}, "nature:water");
    (void)w.run();
    VF_CHECK(t, w.at({31, 0, 0}) == kAirName); // the neighbour of its neighbour is unknown
    VF_CHECK(t, w.e.voxels.fluids.waiting() > 0);
    w.e.voxels.world.create_chunk({1, 0, 0});
    w.e.voxels.world.create_chunk({1, -1, 0});
    w.e.voxels.world.create_chunk({1, 0, -1});
    w.e.voxels.world.create_chunk({1, -1, -1});
    w.fill({{32, -8, -32}, {63, -1, 31}}, "nature:stone");
    ++w.e.tick;
    run_fluids(w.e);
    (void)w.run();
    VF_CHECK(t, w.at({31, 0, 0}) == "nature:water[level=7]");
    VF_CHECK(t, w.at({36, 0, 0}) == "nature:water[level=2]");
}

void run_threads(Runner& t) {
    t.begin("fluids: the same for any number of threads and after a pause for loading");
    u64 hash[3] = {};
    for (u32 i = 0; i < 3; ++i) {
        World w(i == 1 ? 4 : 1);
        for (i32 k = 0; k < 40; ++k) {
            w.put({k * 7 % 60 - 30, k % 5, k * 11 % 60 - 30}, "nature:water");
        }
        if (i == 2) { // the pending cells are not in a save: they are found again
            (void)w.run(23);
            w.e.voxels.fluids.clear();
            w.e.voxels.fluids.wake_all(w.e.voxels.world, w.e.tick);
        }
        (void)w.run();
        hash[i] = w.e.voxels.world.hash();
    }
    VF_CHECK(t, hash[0] == hash[1]);
    VF_CHECK(t, hash[0] == hash[2]);
}

void run_surface(Runner& t) {
    t.begin("fluids: the surface of standing water is one face, streams slope without gaps");
    World w;
    const std::vector<render::FluidLook> looks = render::fluid_looks(w.e.voxels.registry);
    const std::vector<u64> glass = render::see_through_states(w.e.voxels.registry);
    std::vector<u16> v(mesh::kPaddedVolume, static_cast<u16>(w.state("nature:stone")));
    const u16 water = static_cast<u16>(w.state("nature:water"));
    for (u32 z = 0; z < 34; ++z) {
        for (u32 x = 0; x < 34; ++x) {
            v[mesh::padded_index(x, 9, z)] = v[mesh::padded_index(x, 10, z)] = water;
            for (u32 y = 11; y < 34; ++y) {
                v[mesh::padded_index(x, y, z)] = 0;
            }
        }
    }
    std::vector<mesh::Quad> out;
    render::mesh_fluids(v.data(), looks, glass.data(), &out);
    VF_CHECK(t, out.size() == 1);
    VF_CHECK(t, !out.empty() && out[0].b >> 16 == 0xEEEE &&
                    out[0].a == mesh::make_quad(0, 9, 0, 32, 32, mesh::kPosY, 0).a);
    VF_CHECK(t, v[mesh::padded_index(5, 9, 5)] == 0 && v[mesh::padded_index(0, 10, 0)] == 0);

    std::fill(v.begin(), v.end(), u16{0});
    v[mesh::padded_index(5, 5, 5)] = water;
    v[mesh::padded_index(6, 5, 5)] = static_cast<u16>(w.state("nature:water[level=7]"));
    out.clear();
    render::mesh_fluids(v.data(), looks, glass.data(), &out);
    VF_CHECK(t, out.size() == 10); // no face between the two
    u32 left = 0, right = 0;
    for (const mesh::Quad& q : out) {
        if ((q.a >> 25 & 7) == mesh::kPosY) {
            ((q.a & 31) == 4 ? left : right) = q.b >> 16;
        }
    }
    VF_CHECK(t, (left >> 4 & 15) == (right & 15) && (left >> 12 & 15) == (right >> 8 & 15));
}

} // namespace

void run_fluid_tests(Runner& t) {
    run_spreading(t);
    run_sources(t);
    run_edges(t);
    run_threads(t);
    run_surface(t);
}

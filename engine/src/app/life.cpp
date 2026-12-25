#include "app/life.h"

#include "app/engine.h"
#include "core/log.h"
#include "core/profiler.h"

#include <algorithm>
#include <format>

namespace vf {
namespace {

// Air and what a plant may push aside: grass, flowers.
bool open(const world::VoxelRegistry& registry, u32 state) {
    const world::VoxelType& t = registry.type_of(static_cast<world::VoxelState>(state));
    return state == world::kAir ||
           ((t.flags & (world::kVoxelSolid | world::kVoxelFluid | world::kVoxelClimbable)) == 0 &&
            t.hardness <= 0.2f);
}

// Builds a structure in place of the block that grew. No room for its middle: nothing happens.
bool build(VfEngine& e, const sim::Life::Growth& g, world::EditBuffer* out) {
    const world::VoxelRegistry& registry = e.voxels.registry;
    u32 now = 0;
    if (!e.voxels.world.get(g.pos, world::kBlocks, &now) || now != g.was) {
        return false; // something else came first in this tick
    }
    const std::vector<worldgen::Structure>& variants = *e.voxels.living.structures[g.what];
    const worldgen::Structure& s = variants[g.luck % variants.size()];
    std::vector<world::VoxelEdit> edits;
    const auto place = [&](const std::vector<worldgen::Structure::Run>& runs, bool soft) {
        for (const worldgen::Structure::Run& r : runs) {
            for (i32 i = 0; i < r.length; ++i) {
                const IVec3 at{r.x + i, r.y, r.z};
                const IVec3 p = g.pos + at;
                u32 there = 0;
                const bool loaded = e.voxels.world.get(p, world::kBlocks, &there);
                if (loaded && (at == IVec3{} || (soft ? there == world::kAir : open(registry, there)))) {
                    edits.push_back({p, world::kBlocks, u32{r.state}});
                } else if (!soft && at.x == 0 && at.z == 0 && at.y > 0) {
                    return false;
                }
            }
        }
        return true;
    };
    // Leaves first: where a trunk goes as well, the last edit wins.
    if (!place(s.soft, true) || !place(s.blocks, false)) {
        return false;
    }
    if (std::ranges::none_of(edits, [&](const world::VoxelEdit& x) { return x.pos == g.pos; })) {
        edits.push_back({g.pos, world::kBlocks, u32{world::kAir}});
    }
    out->add(edits.data(), static_cast<u32>(edits.size()));
    return true;
}

HurryResult apply(VfEngine& e) {
    LifeRuntime& l = e.voxels.living;
    HurryResult done;
    if (!l.edits.empty()) {
        const world::EditBuffer* list[] = {&l.edits};
        done.changed = apply_voxel_edits(e, list).changed;
    }
    for (const sim::Life::Growth& g : l.grown) { // one after the other: two trees may want the same place
        l.edits.clear();
        if (build(e, g, &l.edits)) {
            const world::EditBuffer* list[] = {&l.edits};
            done.changed += apply_voxel_edits(e, list).changed;
            ++done.grown;
        } else {
            ++l.no_room;
        }
    }
    l.grown_total += done.grown;
    return done;
}

} // namespace

bool load_life(const world::VoxelRegistry& registry, u32 tick_rate, const worldgen::StructureSet& all,
               sim::Life* life, std::vector<const std::vector<worldgen::Structure>*>* grown,
               std::vector<std::string>* errors) {
    if (!life->load(registry, tick_rate, errors)) {
        return false;
    }
    grown->clear();
    for (const std::string& name : life->structures()) {
        const auto it = all.find(name);
        if (it == all.end()) {
            errors->push_back(
                std::format("'changes': unknown structure '{}' (<pack>/structures/*.toml)", name));
            continue;
        }
        grown->push_back(&it->second);
    }
    return grown->size() == life->structures().size();
}

bool chunks_changed(VfEngine& e) {
    VoxelRuntime& v = e.voxels;
    LifeRuntime& l = v.living;
    std::vector<u64>& arrivals = e.entities.arrivals;
    const bool all = v.world.take_arrivals(&arrivals);
    const bool all_left = v.world.take_departures(&l.departures);
    e.events.begin_merge(e.tick);
    EventChannel* loaded = e.events.get(l.loaded);
    EventChannel* unloaded = e.events.get(l.unloaded);
    for (const u64 key : l.departures) {
        const IVec3 c = voxel::brick_from_key(key);
        if (v.world.find_chunk(c).valid()) {
            continue; // back already
        }
        world::Chunk* parked = v.world.find_any(c);
        if (parked && !l.life.tracks(key)) { // the others know the tick of their last beat
            parked->set_lived(e.tick);
        }
        if (unloaded) {
            const VfChunkEvent ev{{c.x, c.y, c.z}, parked ? 0u : 1u, 0};
            (void)e.events.append(*unloaded, &ev, 1);
        }
    }
    for (const u64 key : arrivals) {
        const IVec3 at = voxel::brick_from_key(key);
        const world::Chunk* c = v.world.resolve(v.world.find_chunk(at));
        if (!c) {
            continue;
        }
        if (loaded) {
            const u64 since = c->lived();
            const VfChunkEvent ev{{at.x, at.y, at.z},
                                  c->modified() ? 0u : 1u,
                                  since != 0 && since < e.tick ? e.tick - since : 0};
            (void)e.events.append(*loaded, &ev, 1);
        }
        l.life.arrive(v.world, key, e.tick);
    }
    e.events.end_merge();
    if (all) {
        l.life.look_at_all(v.world, e.tick);
    }
    if (all || all_left) {
        VF_WARN("world", "too many chunks came or went at once: not every one has its event");
    }
    return all;
}

void run_life(VfEngine& e) {
    LifeRuntime& l = e.voxels.living;
    if (!l.life.any()) {
        return;
    }
    VF_PROFILE_SCOPE("life");
    l.edits.clear();
    l.grown.clear();
    l.life.step(e.voxels.world, e.voxels.light, e.world_seed, e.tick, &e.jobs, &l.edits, &l.grown,
                weather_of(e) && weather_of(e)->rain > kRains);
    (void)apply(e);
}

HurryResult hurry_life(VfEngine& e, const IBox& box, f64 seconds) {
    LifeRuntime& l = e.voxels.living;
    l.edits.clear();
    l.grown.clear();
    const f64 beats = seconds * e.args.tick_rate / sim::Life::kBeat;
    l.life.hurry(e.voxels.world, e.voxels.light, e.world_seed, e.tick, box,
                 std::max<i64>(1, static_cast<i64>(beats)), &e.jobs, &l.edits, &l.grown);
    return apply(e);
}

} // namespace vf

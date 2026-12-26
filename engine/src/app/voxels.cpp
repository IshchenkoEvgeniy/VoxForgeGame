#include "app/voxels.h"

#include "app/content_reload.h"
#include "app/engine.h"
#include "core/assert.h"
#include "core/log.h"
#include "core/profiler.h"
#include "platform/platform.h"
#include "voxel/volume.h"

#include <algorithm>
#include <format>

namespace vf {

bool load_voxel_content(VfEngine& e, std::span<const std::string> packs) {
    VoxelContent c;
    std::vector<std::string> errors;
    if (!read_packs(packs, &c.packs, &errors) ||
        !build_content(e.args.tick_rate, &e.jobs, nullptr, {}, true, &c, &errors)) {
        for (const std::string& error : errors) {
            VF_ERROR("content", "{}", error);
        }
        return false;
    }
    VoxelRuntime& v = e.voxels;
    v.registry = std::move(c.registry);
    v.terrains = std::move(c.terrains);
    v.blocks = std::move(c.blocks);
    v.light = std::move(c.light);
    v.living.life = std::move(c.life);
    v.living.all_structures = std::move(c.structures);
    v.blueprints = std::move(c.blueprints);
    v.turns = std::move(c.turns);
    v.living.structures = std::move(c.grown);
    v.fluids.load(v.registry);
    e.entities.models.exchange(c.models);
    for (const std::string& w : v.blocks.warnings()) {
        VF_WARN("content", "{}", w);
    }
    if (!packs.empty()) {
        VF_INFO("content", "{} content pack(s): {} voxel types, {} states, {} terrains, {} entity models",
                packs.size(), v.registry.types().size(), v.registry.state_count(), v.terrains.size(),
                e.entities.models.all().size());
    }
    std::vector<std::string> dirs; // the other kinds of content are read in this order too
    for (const world::ContentPack& p : c.packs) {
        dirs.push_back(p.dir);
    }
    e.packs.packs = std::move(c.packs);
    e.args.content = std::move(dirs);
    return true;
}

const worldgen::Terrain* VoxelRuntime::find_terrain(std::string_view name) const {
    const auto it = std::find_if(terrains.begin(), terrains.end(),
                                 [&](const worldgen::Terrain& t) { return t.name == name; });
    return it == terrains.end() ? nullptr : &*it;
}

const world::Blueprint* VoxelRuntime::find_blueprint(std::string_view name) const {
    for (const world::BlueprintSet* set : {&blueprints, &own_blueprints}) {
        if (const auto it = set->find(name); it != set->end()) {
            return it->second.get();
        }
    }
    return nullptr;
}

void move_followers(VfEngine& e) {
    std::erase_if(e.voxels.followers, [&](const VoxelRuntime::Follower& f) {
        worldgen::Interest s;
        for (const worldgen::Interest& i : e.voxels.streamer.sources()) {
            if (i.name == f.source) {
                s = i;
            }
        }
        const auto* at = e.world.alive(f.entity) ? static_cast<const VfTransform*>(e.world.get(
                                                       f.entity, *e.world.component(e.entities.transform)))
                                                 : nullptr;
        if (s.name.empty() || !at) {
            (void)e.voxels.streamer.remove_source(f.source);
            return true;
        }
        const f64 p[3] = {at->pos.x, at->pos.y, at->pos.z};
        constexpr f64 kLimit = static_cast<f64>(voxel::kCoordLimit - 1);
        if (std::any_of(p, p + 3, [](f64 v) { return !(std::abs(v) < kLimit); })) {
            return false; // nothing to load there
        }
        s.pos = {static_cast<i32>(std::floor(p[0])), static_cast<i32>(std::floor(p[1])),
                 static_cast<i32>(std::floor(p[2]))};
        std::string error;
        (void)e.voxels.streamer.set_source(s, &error); // the shape stays: cannot fail
        return false;
    });
}

void loaded_reach(const VfEngine& e, VfEntity followed, f32 reach[2]) {
    for (const VoxelRuntime::Follower& f : e.voxels.followers) {
        if (f.entity != followed || !e.voxels.streamer.terrain()) {
            continue;
        }
        for (const worldgen::Interest& i : e.voxels.streamer.sources()) {
            if (i.name == f.source) { // the entity may stand at the edge of its chunk
                reach[0] = std::max(8.0f, (static_cast<f32>(i.radius) - 1.5f) * 32.0f);
                reach[1] = std::max(8.0f, static_cast<f32>(i.height) * 32.0f);
            }
        }
    }
}

namespace {

// What still refers to the entities and the time of the old world.
void begin_at(VfEngine& e, u64 tick) {
    e.events.drop_all();
    forget_sounds(e);
    forget_particles(e);
    forget_weather(e);
    e.walk = {}; // ids mean other entities now
    e.tick = tick + (e.tick_open ? 1 : 0);
    e.voxels.next_warning_tick = 0;
    log::set_tick(e.tick);
    update_time_resource(e);
}

} // namespace

void clear_world(VfEngine& e, u64 seed, std::span<const std::string_view> keep) {
    poll_world_save(e, true);
    clear_state(e, keep);
    e.world_seed = seed;
    begin_at(e, 0);
}

void create_world(VfEngine& e, const worldgen::Terrain* terrain, u64 seed) {
    poll_world_save(e, true);
    VoxelRuntime& v = e.voxels;
    v.streamer.set_generator(terrain, seed, e.jobs);
    v.world.clear();
    e.entities.sleep.clear(); // they belong to the old world
    v.living.life.clear();
    v.fluids.clear();
    for (world::ChangeLog& log : v.logs) {
        log.clear();
    }
    v.save.dir.clear(); // a new world must not continue the save of the old one
    v.save.name.clear();
    v.save.generation = 0;
    save_opened(e, {});
}

world::EditStats apply_voxel_edits(VfEngine& e, std::span<const world::EditBuffer* const> buffers) {
    VoxelRuntime& v = e.voxels;
    world::EditApplier::LogTarget targets[world::EditApplier::kMaxLogs];
    usize count = 0;
    for (VfPhaseId phase = VF_PHASE_BEGIN_TICK; phase <= VF_PHASE_END_TICK; ++phase) {
        const u64 channels = e.systems.voxel_channels(phase);
        if (channels != 0) {
            targets[count++] = {&v.logs[phase], channels};
        } else {
            v.logs[phase].clear(); // the subscribers are gone (hot reload)
        }
    }
    const bool rules = v.blocks.has_rules();
    if (rules) {
        static_assert(VF_PHASE_END_TICK + 2 <= world::EditApplier::kMaxLogs);
        targets[count++] = {&v.rule_log, u64{1} << world::kBlocks};
    }
    if (v.fluids.any()) {
        targets[count++] = {&v.fluid_log, u64{1} << world::kBlocks};
    }
    if (v.living.life.any()) {
        static_assert(VF_PHASE_END_TICK + 4 <= world::EditApplier::kMaxLogs);
        targets[count++] = {&v.living.log, u64{1} << world::kBlocks};
    }
    world::EditStats stats = v.applier.apply(v.world, buffers, {targets, count}, &e.jobs);
    for (u32 round = 0; rules && round < blocks::kMaxRuleRounds; ++round) {
        v.rule_edits.clear();
        v.blocks.settle(v.world, v.rule_log, &v.rule_edits);
        v.rule_log.clear();
        if (v.rule_edits.empty()) {
            break;
        }
        const world::EditBuffer* list[] = {&v.rule_edits};
        stats.settled += v.applier.apply(v.world, list, {targets, count}, &e.jobs).changed;
    }
    v.rule_log.clear();
    if (v.fluids.any()) {
        v.fluids.wake(v.world, v.fluid_log, e.tick);
        v.fluid_log.clear();
    }
    if (v.living.life.any()) {
        v.living.life.wake(v.world, v.living.log, e.tick);
        v.living.log.clear();
    }
    v.changed_total += stats.changed;
    v.not_loaded_total += stats.not_loaded;
    return stats;
}

void run_fluids(VfEngine& e) {
    VoxelRuntime& v = e.voxels;
    if (v.fluids.pending() == 0) {
        return;
    }
    VF_PROFILE_SCOPE("fluids");
    v.fluid_edits.clear();
    v.fluids.step(v.world, e.tick, &e.jobs, &v.fluid_edits);
    if (!v.fluid_edits.empty()) {
        const world::EditBuffer* list[] = {&v.fluid_edits};
        (void)apply_voxel_edits(e, list);
    }
}

namespace {

void finish_save(VfEngine& e, SaveJob& job) {
    WorldSaveState& s = e.voxels.save;
    s.has_last = true;
    s.last_ms = static_cast<f64>(job.finished_ns - job.started_ns) / 1e6;
    s.last_error = job.ok ? std::string() : job.error;
    if (!job.ok) {
        world::mark_unsaved(e.voxels.world, job.snapshot);
        return;
    }
    s.dir = job.request.dir;
    s.name = job.request.meta.name;
    s.generation = job.result.manifest.generation;
    s.last = std::move(job.result);
    s.last_counts = job.counts;
    save_written(e, s.dir, job.request.meta.tick);
    VF_INFO("world", "saved {} chunks in {} regions and {} entities to {} ({} bytes, {:.0f} ms)",
            s.last.chunks, s.last.regions, s.last_counts.entities, s.dir, s.last.bytes, s.last_ms);
}

void run_save(SaveJob& job, jobs::Pool* pool) {
    if (job.has_state) {
        job.request.state = entity::encode_state(job.state, *job.request.registry);
        job.state = {};
    }
    job.ok = world::write_save(job.request, job.snapshot, pool, &job.result, &job.error);
    job.finished_ns = platform::now_ns();
}

} // namespace

void poll_world_save(VfEngine& e, bool wait) {
    WorldSaveState& s = e.voxels.save;
    if (!s.job) {
        return;
    }
    if (wait) {
        e.jobs.wait(s.job->handle);
    } else if (!e.jobs.done(s.job->handle)) {
        return;
    }
    const std::unique_ptr<SaveJob> job = std::move(s.job);
    finish_save(e, *job);
    if (!job->ok) {
        VF_ERROR("world", "saving to {} failed: {}", job->request.dir, job->error);
    }
}

void set_autosave(VfEngine& e, u32 seconds, bool on_exit) {
    WorldSaveState& s = e.voxels.save;
    s.autosave_seconds = seconds;
    s.autosave_ticks = u64{seconds} * e.args.tick_rate;
    s.autosave_due = e.ticks_run + s.autosave_ticks;
    s.autosave_on_exit = on_exit;
}

void autosave_world(VfEngine& e) {
    WorldSaveState& s = e.voxels.save;
    if (s.autosave_ticks == 0 || e.ticks_run < s.autosave_due || s.dir.empty() || e.replay.on()) {
        return;
    }
    poll_world_save(e, false);
    if (s.job) {
        return; // the last one is still being written: the next tick looks again
    }
    std::string error;
    if (start_world_save(e, "", false, true, &error) != VF_OK) {
        VF_ERROR("world", "autosave: {}", error);
    }
    s.autosave_due = e.ticks_run + s.autosave_ticks;
}

void save_world_on_exit(VfEngine& e) {
    WorldSaveState& s = e.voxels.save;
    if (!s.autosave_on_exit || s.dir.empty() || e.replay.on()) {
        return;
    }
    std::string error;
    if (start_world_save(e, "", false, false, &error) != VF_OK) {
        VF_ERROR("world", "saving at the end: {}", error);
    }
}

VfResult start_world_save(VfEngine& e, std::string_view dir, bool overwrite, bool background,
                          std::string* error) {
    WorldSaveState& s = e.voxels.save;
    if (e.replay.on()) {
        *error = "a replay writes no saves";
        return VF_ERR_WRONG_PHASE;
    }
    poll_world_save(e, !background);
    if (s.job) {
        *error = "a save is already running (world.save_status)";
        return VF_ERR_WRONG_PHASE;
    }
    if (dir.empty() && s.dir.empty()) {
        *error = "the world has no save yet: give 'path', a folder like \"saves/my_world\"";
        return VF_ERR_INVALID_ARG;
    }
    auto job = std::make_unique<SaveJob>();
    job->request.dir = dir.empty() ? s.dir : platform::path_absolute(dir);
    while (job->request.dir.size() > 3 &&
           (job->request.dir.back() == '\\' || job->request.dir.back() == '/')) {
        job->request.dir.pop_back();
    }
    const bool same = job->request.dir == s.dir && !overwrite;
    const std::string& path = job->request.dir;
    job->request.meta.name = path.substr(path.find_last_of("/\\") + 1);
    job->request.meta.seed = e.world_seed;
    job->request.meta.tick = e.tick_open ? e.tick - 1 : e.tick; // the last one that is complete
    if (const worldgen::Terrain* t = e.voxels.streamer.terrain()) {
        job->request.meta.generator = {t->name, e.voxels.streamer.seed(), t->fingerprint};
    }
    for (const world::ContentPack& p : e.packs.packs) {
        job->request.meta.packs.push_back({p.name, p.version});
    }
    job->request.base_generation = same ? s.generation : 0;
    job->request.overwrite = overwrite;
    job->request.registry = &e.voxels.registry;
    if (!same && !overwrite && platform::file_exists(path + "/" + std::string(world::kSaveManifest))) {
        *error = path + " already holds a save: choose another path or use overwrite: true";
        return VF_ERR_ALREADY_EXISTS;
    }
    job->started_ns = platform::now_ns();
    save_begins(e, path);
    job->snapshot = world::take_snapshot(e.voxels.world, !same);
    if (e.entities.transform != 0) {
        job->state = capture_state(e, &job->counts);
        job->has_state = true;
    }
    if (background) {
        s.job = std::move(job);
        s.job->handle = e.jobs.spawn(
            VF_PRIORITY_LOW, [](void* user) { run_save(*static_cast<SaveJob*>(user), nullptr); },
            s.job.get());
        return VF_OK;
    }
    run_save(*job, &e.jobs);
    finish_save(e, *job);
    if (!job->ok) {
        *error = job->error;
        return VF_ERR_UNKNOWN;
    }
    return VF_OK;
}

VfResult load_world(VfEngine& e, std::string_view dir, bool allow_missing, LoadReport* report,
                    std::string* error) {
    poll_world_save(e, true);
    VoxelRuntime& v = e.voxels;
    std::string path = platform::path_absolute(dir);
    while (path.size() > 3 && (path.back() == '\\' || path.back() == '/')) {
        path.pop_back();
    }
    if (!platform::file_exists(path + "/" + std::string(world::kSaveManifest))) {
        *error = std::format("no save in {} ({} not found)", path, world::kSaveManifest);
        return VF_ERR_NOT_FOUND;
    }
    world::LoadedWorld loaded;
    entity::WorldState state;
    std::vector<std::string> lost, unknown; // voxel states; components and resources
    const auto read = [&] {
        loaded = {};
        state = {};
        lost.clear();
        const world::DecodeContext ctx{&v.registry, &v.channels, true}; // refused below
        if (!world::read_save(path, ctx, v.world.height(), &e.jobs, &loaded, error)) {
            return false;
        }
        if (!loaded.state.empty() && !entity::decode_state(loaded.state, v.registry, &state, &lost, error)) {
            *error = std::format("{}: state.{}.vfs: {}", path, loaded.manifest.state, *error);
            return false;
        }
        std::erase_if(loaded.missing, [&](const std::string& name) {
            return std::ranges::find(loaded.lost, name) != loaded.lost.end();
        });
        lost.insert(lost.end(), loaded.lost.begin(), loaded.lost.end());
        std::ranges::sort(lost);
        lost.erase(std::unique(lost.begin(), lost.end()), lost.end());
        return true;
    };
    if (!read()) {
        return VF_ERR_UNKNOWN;
    }
    const auto listed = [](const std::vector<std::string>& all) {
        std::string names;
        for (usize i = 0; i < all.size() && i < 8; ++i) {
            names += (i ? ", " : "") + all[i];
        }
        return names + (all.size() > 8 ? ", ..." : "");
    };
    if (!loaded.missing.empty() && !allow_missing) {
        *error = std::format("the save uses {} channel(s) that are not loaded: {}. Start the engine with its "
                             "game, or use allow_missing: true to drop them",
                             loaded.missing.size(), listed(loaded.missing));
        return VF_ERR_NOT_FOUND;
    }
    const world::SavedGenerator& g = loaded.manifest.generator;
    const worldgen::Terrain* terrain = v.find_terrain(g.terrain);
    if (!g.terrain.empty() && (!terrain || terrain->fingerprint != g.fingerprint)) {
        const char* why = terrain ? "has changed since the save" : "is not loaded";
        if (!allow_missing) {
            *error =
                std::format("the terrain '{}' of the save {}: new chunks would not fit to the saved ones. "
                            "Start the engine with the content pack of the save, or use allow_missing: "
                            "true to go on with {}",
                            g.terrain, why, terrain ? "the changed terrain" : "no terrain");
            return VF_ERR_NOT_FOUND;
        }
        loaded.missing.push_back(std::format("terrain {} ({})", g.terrain, why));
    }
    report->has_state = !loaded.state.empty();
    if (report->has_state) {
        check_state(e, state, &unknown);
        if (!unknown.empty() && !allow_missing) {
            *error = std::format("entities and resources of the save use {} name(s) that are not loaded: {}. "
                                 "Start the engine with their game and content pack, or use allow_missing: "
                                 "true to drop them",
                                 unknown.size(), listed(unknown));
            return VF_ERR_NOT_FOUND;
        }
    }
    // Voxels of types that are gone keep their names, so the next save has them again (ADR-091).
    const std::vector<std::string> placeholders = lost;
    std::vector<std::string> gone = std::move(loaded.missing); // the second reading lists the channels again
    if (!lost.empty()) {
        if (!keep_lost_states(e, lost, error) || !read()) {
            return VF_ERR_UNKNOWN;
        }
        terrain = v.find_terrain(g.terrain); // the content was built anew
    }
    loaded.missing = std::move(gone);
    loaded.missing.insert(loaded.missing.end(), unknown.begin(), unknown.end());
    for (const world::SavedPack& p : loaded.manifest.packs) {
        const auto now = std::ranges::find(e.packs.packs, p.name, &world::ContentPack::name);
        if (now == e.packs.packs.end()) {
            VF_WARN("world", "the save was played with the content pack '{}', which is not loaded", p.name);
        } else if (now->version != p.version) {
            VF_WARN("world", "the content pack '{}' was {} when the world was saved, now it is {}", p.name,
                    p.version, now->version);
        }
    }
    // Nothing has changed until here, and nothing fails from here on.
    v.streamer.set_generator(terrain, g.seed, e.jobs);
    v.world.clear();
    e.entities.sleep.clear();
    for (world::ChangeLog& log : v.logs) {
        log.clear(); // changes of the old world
    }
    for (std::unique_ptr<world::Chunk>& c : loaded.chunks) {
        VF_VERIFY(v.world.insert_chunk(std::move(c)), "read_save checked the chunk coordinates");
    }
    if (report->has_state) {
        report->counts = apply_state(e, std::move(state), path == v.save.dir);
        e.world_seed = loaded.manifest.seed;
        begin_at(e, loaded.manifest.tick);
    }
    v.living.life.clear(); // the chunks arrive with the next tick
    v.fluids.clear();      // what was still flowing goes on
    v.fluids.wake_all(v.world, e.tick);
    v.save.dir = path;
    v.save.name = loaded.manifest.name;
    v.save.generation = loaded.manifest.generation;
    save_opened(e, path);
    VF_INFO("world", "loaded {} chunks and {} entities from {}", v.world.chunk_count(),
            report->counts.entities, path);
    for (const std::string& name : loaded.missing) {
        VF_WARN("world", "{} is missing or different", name);
    }
    for (const std::string& name : placeholders) {
        VF_WARN("world", "voxel state {} is not in the content: a placeholder keeps its name", name);
    }
    report->lost = placeholders;
    report->missing = std::move(loaded.missing);
    report->manifest = std::move(loaded.manifest);
    return VF_OK;
}

bool voxel_box(const VfIBox& in, i64 max_volume, IBox* out, std::string* error) {
    const i64 lo[3] = {in.min.x, in.min.y, in.min.z}, hi[3] = {in.max.x, in.max.y, in.max.z};
    f64 volume = 1;
    bool empty = false;
    for (int a = 0; a < 3; ++a) {
        if (lo[a] < -voxel::kCoordLimit || hi[a] > voxel::kCoordLimit) {
            *error =
                std::format("box coordinates must lie in {}..{}", -voxel::kCoordLimit, voxel::kCoordLimit);
            return false;
        }
        empty = empty || hi[a] <= lo[a];
        volume *= static_cast<f64>(hi[a] - lo[a]);
    }
    if (empty) {
        *out = IBox::none();
        return true;
    }
    if (volume > static_cast<f64>(max_volume)) {
        *error = std::format("the box has {:.0f} voxels, the limit is {}: split it", volume, max_volume);
        return false;
    }
    *out = {{in.min.x, in.min.y, in.min.z}, {in.max.x - 1, in.max.y - 1, in.max.z - 1}};
    return true;
}

bool check_voxel_value(const VoxelRuntime& v, world::ChannelId channel, u32 value, std::string* error) {
    if (channel == world::kBlocks) {
        if (!v.registry.is_state(value)) {
            *error = std::format("{} is not a voxel state (there are {})", value, v.registry.state_count());
            return false;
        }
        return true;
    }
    const world::ChannelDesc& c = v.channels[channel];
    if (value > c.max_value()) {
        *error = std::format("value {} does not fit into channel '{}' ({} bits)", value, c.name, c.bits);
        return false;
    }
    return true;
}

} // namespace vf

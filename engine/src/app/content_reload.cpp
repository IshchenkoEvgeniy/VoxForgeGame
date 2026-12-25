// Content packs while the engine runs (app/content_reload.h).
#include "app/content_reload.h"

#include "app/engine.h"
#include "blocks/block_voxels.h"
#include "command/commands.h"
#include "core/log.h"
#include "core/profiler.h"
#include "platform/platform.h"
#include "voxel/volume.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <initializer_list>
#include <iterator>
#include <map>
#include <set>

namespace vf {
namespace {

constexpr u64 kLookEveryNs = 250'000'000; // at the files of the packs
constexpr const char* kFolders[] = {
    "",          "voxels",    "models",   "worldgen", "structures", "resources", "textures",   "sounds",
    "particles", "creatures", "entities", "ui",       "ui/images",  "ui/fonts",  "blueprints", "weather"};

// What the loaders outside of VoxelContent replace, to put it back if a later one fails.
struct Kept {
    decltype(SoundRuntime::defs) sounds;
    decltype(ParticleRuntime::defs) particles;
    decltype(WeatherRuntime::defs) weather;
    decltype(CreatureRuntime::kinds) creatures;
    std::deque<ContentTable> tables;
    struct Value {
        ResourceEntry* resource;
        std::vector<u8> bytes;
        std::unordered_set<std::string> configured;
    };
    std::vector<Value> resources;
};

Kept keep(VfEngine& e) {
    Kept k{e.sounds.defs, e.particles.defs, e.weather.defs, e.creatures.kinds, e.content.all(), {}};
    for (ResourceEntry* r : e.resources.all()) {
        const u8* bytes = static_cast<const u8*>(r->data);
        k.resources.push_back({r, std::vector<u8>(bytes, bytes + r->type.size), r->configured});
    }
    return k;
}

void put_back(VfEngine& e, Kept&& k) {
    e.sounds.defs = std::move(k.sounds);
    stop_sounds(e);
    e.particles.defs = std::move(k.particles);
    e.weather.defs = std::move(k.weather);
    e.creatures.kinds = std::move(k.creatures);
    e.creatures.by_id.clear();
    for (const auto& [name, kind] : e.creatures.kinds) {
        e.creatures.by_id[kind.id] = &kind;
    }
    e.content.all() = std::move(k.tables);
    for (Kept::Value& v : k.resources) {
        std::memcpy(v.resource->data, v.bytes.data(), v.bytes.size());
        v.resource->configured = std::move(v.configured);
    }
}

// Changes places with what is in use. The rules of the living blocks forget which chunks they follow.
void exchange(VfEngine& e, VoxelContent& c, bool models) {
    VoxelRuntime& v = e.voxels;
    std::swap(v.registry, c.registry);
    std::swap(v.terrains, c.terrains);
    std::swap(v.blocks, c.blocks);
    std::swap(v.light, c.light);
    std::swap(v.living.life, c.life);
    std::swap(v.living.all_structures, c.structures);
    std::swap(v.blueprints, c.blueprints);
    std::swap(v.turns, c.turns);
    std::swap(v.living.structures, c.grown);
    if (models) {
        e.entities.models.exchange(c.models);
    }
}

// Every voxel state that something remembers, for types whose states got other numbers.
void renumber(VfEngine& e, std::span<const world::VoxelRegistry::Moved> moved) {
    std::vector<u32> to(e.voxels.registry.state_count());
    for (u32 i = 0; i < to.size(); ++i) {
        to[i] = i;
    }
    for (const auto& m : moved) {
        to[m.from] = m.to;
    }
    for (auto& [name, b] : e.voxels.own_blueprints) { // those of the packs were read anew
        auto now = std::make_shared<world::Blueprint>(*b);
        for (u32& c : now->cells) {
            c = c < to.size() ? to[c] : c;
        }
        b = std::move(now);
    }
    std::vector<u16> states(voxel::kBrickVolume);
    std::vector<u32> values(voxel::kBrickVolume);
    e.voxels.world.for_all([&](world::Chunk& c) {
        const auto data = c.share(world::kBlocks);
        if (!data) {
            return;
        }
        bool any = false;
        data->brick()->decode(states.data());
        for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
            values[i] = to[states[i]];
            any = any || values[i] != states[i];
        }
        if (any) {
            c.assign(e.voxels.channels, world::kBlocks, values.data());
        }
    });
    for (world::ChangeLog& log : e.voxels.logs) {
        log.clear(); // it holds the old numbers
    }
    const auto has_states = [](const reflect::TypeInfo& t) {
        return std::ranges::any_of(t.fields, [](const auto& f) { return f.type == VF_FIELD_VOXEL_STATE; });
    };
    const auto fix = [&](const reflect::TypeInfo& t, void* value) {
        for (const reflect::FieldInfo& f : t.fields) {
            for (u32 i = 0; f.type == VF_FIELD_VOXEL_STATE && i < f.array_len; ++i) {
                u8* at = static_cast<u8*>(value) + f.offset + usize{i} * sizeof(u32);
                u32 state;
                std::memcpy(&state, at, sizeof(state));
                if (state < to.size()) {
                    std::memcpy(at, &to[state], sizeof(state));
                }
            }
        }
    };
    for (const ecs::ComponentEntry* c : e.world.components()) {
        if (c->tag || !has_states(c->type)) {
            continue;
        }
        e.world.each_table(&c, 1, nullptr, 0, [&](const VfEntity*, u32 count, void* const* columns) {
            for (u32 i = 0; i < count; ++i) {
                fix(c->type, static_cast<u8*>(columns[0]) + usize{i} * c->type.size);
            }
        });
    }
    for (ResourceEntry* r : e.resources.all()) {
        fix(r->type, r->data);
    }
    for (EventChannel* ch : e.events.all()) {
        for (u32 i = 0; has_states(ch->type) && i < ch->count; ++i) {
            fix(ch->type, ch->data.data() + usize{i} * ch->type.size);
        }
    }
    entity::SleepStore& sleep = e.entities.sleep;
    entity::StoredTypes types = sleep.types();
    if (std::ranges::any_of(types, [&](const auto& t) { return has_states(*t); })) {
        std::vector<std::pair<u64, entity::StoredChunk>> all = sleep.all();
        for (auto& [key, list] : all) {
            list = std::make_shared<std::vector<entity::StoredEntity>>(*list);
            for (entity::StoredEntity& s : *list) {
                for (const entity::StoredEntity::Value& v : s.values) {
                    if (types[v.type]->size != 0) {
                        fix(*types[v.type], s.bytes.data() + v.offset);
                    }
                }
            }
        }
        sleep.assign(std::move(types), std::move(all));
    }
}

// The new content is in its place: what was made from the old one starts again.
void settle_in(VfEngine& e, const VoxelContent& now) {
    VoxelRuntime& v = e.voxels;
    if (!now.moved.empty()) {
        renumber(e, now.moved);
    }
    v.fluids.load(v.registry);
    v.fluids.wake_all(v.world, e.tick);
    v.living.life.clear();
    v.living.life.look_at_all(v.world, e.tick);
    ++e.packs.epoch;
}

void quiet(VfEngine& e) { // background jobs read the content
    poll_world_save(e, true);
    e.jobs.wait_idle();
}

void look_at_files(void* user) {
    auto& t = *static_cast<FileTimes*>(user);
    for (const std::string& folder : t.folders) {
        for (const std::string& name : platform::dir_list(folder)) {
            std::string path = folder + "/" + name;
            u64 time = 0;
            if (platform::file_write_time(path, &time)) {
                t.files.emplace_back(std::move(path), time);
            }
        }
    }
    std::ranges::sort(t.files);
    t.done.store(true, std::memory_order_release);
}

void prepare(void* user) {
    auto& p = *static_cast<PreparedContent*>(user);
    if (read_packs(p.dirs, &p.content.packs, &p.errors)) {
        (void)build_content(p.tick_rate, nullptr, p.before, {}, true, &p.content, &p.errors);
    }
    p.done.store(true, std::memory_order_release);
}

// Numbers, sounds and the like do not show in the screens of the game: these read resources all the time.
bool shows(const std::vector<std::pair<std::string, u64>>& before,
           const std::vector<std::pair<std::string, u64>>& now) {
    std::vector<std::pair<std::string, u64>> changed;
    std::ranges::set_symmetric_difference(before, now, std::back_inserter(changed));
    return std::ranges::any_of(changed, [](const auto& f) {
        return std::ranges::none_of(
            std::initializer_list<std::string_view>{"/resources/", "/sounds/", "/particles/", "/creatures/",
                                                    "/worldgen/", "/structures/", "/blueprints/",
                                                    "/weather/"},
            [&](std::string_view folder) { return f.first.find(folder) != std::string::npos; });
    });
}

} // namespace

bool read_packs(std::span<const std::string> dirs, std::vector<world::ContentPack>* out,
                std::vector<std::string>* errors) {
    const usize before = errors->size();
    out->assign(dirs.size(), {});
    for (usize i = 0; i < dirs.size(); ++i) {
        std::string error;
        if (!world::read_content_pack(dirs[i], &(*out)[i], &error)) {
            errors->push_back(error);
        }
    }
    return errors->size() == before && world::order_content_packs(out, errors);
}

bool build_content(u32 tick_rate, jobs::Pool* pool, const world::VoxelRegistry* before,
                   std::vector<world::VoxelType> lost, bool models, VoxelContent* out,
                   std::vector<std::string>* errors) {
    VoxelContent& c = *out;
    if (!world::load_voxel_types(c.packs, &c.registry, errors, before, std::move(lost), &c.moved) ||
        !world::load_blueprints(c.packs, c.registry, &c.blueprints, errors) ||
        !worldgen::load_terrains(c.packs, c.registry, &c.terrains, errors, &c.structures, &c.blueprints) ||
        !c.blocks.load(c.packs, c.registry, errors) ||
        !load_life(c.registry, tick_rate, c.structures, &c.life, &c.grown, errors) ||
        (models && !c.models.load(c.packs, pool, errors))) {
        return false;
    }
    c.light = world::light_traits(c.registry);
    c.turns = world::StateTurns(c.registry);
    // Every block is also a model: on the ground, in a hand, as an icon.
    std::map<std::string, model::Image> images;
    for (const world::VoxelType& t : c.registry.types()) {
        std::string error;
        if (models && t.default_state != 0 &&
            !c.models.add("block:" + t.name, blocks::block_voxels(t, c.blocks, &images), pool, &error)) {
            errors->push_back(error);
            return false;
        }
    }
    return true;
}

bool reload_content(VfEngine& e, bool check_only, ContentReport* report, std::vector<std::string>* errors) {
    VF_PROFILE_SCOPE("content reload");
    const u64 t0 = platform::now_ns();
    VoxelContent c;
    const std::unique_ptr<PreparedContent> ready = std::move(e.packs.preparing);
    if (ready && ready->done.load(std::memory_order_acquire) && ready->epoch == e.packs.epoch) {
        *errors = std::move(ready->errors);
        if (!errors->empty()) {
            return false;
        }
        c = std::move(ready->content);
    } else {
        if (ready) {
            e.jobs.wait_idle(); // it still writes there
        }
        if (!read_packs(e.args.content, &c.packs, errors) ||
            !build_content(e.args.tick_rate, &e.jobs, &e.voxels.registry, {}, true, &c, errors)) {
            return false;
        }
    }
    const worldgen::Terrain* used = e.voxels.streamer.terrain();
    const std::string land = used ? used->name : std::string();
    const u64 recipe = used ? used->fingerprint : 0;
    if (used && std::ranges::find(c.terrains, land, &worldgen::Terrain::name) == c.terrains.end()) {
        errors->push_back(std::format("the world grows from the terrain '{}', which is gone", land));
        return false;
    }
    quiet(e);
    Kept kept = keep(e);
    exchange(e, c, true);
    std::string error;
    const bool ok = load_sounds(e, &error) && load_weather(e, &error) && load_particles(e, &error) &&
                    load_creatures(e, &error) && load_content_tables(e, &error) &&
                    load_content_resources(e, &error, &report->resources);
    if (!ok || check_only) {
        exchange(e, c, true);
        put_back(e, std::move(kept));
        if (!ok) {
            errors->push_back(error);
        }
        return ok;
    }
    // `c` holds the old content from here on, except for what is not exchanged.
    for (const world::VoxelType& t : e.voxels.registry.types()) {
        const world::VoxelType* old = c.registry.find_type(t.name);
        if (t.lost && old) {
            report->lost.push_back(t.name);
        } else if (!t.lost && !old) {
            const auto& all = c.registry.types();
            const bool was = std::ranges::find(all, t.name, &world::VoxelType::name) != all.end();
            (was ? report->back : report->added).push_back(t.name);
        }
    }
    report->moved = static_cast<u32>(c.moved.size());
    settle_in(e, c);
    if (used) {
        const worldgen::Terrain* now = e.voxels.find_terrain(land);
        if (now->fingerprint != recipe) {
            VF_WARN("content", "the terrain '{}' has changed: new chunks may not fit to the old ones", land);
        }
        e.voxels.streamer.set_generator(now, e.voxels.streamer.seed(), e.jobs);
    }
    load_player_resources(e); // what the player chose stays
    for (const std::string& w : e.voxels.blocks.warnings()) {
        VF_WARN("content", "{}", w);
    }
    for (const std::string& name : report->lost) {
        VF_WARN("content", "voxel type {} is gone: what stands in the world stays as a placeholder", name);
    }
    if (!e.args.editor && (!ready || ready->screens) && !load_game_ui(e, &report->ui_error)) {
        VF_ERROR("ui", "{}", report->ui_error);
    }
    e.packs.packs = std::move(c.packs);
    ++e.packs.reloads;
    VF_INFO("content", "in use after {:.0f} ms: {} voxel types, {} new, {} gone",
            static_cast<f64>(platform::now_ns() - t0) / 1e6, e.voxels.registry.types().size(),
            report->added.size(), report->lost.size());
    return true;
}

bool keep_lost_states(VfEngine& e, std::span<const std::string> states, std::string* error) {
    std::vector<world::VoxelType> lost = world::lost_types(e.voxels.registry, states);
    if (lost.empty()) {
        return true;
    }
    VoxelContent c;
    c.packs = e.packs.packs;
    std::vector<std::string> errors;
    if (!build_content(e.args.tick_rate, &e.jobs, &e.voxels.registry, std::move(lost), false, &c, &errors)) {
        *error = errors.empty() ? "the content cannot be read again" : errors.front();
        return false;
    }
    quiet(e);
    const worldgen::Terrain* used = e.voxels.streamer.terrain();
    const std::string land = used ? used->name : std::string();
    exchange(e, c, false);
    settle_in(e, c);
    if (used) {
        e.voxels.streamer.set_generator(e.voxels.find_terrain(land), e.voxels.streamer.seed(), e.jobs);
    }
    return true;
}

void watch_content(VfEngine& e) {
    ContentRuntime& r = e.packs;
    if (!r.watch || e.in_command) {
        return;
    }
    if (r.preparing) {
        if (r.preparing->done.load(std::memory_order_acquire)) {
            JsonWriter out;
            std::string error;
            (void)execute_command(e, "engine", "content.reload", nullptr, out,
                                  &error); // it logs what is wrong
        }
        return;
    }
    if (!r.looking) {
        const u64 now = platform::now_ns();
        if (now < r.next_look_ns) {
            return;
        }
        r.next_look_ns = now + kLookEveryNs;
        r.looking = std::make_unique<FileTimes>();
        for (const std::string& dir : e.args.content) {
            for (const char* folder : kFolders) {
                r.looking->folders.push_back(*folder ? dir + "/" + folder : dir);
            }
            for (const ContentTable& t : e.content.all()) {
                r.looking->folders.push_back(dir + "/" + t.kind);
            }
        }
        r.job = e.jobs.spawn(VF_PRIORITY_LOW, look_at_files, r.looking.get());
        return;
    }
    if (!r.looking->done.load(std::memory_order_acquire)) {
        return;
    }
    e.jobs.wait(r.job);
    std::vector<std::pair<std::string, u64>> files = std::move(r.looking->files);
    r.looking.reset();
    if (!r.has_known) {
        r.has_known = true;
        r.known = std::move(files);
        return;
    }
    if (files == r.known) {
        r.changing.clear();
        return;
    }
    if (files != r.changing) { // an editor still writes: wait until two looks are the same
        r.changing = std::move(files);
        return;
    }
    const bool screens = shows(r.known, files);
    r.known = std::move(files);
    r.changing.clear();
    r.preparing = std::make_unique<PreparedContent>();
    r.preparing->dirs = e.args.content;
    r.preparing->before = &e.voxels.registry;
    r.preparing->tick_rate = e.args.tick_rate;
    r.preparing->epoch = r.epoch;
    r.preparing->screens = screens;
    (void)e.jobs.spawn(VF_PRIORITY_LOW, prepare, r.preparing.get());
}

} // namespace vf

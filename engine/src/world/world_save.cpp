#include "world/world_save.h"

#include "core/profiler.h"
#include "platform/platform.h"
#include "voxel/volume.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <map>
#include <set>
#include <toml++/toml.hpp>

namespace vf::world {
namespace {

constexpr usize kMaxManifestBytes = usize{256} << 20;
constexpr usize kMaxRegionBytes = usize{2} << 30;
constexpr usize kMaxListedNames = 8;

std::string region_name(IVec3 c, u32 generation) {
    return std::format("r.{}.{}.{}.{}.vfr", c.x, c.y, c.z, generation);
}

std::string state_name(u32 generation) {
    return std::format("state.{}.vfs", generation);
}

bool parse_state_name(std::string_view s, u32* generation) {
    if (s.ends_with(".tmp")) {
        s.remove_suffix(4);
    }
    if (!s.starts_with("state.") || !s.ends_with(".vfs")) {
        return false;
    }
    s = s.substr(6, s.size() - 10);
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), *generation);
    return ec == std::errc{} && end == s.data() + s.size() && *generation >= 1 && *generation <= INT32_MAX;
}

std::string regions_dir(std::string_view dir) {
    return std::string(dir) + "/regions";
}

// Exactly the names this module writes: nothing else in the folder is ever deleted.
bool parse_region_name(std::string_view s, u32* generation) {
    if (s.ends_with(".tmp")) {
        s.remove_suffix(4);
    }
    if (!s.starts_with("r.") || !s.ends_with(".vfr")) {
        return false;
    }
    s = s.substr(2, s.size() - 6);
    i64 v[4];
    for (int i = 0; i < 4; ++i) {
        const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v[i]);
        if (ec != std::errc{}) {
            return false;
        }
        s.remove_prefix(static_cast<usize>(end - s.data()));
        if (i < 3) {
            if (!s.starts_with('.')) {
                return false;
            }
            s.remove_prefix(1);
        }
    }
    if (!s.empty() || v[3] < 1 || v[3] > INT32_MAX) {
        return false;
    }
    *generation = static_cast<u32>(v[3]);
    return true;
}

std::string quote(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<u8>(c) < 0x20 || c == 0x7F) {
            out += std::format("\\u{:04x}", static_cast<u8>(c));
        } else {
            out += c;
        }
    }
    return out + "\"";
}

template <class F> void for_range(jobs::Pool* pool, usize count, F&& fn) {
    if (!pool) {
        for (usize i = 0; i < count; ++i) {
            fn(i);
        }
        return;
    }
    pool->parallel_for(
        static_cast<u32>(count), 1,
        [](u32 begin, u32 end, void* user) {
            for (u32 i = begin; i < end; ++i) {
                (*static_cast<std::remove_reference_t<F>*>(user))(i);
            }
        },
        &fn);
}

} // namespace

std::string manifest_to_toml(const SaveManifest& m) {
    // 64-bit seeds do not fit a TOML integer: text.
    std::string out = std::format("# VoxForge world save. Written by the engine: world.save, world.load.\n"
                                  "format = {}\nname = {}\nseed = \"{}\"\ntick = {}\ngeneration = {}\n\n"
                                  "# [x, y, z, generation, chunks] of regions/r.x.y.z.generation.vfr\n"
                                  "regions = [\n",
                                  kSaveFormatVersion, quote(m.name), m.seed, m.tick, m.generation);
    for (const SavedRegion& r : m.regions) {
        out +=
            std::format("  [{}, {}, {}, {}, {}],\n", r.coord.x, r.coord.y, r.coord.z, r.generation, r.chunks);
    }
    out += "]\n";
    if (m.state != 0) {
        out += std::format("\n# Entities and resources: state.{}.vfs\nstate = {}\n", m.state, m.state);
    }
    if (!m.generator.terrain.empty()) {
        out += std::format("\n# Chunks that are not in the regions are generated again from this.\n"
                           "[generator]\nterrain = {}\nseed = \"{}\"\nfingerprint = \"{}\"\n",
                           quote(m.generator.terrain), m.generator.seed, m.generator.fingerprint);
    }
    if (!m.packs.empty()) {
        out += "\n# The content packs it was played with.\n";
    }
    for (const SavedPack& p : m.packs) {
        out += std::format("[[pack]]\nname = {}\nversion = {}\n", quote(p.name), quote(p.version));
    }
    return out;
}

bool manifest_from_toml(std::string_view text, std::string_view path, SaveManifest* out, std::string* error) {
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        *error =
            std::format("{}:{}: {}", path, parsed.error().source().begin.line, parsed.error().description());
        return false;
    }
    const toml::table& t = parsed.table();
    const i64 format = t["format"].value_or(i64{0});
    if (format < 1 || format > kSaveFormatVersion) {
        *error = format > kSaveFormatVersion
                     ? std::format("{}: save format {} is newer than this engine ({})", path, format,
                                   kSaveFormatVersion)
                     : std::format("{}: not a VoxForge world save ('format' is missing or wrong)", path);
        return false;
    }
    const auto name = t["name"].value<std::string>();
    const auto number = [](const std::optional<std::string>& s, u64* v) {
        if (!s) {
            return false;
        }
        const auto [end, ec] = std::from_chars(s->data(), s->data() + s->size(), *v);
        return ec == std::errc{} && end == s->data() + s->size();
    };
    const i64 tick = t["tick"].value_or(i64{-1}), generation = t["generation"].value_or(i64{0});
    const toml::array* regions = t["regions"].as_array();
    u64 seed_value = 0;
    if (!name || !number(t["seed"].value<std::string>(), &seed_value) || tick < 0 || generation < 1 ||
        generation > INT32_MAX || !regions) {
        *error =
            std::format("{}: 'name', 'seed', 'tick', 'generation' or 'regions' is missing or wrong", path);
        return false;
    }
    SaveManifest m{*name, seed_value, static_cast<u64>(tick), static_cast<u32>(generation), {}, {}, 0};
    const i64 state = t["state"].value_or(i64{0});
    if (state < 0 || state > generation || (t.contains("state") && state == 0)) {
        *error = std::format("{}: 'state' is wrong", path);
        return false;
    }
    m.state = static_cast<u32>(state);
    if (const toml::node* g = t.get("generator")) {
        const toml::table* gt = g->as_table();
        const auto terrain = gt ? (*gt)["terrain"].value<std::string>() : std::nullopt;
        if (!terrain || terrain->empty() || !number((*gt)["seed"].value<std::string>(), &m.generator.seed) ||
            !number((*gt)["fingerprint"].value<std::string>(), &m.generator.fingerprint)) {
            *error = std::format("{}:{}: 'generator' needs terrain, seed and fingerprint", path,
                                 g->source().begin.line);
            return false;
        }
        m.generator.terrain = *terrain;
    }
    if (const toml::array* packs = t["pack"].as_array()) {
        for (const toml::node& p : *packs) {
            if (const toml::table* pt = p.as_table()) {
                m.packs.push_back(
                    {(*pt)["name"].value_or(std::string()), (*pt)["version"].value_or(std::string())});
            }
        }
    }
    std::set<u64> seen;
    for (const toml::node& n : *regions) {
        const toml::array* a = n.as_array();
        i64 v[5] = {};
        bool ok = a && a->size() == 5;
        for (usize i = 0; ok && i < 5; ++i) {
            const auto value = (*a)[i].value<i64>();
            ok = value.has_value();
            v[i] = value.value_or(0);
        }
        constexpr i64 kLimit = voxel::kCoordLimit / (voxel::kBrickSize * kRegionSize);
        for (int i = 0; i < 3; ++i) {
            ok = ok && v[i] >= -kLimit && v[i] < kLimit;
        }
        ok = ok && v[3] >= 1 && v[3] <= generation && v[4] >= 0 && v[4] <= kRegionChunks;
        const IVec3 c{static_cast<i32>(v[0]), static_cast<i32>(v[1]), static_cast<i32>(v[2])};
        if (!ok || !seen.insert(voxel::brick_key(c)).second) {
            *error = std::format("{}:{}: wrong or repeated region entry", path, n.source().begin.line);
            return false;
        }
        m.regions.push_back({c, static_cast<u32>(v[3]), static_cast<u32>(v[4])});
    }
    *out = std::move(m);
    return true;
}

bool read_manifest(std::string_view dir, SaveManifest* out, std::string* error) {
    const std::string path = std::format("{}/{}", dir, kSaveManifest);
    std::string text;
    return platform::file_read_all(path, &text, kMaxManifestBytes, error) &&
           manifest_from_toml(text, path, out, error);
}

WorldSnapshot take_snapshot(VoxelWorld& world, bool all) {
    VF_PROFILE_SCOPE("world snapshot");
    WorldSnapshot s;
    const ChannelRegistry& channels = world.channels();
    for (ChannelId ch = 0; ch < channels.count(); ++ch) {
        s.channels.push_back(channels[ch]);
    }
    // Only what goes into the save is sorted: a big world has few changed chunks.
    std::vector<std::pair<u64, Chunk*>> order;
    world.for_all([&](Chunk& c) {
        if (all ? c.modified() : c.unsaved()) {
            order.emplace_back(voxel::brick_key(c.coord()), &c);
        }
    });
    std::sort(order.begin(), order.end());
    for (const auto& [key, c] : order) {
        ChunkSnapshot cs{c->coord(), c->lived(), {}};
        for (ChannelId ch = 0; ch < channels.count(); ++ch) {
            if (auto data = channels[ch].derived ? nullptr : c->share(ch)) {
                cs.channels.emplace_back(ch, std::move(data));
            }
        }
        c->set_unsaved(false);
        s.chunks.push_back(std::move(cs));
    }
    return s;
}

void mark_unsaved(VoxelWorld& world, const WorldSnapshot& snapshot) {
    for (const ChunkSnapshot& c : snapshot.chunks) {
        if (Chunk* chunk = world.find_any(c.coord)) {
            chunk->set_unsaved(true);
        }
    }
}

bool write_save(const SaveRequest& req, const WorldSnapshot& snapshot, jobs::Pool* pool, SaveResult* out,
                std::string* error) {
    VF_PROFILE_SCOPE("world save");
    const std::string manifest_path = std::format("{}/{}", req.dir, kSaveManifest);
    const std::string folder = regions_dir(req.dir);
    SaveManifest base;
    if (req.base_generation > 0) {
        if (!read_manifest(req.dir, &base, error)) {
            return false;
        }
        if (base.generation != req.base_generation) {
            *error =
                std::format("{} was changed by someone else (save {}, expected {}): save to another path "
                            "or use overwrite: true",
                            manifest_path, base.generation, req.base_generation);
            return false;
        }
    } else if (!req.overwrite && platform::file_exists(manifest_path)) {
        *error = std::format("{} already holds a save: choose another path or use overwrite: true", req.dir);
        return false;
    }
    // Above every number in the folder: files of an interrupted save are never mixed with ours.
    u32 generation = base.generation;
    const std::vector<std::string> present = platform::dir_list(folder);
    for (const std::string& file : present) {
        u32 g = 0;
        if (parse_region_name(file, &g)) {
            generation = std::max(generation, g);
        }
    }
    const std::vector<std::string> present_states = platform::dir_list(req.dir);
    for (const std::string& file : present_states) {
        u32 g = 0;
        if (parse_state_name(file, &g)) {
            generation = std::max(generation, g);
        }
    }
    if (generation == INT32_MAX) {
        *error = "the save counter is exhausted: save to another path";
        return false;
    }
    ++generation;

    struct Work {
        IVec3 coord{};
        u32 previous = 0; // generation of the existing file, 0 = none
        std::vector<const ChunkSnapshot*> chunks;
        u32 total = 0;
        u64 bytes = 0;
        bool ok = false;
        std::string error;
    };
    std::map<u64, SavedRegion> regions;
    for (const SavedRegion& r : base.regions) {
        regions[voxel::brick_key(r.coord)] = r;
    }
    std::map<u64, Work> by_region;
    for (const ChunkSnapshot& c : snapshot.chunks) {
        const IVec3 r = region_of(c.coord);
        Work& w = by_region[voxel::brick_key(r)];
        w.coord = r;
        w.chunks.push_back(&c);
    }
    std::vector<Work*> work;
    for (auto& [key, w] : by_region) {
        const auto it = regions.find(key);
        w.previous = it == regions.end() ? 0 : it->second.generation;
        work.push_back(&w);
    }
    const EncodeContext ctx{req.registry, snapshot.channels};
    for_range(pool, work.size(), [&](usize i) {
        Work& w = *work[i];
        std::string previous, data;
        if (w.previous != 0 && !platform::file_read_all(folder + "/" + region_name(w.coord, w.previous),
                                                        &previous, kMaxRegionBytes, &w.error)) {
            return;
        }
        const std::string path = folder + "/" + region_name(w.coord, generation);
        if (!encode_region(ctx, w.coord, w.chunks, previous, &data, &w.total, &w.error)) {
            w.error = std::format("{}/{}: {}", folder, region_name(w.coord, w.previous), w.error);
            return;
        }
        w.bytes = data.size();
        w.ok = platform::file_write_atomic(path, data, &w.error);
    });
    SaveResult result;
    for (const Work* w : work) {
        if (!w->ok) {
            *error = w->error; // files of this attempt are removed by the next save
            return false;
        }
        regions[voxel::brick_key(w->coord)] = {w->coord, generation, w->total};
        result.bytes += w->bytes;
    }
    if (!req.state.empty()) {
        if (!platform::file_write_atomic(req.dir + "/" + state_name(generation), req.state, error)) {
            return false;
        }
        result.bytes += req.state.size();
    }
    if (req.stop_before_commit) {
        *error = "stopped before the commit";
        return false;
    }
    result.manifest = {req.meta.name,
                       req.meta.seed,
                       req.meta.tick,
                       generation,
                       {},
                       req.meta.generator,
                       req.state.empty() ? 0 : generation,
                       req.meta.packs};
    std::set<std::string> live;
    for (const auto& [key, r] : regions) {
        result.manifest.regions.push_back(r);
        live.insert(region_name(r.coord, r.generation));
    }
    const std::string text = manifest_to_toml(result.manifest);
    if (!platform::file_write_atomic(manifest_path, text, error)) {
        return false;
    }
    // The new save is complete. Files that no save refers to any more go; a failure here is harmless.
    for (const std::string& file : present) {
        u32 g = 0;
        if (parse_region_name(file, &g) && !live.contains(file)) {
            (void)platform::file_delete(folder + "/" + file);
        }
    }
    for (const std::string& file : present_states) {
        u32 g = 0;
        if (parse_state_name(file, &g) && file != state_name(result.manifest.state)) {
            (void)platform::file_delete(req.dir + "/" + file);
        }
    }
    result.bytes += text.size();
    result.regions = static_cast<u32>(work.size());
    result.chunks = static_cast<u32>(snapshot.chunks.size());
    *out = std::move(result);
    return true;
}

bool read_save(std::string_view dir, const DecodeContext& ctx, WorldHeight height, jobs::Pool* pool,
               LoadedWorld* out, std::string* error) {
    VF_PROFILE_SCOPE("world load");
    LoadedWorld world;
    if (!read_manifest(dir, &world.manifest, error)) {
        return false;
    }
    if (world.manifest.state != 0) {
        const std::string path = std::string(dir) + "/" + state_name(world.manifest.state);
        if (!platform::file_read_all(path, &world.state, kMaxRegionBytes, error)) {
            return false;
        }
        if (world.state.empty()) {
            *error = path + " is empty";
            return false;
        }
    }
    struct Work {
        DecodedRegion region;
        std::string error;
    };
    const std::vector<SavedRegion>& regions = world.manifest.regions;
    std::vector<Work> work(regions.size());
    for_range(pool, regions.size(), [&](usize i) {
        const SavedRegion& r = regions[i];
        const std::string path = regions_dir(dir) + "/" + region_name(r.coord, r.generation);
        std::string data, why;
        if (!platform::file_read_all(path, &data, kMaxRegionBytes, &work[i].error)) {
            return;
        }
        if (!decode_region(ctx, r.coord, data, &work[i].region, &why)) {
            work[i].error = path + ": " + why;
        } else if (work[i].region.chunks.size() != r.chunks) {
            work[i].error = std::format("{}: {} chunks, world.toml expects {}", path,
                                        work[i].region.chunks.size(), r.chunks);
        }
    });
    std::set<std::string> missing, lost;
    for (Work& w : work) {
        if (!w.error.empty()) {
            *error = w.error;
            return false;
        }
        missing.insert(w.region.missing.begin(), w.region.missing.end());
        lost.insert(w.region.lost.begin(), w.region.lost.end());
        for (std::unique_ptr<Chunk>& c : w.region.chunks) {
            const i32 y = c->coord().y * voxel::kBrickSize;
            if (y < height.min_y || y > height.max_y) {
                *error = std::format("{}: chunk ({}, {}, {}) is outside of the world height {}..{}", dir,
                                     c->coord().x, c->coord().y, c->coord().z, height.min_y, height.max_y);
                return false;
            }
            world.chunks.push_back(std::move(c));
        }
    }
    world.missing.assign(missing.begin(), missing.end());
    world.lost.assign(lost.begin(), lost.end());
    if (!world.missing.empty() && !ctx.allow_missing) {
        std::string names;
        for (usize i = 0; i < std::min(world.missing.size(), kMaxListedNames); ++i) {
            names += (i ? ", " : "") + world.missing[i];
        }
        *error =
            std::format("the save uses {} name(s) that are not loaded: {}{}. Start the engine with their "
                        "content pack and game, or use allow_missing: true to read unknown voxels as air "
                        "and drop unknown channels",
                        world.missing.size(), names, world.missing.size() > kMaxListedNames ? ", ..." : "");
        return false;
    }
    *out = std::move(world);
    return true;
}

} // namespace vf::world

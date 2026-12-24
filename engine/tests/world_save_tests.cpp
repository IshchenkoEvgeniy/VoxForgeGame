// Native tests of world saves (phase 4, W4): round trip, incremental saves, interrupted and damaged
// saves, unknown names, copy on write.
#include "platform/platform.h"
#include "test.h"
#include "world/voxel_content.h"
#include "world/world_save.h"

#include <algorithm>
#include <string>
#include <vector>

using namespace vf;
using namespace vf::world;

namespace {

struct Lcg {
    u64 s;
    u32 next() {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<u32>(s >> 33);
    }
};

bool registry_of(std::vector<std::string> dirs, VoxelRegistry* out) {
    std::vector<ContentPack> packs(dirs.size());
    std::vector<std::string> errors;
    std::string error;
    for (usize i = 0; i < dirs.size(); ++i) {
        if (!read_content_pack("engine/tests/content/" + dirs[i], &packs[i], &error)) {
            return false;
        }
    }
    return load_voxel_types(packs, out, &errors);
}

struct Rig {
    ChannelRegistry channels;
    VoxelRegistry registry;
    VoxelWorld world{channels};
    std::string dir;
    u32 generation = 0;
    SaveResult result;
    std::string error;

    explicit Rig(const std::string& name, bool extra = true, bool with_channels = true) {
        dir = platform::temp_dir() + "vf_world_save_" + std::to_string(platform::process_id()) + "_" + name;
        (void)registry_of(
            extra ? std::vector<std::string>{"core", "extra"} : std::vector<std::string>{"core"}, &registry);
        if (with_channels) {
            const ChannelStorage kinds[] = {ChannelStorage::Sparse, ChannelStorage::Dense,
                                            ChannelStorage::Bitset, ChannelStorage::Paletted,
                                            ChannelStorage::Dense};
            const u32 bits[] = {8, 32, 1, 16, 8};
            for (u32 i = 0; i < 5; ++i) {
                ChannelDesc d;
                d.name = "t:c" + std::to_string(i);
                d.storage = kinds[i];
                d.bits = bits[i];
                d.default_value = i == 3 ? 7 : 0;
                d.derived = i == 4;
                ChannelId id = 0;
                (void)channels.add(d, &id, &error);
            }
        }
    }
    ~Rig() {
        for (const std::string& f : files()) {
            (void)platform::file_delete(dir + "/regions/" + f);
        }
        (void)platform::file_delete(dir + "/world.toml");
        (void)platform::dir_remove_empty(dir + "/regions");
        (void)platform::dir_remove_empty(dir);
    }
    std::vector<std::string> files() const { return platform::dir_list(dir + "/regions"); }

    SaveRequest request() const {
        SaveRequest r;
        r.dir = dir;
        r.meta.name = "test \"world\"";
        r.meta.seed = ~u64{0};
        r.meta.tick = 42;
        r.base_generation = generation;
        r.registry = &registry;
        return r;
    }
    bool save(jobs::Pool* pool = nullptr) {
        const WorldSnapshot s = take_snapshot(world, generation == 0);
        if (!write_save(request(), s, pool, &result, &error)) {
            mark_unsaved(world, s);
            return false;
        }
        generation = result.manifest.generation;
        return true;
    }
    // Hash of what is on disk, 0 on error.
    u64 disk_hash(jobs::Pool* pool = nullptr) {
        LoadedWorld l;
        if (!read_save(dir, {&registry, &channels, false}, world.height(), pool, &l, &error)) {
            return 0;
        }
        VoxelWorld copy(channels);
        for (auto& c : l.chunks) {
            if (!copy.insert_chunk(std::move(c))) {
                return 0;
            }
        }
        return copy.chunk_count() == world.chunk_count() ? copy.hash(1) : 0;
    }
    void scribble(Lcg& rng, int n) {
        for (int i = 0; i < n; ++i) {
            const ChannelId ch = rng.next() % channels.count();
            const u32 limit = ch == kBlocks ? registry.state_count() : 0;
            const u32 v = limit ? rng.next() % limit : rng.next() & channels[ch].max_value();
            const IVec3 p{static_cast<i32>(rng.next() % 640) - 320, static_cast<i32>(rng.next() % 64) - 32,
                          static_cast<i32>(rng.next() % 64) - 32};
            (void)world.set(p, ch, v);
        }
    }
    void create() {
        for (i32 x = -10; x < 10; ++x) {
            for (i32 k = 0; k < 4; ++k) {
                (void)world.create_chunk({x, k / 2 - 1, k % 2 - 1});
            }
        }
    }
};

void round_trip(test::Runner& t) {
    t.begin("save: every storage survives, later saves write only changed regions");
    Rig r("round");
    jobs::Pool pool;
    pool.start(4);
    r.create();
    Lcg rng{3};
    r.scribble(rng, 20000);
    // A chunk with more than 256 values in a wide and in a 16-bit channel, one full of granite.
    for (i32 i = 0; i < 4000; ++i) {
        (void)r.world.set({i % 32, i / 1024, i / 32 % 32}, 2, static_cast<u32>(i) * 70001u);
        (void)r.world.set({i % 32, i / 1024, i / 32 % 32}, 4, static_cast<u32>(i));
    }
    (void)r.world.fill_box({{64, 0, 0}, {95, 31, 31}}, kBlocks, 3);
    VF_CHECK(t, r.save(&pool));
    VF_CHECK(t, r.result.chunks == 80 && r.result.regions == 4 * 4);
    VF_CHECK(t, r.files().size() == 16);
    VF_CHECK(t, r.disk_hash(&pool) == r.world.hash(1) && r.disk_hash() == r.world.hash(1));
    SaveManifest m;
    VF_CHECK(t, read_manifest(r.dir, &m, &r.error) && m.name == "test \"world\"" && m.seed == ~u64{0} &&
                    m.tick == 42 && m.generation == 1);

    // Reading and writing the same value again leaves nothing to save.
    u32 v = 0;
    VF_CHECK(t, r.world.get({5, 5, 5}, kBlocks, &v) && r.world.set({5, 5, 5}, kBlocks, v));
    VF_CHECK(t, r.world.set({5, 5, 5}, 5, 9)); // derived channel: not saved
    VF_CHECK(t, take_snapshot(r.world, false).chunks.empty());

    VF_CHECK(t, r.world.set({5, 5, 5}, kBlocks, v == 1 ? 2 : 1));
    VF_CHECK(t, r.save() && r.result.chunks == 1 && r.result.regions == 1);
    VF_CHECK(t, r.files().size() == 16); // the old file of the region is gone
    VF_CHECK(t, r.disk_hash() == r.world.hash(1));
    for (int i = 0; i < 5; ++i) {
        r.scribble(rng, 30);
        VF_CHECK(t, r.save(&pool) && r.disk_hash() == r.world.hash(1));
    }
}

void interrupted(test::Runner& t) {
    t.begin("save: an interrupted save leaves the previous one, foreign files stay");
    Rig r("crash");
    r.create();
    Lcg rng{5};
    r.scribble(rng, 3000);
    VF_CHECK(t, r.save());
    const u64 saved = r.world.hash(1);
    VF_CHECK(t, platform::file_write_atomic(r.dir + "/regions/notes.txt", "mine", &r.error));

    r.scribble(rng, 3000);
    SaveRequest req = r.request();
    req.stop_before_commit = true;
    const WorldSnapshot s = take_snapshot(r.world, false);
    VF_CHECK(t, !write_save(req, s, nullptr, &r.result, &r.error));
    mark_unsaved(r.world, s);
    VF_CHECK(t, r.files().size() > 17);                                      // leftovers of the attempt
    VF_CHECK(t, r.disk_hash() == saved && saved != r.world.hash(1));         // the old save is whole
    VF_CHECK(t, r.save() && r.result.manifest.generation == 3);              // above the leftovers
    VF_CHECK(t, r.disk_hash() == r.world.hash(1) && r.files().size() == 17); // cleaned up, notes stay
    VF_CHECK(t, platform::file_delete(r.dir + "/regions/notes.txt"));

    // Another writer, or a second world in the same folder.
    SaveRequest stale = r.request();
    stale.base_generation = 1;
    VF_CHECK(t, !write_save(stale, s, nullptr, &r.result, &r.error) &&
                    r.error.find("someone else") != std::string::npos);
    stale.base_generation = 0;
    VF_CHECK(t, !write_save(stale, s, nullptr, &r.result, &r.error) &&
                    r.error.find("already holds") != std::string::npos);
    stale.overwrite = true;
    VF_CHECK(t, write_save(stale, take_snapshot(r.world, true), nullptr, &r.result, &r.error));
    VF_CHECK(t, r.disk_hash() == r.world.hash(1) && r.files().size() == 16);
}

void damaged(test::Runner& t) {
    t.begin("save: damaged files are errors that name the file");
    Rig r("damage");
    r.create();
    Lcg rng{9};
    r.scribble(rng, 5000);
    VF_CHECK(t, r.save());
    const std::string file = r.dir + "/regions/" + r.files().front();
    std::string good;
    VF_CHECK(t, platform::file_read_all(file, &good, 1u << 30, &r.error));
    u32 accepted = 0, unnamed = 0;
    const auto attempt = [&](const std::string& bytes) {
        (void)platform::file_write_atomic(file, bytes, &r.error);
        r.error.clear();
        accepted += r.disk_hash() != 0;
        unnamed += r.error.find(".vfr") == std::string::npos;
    };
    for (u32 i = 0; i < 60; ++i) { // the header, then all over the file
        std::string bad = good;
        const usize at = i < 24 ? i : rng.next() % bad.size();
        bad[at] = static_cast<char>(bad[at] ^ (1 << rng.next() % 8));
        attempt(bad);
    }
    for (const usize n : {usize{0}, usize{10}, good.size() / 2, good.size() - 1}) {
        attempt(good.substr(0, n));
    }
    attempt(good + "x");
    VF_CHECK(t, accepted == 0);
    VF_CHECK(t, unnamed == 0);
    // An incremental save must not build on a damaged region either.
    r.scribble(rng, 2000);
    VF_CHECK(t, !r.save());
    VF_CHECK(t, platform::file_write_atomic(file, good, &r.error));
    VF_CHECK(t, r.save() && r.disk_hash() == r.world.hash(1));

    SaveManifest m;
    const std::string text = manifest_to_toml(r.result.manifest);
    VF_CHECK(t, manifest_from_toml(text, "w", &m, &r.error) && manifest_to_toml(m) == text);
    std::string newer = text;
    newer.replace(newer.find("format = 2"), 10, "format = 9");
    VF_CHECK(t, !manifest_from_toml(newer, "w", &m, &r.error) && r.error.find("newer") != std::string::npos);
    VF_CHECK(t, !manifest_from_toml("format = 1\nname = \"a\"", "w", &m, &r.error));
}

void unknown_names(test::Runner& t) {
    t.begin("save: ids follow the names when content changes, unknown names are refused or replaced");
    Rig full("names");
    VoxelState marble = 0, log = 0;
    VF_CHECK(t, full.registry.find_state("extra:marble", &marble, &full.error));
    VF_CHECK(t, full.registry.find_state("core:log[axis=x]", &log, &full.error));
    (void)full.world.create_chunk({0, 0, 0});
    (void)full.world.create_chunk({1, 0, 0});
    VF_CHECK(t, full.world.set({1, 1, 1}, kBlocks, log) && full.world.set({2, 1, 1}, 1, 5));
    VF_CHECK(t, full.save());

    Rig less("other", false, false); // without pack `extra` and the channels: other numbers
    VoxelState log2 = 0;
    VF_CHECK(t, less.registry.find_state("core:log[axis=x]", &log2, &less.error));
    LoadedWorld l;
    const auto load = [&](bool allow) {
        l = {};
        return read_save(full.dir, {&less.registry, &less.channels, allow}, {}, nullptr, &l, &less.error);
    };
    VF_CHECK(t, !load(false) && less.error.find("channel t:c0") != std::string::npos);
    VF_CHECK(t, load(true) && l.missing.size() == 1 && l.chunks.size() == 2);
    const auto at = [&](u32 i) { return l.chunks[0]->get(less.channels, kBlocks, i); };
    VF_CHECK(t, at(voxel::local_index(1, 1, 1)) == log2);

    VF_CHECK(t, full.world.set({3, 1, 1}, kBlocks, marble) && full.save());
    VF_CHECK(t, !load(false) && less.error.find("extra:marble") != std::string::npos);
    VF_CHECK(t, load(true) && l.missing.size() == 2 && at(voxel::local_index(3, 1, 1)) == kAir &&
                    at(voxel::local_index(1, 1, 1)) == log2);
}

void copy_on_write(test::Runner& t) {
    t.begin("save: edits during a background save do not reach it and stay unsaved");
    Rig r("cow");
    jobs::Pool pool;
    pool.start(4);
    r.create();
    Lcg rng{11};
    r.scribble(rng, 5000);
    const u64 before = r.world.hash(1);
    struct Job {
        SaveRequest request;
        WorldSnapshot snapshot;
        SaveResult result;
        std::string error;
        bool ok = false;
    } job{r.request(), take_snapshot(r.world, true), {}, {}, false};
    const u64 h = pool.spawn(
        3,
        [](void* user) {
            Job& j = *static_cast<Job*>(user);
            j.ok = write_save(j.request, j.snapshot, nullptr, &j.result, &j.error);
        },
        &job);
    do {
        r.scribble(rng, 500);
    } while (!pool.done(h));
    pool.wait(h);
    VF_CHECK(t, job.ok);
    VF_CHECK(t, r.disk_hash() == before && before != r.world.hash(1));
    r.generation = job.result.manifest.generation;
    VF_CHECK(t, r.save() && r.disk_hash() == r.world.hash(1));
}

void state_file(test::Runner& t) {
    t.begin("save: the state file goes with its save, an interrupted one leaves the previous");
    Rig r("state");
    r.create();
    LoadedWorld l;
    const auto write = [&](const char* state, bool stop) {
        SaveRequest q = r.request();
        q.state = state;
        q.stop_before_commit = stop;
        const bool ok =
            write_save(q, take_snapshot(r.world, r.generation == 0), nullptr, &r.result, &r.error);
        r.generation = ok ? r.result.manifest.generation : r.generation;
        return ok;
    };
    const auto read = [&] {
        l = {};
        return read_save(r.dir, {&r.registry, &r.channels, false}, {}, nullptr, &l, &r.error) ? l.state
                                                                                              : "failed";
    };
    VF_CHECK(t, write("first", false) && read() == "first");
    VF_CHECK(t, !write("second", true) && read() == "first");
    VF_CHECK(t, write("third", false) && read() == "third" && r.generation == 3);
    VF_CHECK(t, platform::dir_list(r.dir).size() == 2); // world.toml and one state
    VF_CHECK(t, platform::file_delete(r.dir + "/state.3.vfs") && read() == "failed");
    VF_CHECK(t, write("", false) && read().empty() && l.manifest.state == 0);
}

} // namespace

void run_world_save_tests(test::Runner& t) {
    round_trip(t);
    interrupted(t);
    damaged(t);
    unknown_names(t);
    copy_on_write(t);
    state_file(t);
}

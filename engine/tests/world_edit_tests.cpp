// Native tests of voxel edits, change subscriptions and the voxel part of the C ABI (phase 4, W2-W3).
#include "api/engine_api.h"
#include "app/engine.h"
#include "test.h"
#include "voxel/volume.h"

#include <algorithm>
#include <map>
#include <string>
#include <tuple>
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

constexpr VfStr lit(const char* s) {
    return VfStr{s, std::char_traits<char>::length(s)};
}

using Key = std::tuple<i32, i32, i32, u32>; // x, y, z, channel

struct Rig {
    ChannelRegistry channels;
    VoxelWorld world{channels};
    ChannelId ids[4] = {};
    EditApplier applier;
    ChangeLog log;

    Rig() {
        std::string error;
        const ChannelStorage kinds[] = {ChannelStorage::Sparse, ChannelStorage::Dense,
                                        ChannelStorage::Bitset};
        const char* names[] = {"t:sparse", "t:dense", "t:bits"};
        for (u32 i = 0; i < 3; ++i) {
            ChannelDesc d;
            d.name = names[i];
            d.storage = kinds[i];
            d.bits = i == 2 ? 1 : 8;
            (void)channels.add(d, &ids[i + 1], &error);
        }
        for (i32 y = -1; y <= 1; ++y) {
            for (i32 z = -1; z <= 1; ++z) {
                for (i32 x = -1; x <= 1; ++x) {
                    (void)world.create_chunk({x, y, z});
                }
            }
        }
    }
};

// Brick::fill and read_row against a plain array, for every index width.
void brick_rows(test::Runner& t) {
    t.begin("brick: fill counts changes and rows read back, 1 to 16 bits per index");
    Lcg rng{21};
    for (const u32 values : {2u, 4u, 16u, 200u, 3000u}) {
        voxel::Brick b;
        std::vector<u16> ref(voxel::kBrickVolume, 0);
        for (u32 i = 0; i < voxel::kBrickVolume; i += 1 + rng.next() % 6) {
            ref[i] = static_cast<u16>(rng.next() % values);
            b.set(i, ref[i]);
        }
        u32 wrong = 0;
        for (int round = 0; round < 60; ++round) {
            u8 c[6];
            for (int a = 0; a < 3; ++a) {
                c[a] = static_cast<u8>(rng.next() % 32);
                c[a + 3] = static_cast<u8>(c[a] + rng.next() % (32u - c[a]));
            }
            const u16 v = static_cast<u16>(rng.next() % values);
            u32 changed = 0;
            for (u32 y = c[1]; y <= c[4]; ++y) {
                for (u32 z = c[2]; z <= c[5]; ++z) {
                    for (u32 x = c[0]; x <= c[3]; ++x) {
                        u16& cell = ref[voxel::local_index(x, y, z)];
                        changed += cell != v;
                        cell = v;
                    }
                }
            }
            wrong += b.fill({c[0], c[1], c[2], c[3], c[4], c[5]}, v) != changed;
            u32 nonzero = 0;
            for (const u16 r : ref) {
                nonzero += r != 0;
            }
            wrong += b.count_nonzero() != nonzero;
            for (int k = 0; k < 40; ++k) {
                const u32 x = rng.next() % 32, n = 1 + rng.next() % (32 - x);
                const u32 at = voxel::local_index(x, rng.next() % 32, rng.next() % 32);
                u32 row[32];
                b.read_row(at, n, row);
                for (u32 i = 0; i < n; ++i) {
                    wrong += row[i] != ref[at + i];
                }
            }
        }
        for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
            wrong += b.get(i) != ref[i];
        }
        VF_CHECK(t, wrong == 0);
        const u32 left = static_cast<u32>(std::count(ref.begin(), ref.end(), u16{1}));
        VF_CHECK(t, b.fill({0, 0, 0, 31, 31, 31}, 1) == voxel::kBrickVolume - left);
    }
}

// Random edits against a plain map: values, change counts and the change log.
void applier_matches_model(test::Runner& t) {
    t.begin("edits: random points and boxes match a plain model, with their changes");
    Rig r;
    jobs::Pool pool;
    pool.start(4);
    Lcg rng{7};
    std::map<Key, u32> model; // non-default values
    const auto value_of = [&](const Key& k) {
        const auto it = model.find(k);
        return it == model.end() ? 0u : it->second;
    };
    for (int round = 0; round < 12; ++round) {
        std::map<Key, u32> before = model;
        EditBuffer a, b;
        u64 not_loaded = 0, changed = 0;
        const auto put = [&](IVec3 p, ChannelId ch, u32 v) {
            const IVec3 c = VoxelWorld::chunk_of(p);
            if (!r.world.find_chunk(c).valid()) {
                ++not_loaded;
                return;
            }
            const Key k{p.x, p.y, p.z, ch};
            changed += value_of(k) != v;
            model[k] = v;
        };
        for (int i = 0; i < 400; ++i) {
            EditBuffer& buf = i < 200 ? a : b;
            const ChannelId ch = r.ids[rng.next() % 4];
            const u32 v = ch == r.ids[3] ? rng.next() % 2 : rng.next() % 5;
            const IVec3 p{static_cast<i32>(rng.next() % 110) - 45, static_cast<i32>(rng.next() % 100) - 34,
                          static_cast<i32>(rng.next() % 40) - 20};
            if (rng.next() % 8 == 0) {
                const IVec3 size{static_cast<i32>(rng.next() % 12), static_cast<i32>(rng.next() % 40),
                                 static_cast<i32>(rng.next() % 12)};
                const IBox box{p, p + size};
                buf.fill({box, ch, v});
                for (i32 y = box.min.y; y <= box.max.y; ++y) {
                    for (i32 z = box.min.z; z <= box.max.z; ++z) {
                        for (i32 x = box.min.x; x <= box.max.x; ++x) {
                            put({x, y, z}, ch, v);
                        }
                    }
                }
            } else {
                const VoxelEdit e{p, ch, v};
                buf.add(&e, 1);
                put(p, ch, v);
            }
        }
        const EditBuffer* list[] = {&a, &b};
        const EditApplier::LogTarget target{&r.log, ~u64{0}};
        const EditStats s = r.applier.apply(r.world, list, {&target, 1}, &pool);
        VF_CHECK(t, s.changed == changed);
        VF_CHECK(t, s.not_loaded == not_loaded);
        u32 wrong = 0;
        for (const auto& [k, v] : model) {
            u32 got = 99;
            r.world.get({std::get<0>(k), std::get<1>(k), std::get<2>(k)}, std::get<3>(k), &got);
            wrong += got != v;
        }
        VF_CHECK(t, wrong == 0);

        std::map<Key, u32> replay = before;
        u32 bad = 0;
        r.log.deliver(r.world, ~u64{0}, [&](const VoxelChange* c, u32 n) {
            bad += n == 0 || n > ChangeLog::kBatch;
            for (u32 i = 0; i < n; ++i) {
                u32& cell = replay[{c[i].pos.x, c[i].pos.y, c[i].pos.z, c[i].channel}];
                bad += cell != c[i].old_value || c[i].old_value == c[i].new_value;
                cell = c[i].new_value;
            }
            return true;
        });
        for (const auto& [k, v] : model) {
            const auto it = replay.find(k);
            bad += (it == replay.end() ? 0u : it->second) != v;
        }
        VF_CHECK(t, bad == 0);
        r.log.clear();
    }
}

void change_log_edges(test::Runner& t) {
    t.begin("edits: undone edits give no change, masks filter, unloaded chunks are skipped");
    Rig r;
    const auto write = [&](IVec3 p, ChannelId ch, u32 v, u64 mask = ~u64{0}) {
        EditBuffer b;
        const VoxelEdit e{p, ch, v};
        b.add(&e, 1);
        const EditBuffer* list[] = {&b};
        const EditApplier::LogTarget target{&r.log, mask};
        (void)r.applier.apply(r.world, list, {&target, 1}, nullptr);
    };
    const auto count = [&](u64 mask) {
        u32 n = 0;
        r.log.deliver(r.world, mask, [&](const VoxelChange*, u32 k) {
            n += k;
            return true;
        });
        return n;
    };
    write({1, 2, 3}, kBlocks, 5);
    write({1, 2, 3}, kBlocks, 6);
    VF_CHECK(t, count(~u64{0}) == 1);
    write({1, 2, 3}, kBlocks, 0);
    VF_CHECK(t, !r.log.empty() && count(~u64{0}) == 0);
    write({1, 2, 3}, r.ids[1], 9);
    write({1, 2, 4}, r.ids[2], 9, u64{1} << r.ids[1]); // not recorded
    VF_CHECK(t, count(u64{1} << r.ids[1]) == 1 && count(u64{1} << r.ids[2]) == 0);
    VF_CHECK(t, r.world.remove_chunk(r.world.find_chunk({0, 0, 0})));
    VF_CHECK(t, count(~u64{0}) == 0);
    (void)r.world.create_chunk({0, 0, 0}); // the slot is reused by a new chunk
    write({1, 2, 3}, r.ids[1], 4);
    VF_CHECK(t, count(~u64{0}) == 1);
}

void raycast_tests(test::Runner& t) {
    t.begin("world raycast: faces, distance, chunk borders, fluids");
    ContentPack p;
    p.manifest = {"pack.toml", "name = \"core\""};
    p.voxels.push_back({"v.toml", "[rock]\n[water]\nsolid = false\nfluid = true\n"});
    VoxelRegistry reg;
    std::vector<std::string> errors;
    VF_CHECK(t, load_voxel_types({&p, 1}, &reg, &errors));
    for (const std::string& e : errors) {
        VF_CHECK(t, e.empty());
    }
    VoxelState rock = 0, water = 0;
    std::string error;
    VF_CHECK(t, reg.find_state("core:rock", &rock, &error) && reg.find_state("core:water", &water, &error));
    Rig r;
    r.world.set({40, 5, 5}, kBlocks, rock);
    r.world.set({-20, 5, 5}, kBlocks, rock);
    r.world.set({10, 5, 5}, kBlocks, water);
    VoxelRayHit h;
    const f64 o[3] = {5.5, 5.5, 5.5}, px[3] = {2, 0, 0}, nx[3] = {-1, 0, 0}, up[3] = {0, 1, 0};
    VF_CHECK(t, raycast(r.world, reg, o, px, 100, &h) && h.voxel == (IVec3{40, 5, 5}) && h.face == 1 &&
                    h.distance == 34.5 && h.state == rock);
    VF_CHECK(t, !raycast(r.world, reg, o, px, 34, &h));
    VF_CHECK(t, raycast(r.world, reg, o, nx, 100, &h) && h.voxel == (IVec3{-20, 5, 5}) && h.face == 0 &&
                    h.distance == 24.5);
    VF_CHECK(t, !raycast(r.world, reg, o, up, 4000, &h));
    const f64 in[3] = {40.5, 5.5, 5.5};
    VF_CHECK(t, raycast(r.world, reg, in, up, 1, &h) && h.face == 6 && h.distance == 0);
}

// ---- through the C ABI ----

struct AbiRig {
    VfEngine e;
    const VfEngineApi* api = api::engine_api();
    VfChannelId dirt = 0;
    u64 seen = 0, calls = 0, seen_hash = 0;
    u64 seen_dirt = 0;
    VfResult undeclared = VF_OK, unloaded = VF_OK, bad_value = VF_OK;

    explicit AbiRig(u32 threads) {
        e.jobs.start(threads);
        e.command_buffer.reset(&e.world, 0, true);
        const std::string packs[] = {"engine/tests/content/core"};
        (void)load_voxel_content(e, packs);
        e.registration_open = true;
        VfChannelDesc d{};
        d.struct_size = sizeof(d);
        d.name = lit("t:dirt");
        d.element_bits = 8;
        d.storage = VF_CHANNEL_STORAGE_SPARSE;
        d.persistence = VF_CHANNEL_AUTHORITATIVE;
        (void)api->channel_register(&e, &d, &dirt);
        for (i32 z = 0; z < 4; ++z) {
            for (i32 x = 0; x < 4; ++x) {
                (void)e.voxels.world.create_chunk({x, 0, z});
            }
        }
    }
    void add(const char* name, u32 flags, VfSystemFn fn) {
        VfSystemDesc d{};
        d.struct_size = sizeof(d);
        d.name = lit(name);
        d.phase = VF_PHASE_TICK;
        d.flags = flags;
        d.every_n_ticks = 1;
        d.fn = fn;
        d.user = this;
        std::string error;
        (void)e.systems.add(d, kOwnerGame, e.world, e.resources, nullptr, &error);
    }
    void tick() {
        ++e.tick;
        e.systems.run_phase(e, VF_PHASE_TICK, e.tick, e.dt);
        e.systems.run_phase(e, VF_PHASE_POST_TICK, e.tick, e.dt);
    }
};

AbiRig& rig(void* user) {
    return *static_cast<AbiRig*>(user);
}

VfResult dig(VfSystemCtx* ctx, const VfIter*, void* user) {
    AbiRig& r = rig(user);
    std::vector<VfVoxelEdit> edits;
    Lcg rng{ctx->tick};
    for (int i = 0; i < 2000; ++i) {
        const VfIVec3 p{static_cast<i32>(rng.next() % 128), static_cast<i32>(rng.next() % 32),
                        static_cast<i32>(rng.next() % 128)};
        const bool dirt = rng.next() % 2 != 0;
        edits.push_back({p, dirt ? r.dirt : VF_CHANNEL_BLOCKS, rng.next() % 5});
    }
    return r.api->voxels_edit(ctx, edits.data(), static_cast<u32>(edits.size()));
}

// Runs in the same wave as dig (reads do not conflict with buffered edits) and overlaps it.
VfResult fill(VfSystemCtx* ctx, const VfIter*, void* user) {
    AbiRig& r = rig(user);
    const i32 x = static_cast<i32>(ctx->tick * 7 % 90);
    return r.api->voxels_fill_box(ctx, {{x, 3, 10}, {x + 30, 9, 70}}, VF_CHANNEL_BLOCKS, 2);
}

VfResult changes(VfSystemCtx*, const VfVoxelChange* c, uint32_t n, void* user) {
    AbiRig& r = rig(user);
    ++r.calls;
    r.seen += n;
    for (u32 i = 0; i < n; ++i) {
        r.seen_dirt += c[i].channel == r.dirt;
        r.seen_hash = (r.seen_hash ^ static_cast<u32>(c[i].pos.x) ^ u64{c[i].new_value} << 20 ^
                       u64{c[i].old_value} << 30 ^ u64{static_cast<u32>(c[i].pos.z)} << 40) *
                      1099511628211ull;
    }
    return VF_OK;
}

VfResult probe(VfSystemCtx* ctx, const VfIter*, void* user) {
    AbiRig& r = rig(user);
    u32 v[8];
    r.undeclared = r.api->voxels_read_box(ctx, {{0, 0, 0}, {2, 2, 2}}, VF_CHANNEL_BLOCKS, v, 8);
    return VF_OK;
}

VfResult edges(VfSystemCtx* ctx, const VfIter*, void* user) {
    AbiRig& r = rig(user);
    u32 v[8];
    r.unloaded = r.api->voxels_read_box(ctx, {{-1, 0, 0}, {1, 2, 2}}, VF_CHANNEL_BLOCKS, v, 8);
    const VfVoxelEdit bad{{0, 0, 0}, VF_CHANNEL_BLOCKS, 60000};
    r.bad_value = r.api->voxels_edit(ctx, &bad, 1);
    const VfVoxelEdit outside{{-500, 0, 0}, VF_CHANNEL_BLOCKS, 1};
    return r.api->voxels_edit(ctx, &outside, 1); // dropped at the sync point
}

VfResult subscribe(AbiRig& r, const char* name, const VfChannelId* ch, u32 n) {
    VfVoxelSubscriptionDesc d{};
    d.struct_size = sizeof(d);
    d.name = lit(name);
    d.channels = ch;
    d.channel_count = n;
    d.fn = changes;
    d.user = &r;
    return r.api->voxel_subscribe(&r.e, &d);
}

void threads_agree(test::Runner& t) {
    t.begin("voxel edits of systems: 1, 4 and 8 threads give the same world and changes");
    u64 world_hash[3] = {}, change_hash[3] = {}, total[3] = {};
    const u32 threads[3] = {1, 4, 8};
    for (int k = 0; k < 3; ++k) {
        AbiRig r(threads[k]);
        r.add("t:dig", VF_SYSTEM_FLAG_VOXEL_EDIT, dig);
        r.add("t:fill", VF_SYSTEM_FLAG_VOXEL_EDIT, fill);
        const VfChannelId ch[] = {VF_CHANNEL_BLOCKS, r.dirt};
        VF_CHECK(t, subscribe(r, "t:watch", ch, 2) == VF_OK);
        for (int i = 0; i < 20; ++i) {
            r.tick();
        }
        VF_CHECK(t, r.calls >= 20 && r.seen_dirt > 0 && r.seen_dirt < r.seen);
        world_hash[k] = r.e.voxels.world.hash(1);
        change_hash[k] = r.seen_hash;
        total[k] = r.seen;
    }
    VF_CHECK(t, world_hash[0] == world_hash[1] && world_hash[0] == world_hash[2]);
    VF_CHECK(t, change_hash[0] == change_hash[1] && change_hash[0] == change_hash[2]);
    VF_CHECK(t, total[0] == total[1] && total[0] == total[2]);
}

void abi_rules(test::Runner& t) {
    t.begin("voxel ABI: declared access, not loaded, bad values, lookups, subscriptions");
    AbiRig r(1);
    r.add("t:probe", 0, probe);
    r.add("t:edges", VF_SYSTEM_FLAG_VOXEL_EDIT, edges);
    r.tick();
    VF_CHECK(t, r.undeclared == VF_ERR_WRONG_PHASE);
    VF_CHECK(t, r.unloaded == VF_ERR_NOT_LOADED);
    VF_CHECK(t, r.bad_value == VF_ERR_INVALID_ARG);
    VF_CHECK(t, r.e.voxels.not_loaded_total == 1 && r.e.voxels.changed_total == 0);

    u32 id = 99;
    VF_CHECK(t, r.api->registry_lookup(&r.e, lit("channels"), lit("t:dirt"), &id) == VF_OK && id == r.dirt);
    VF_CHECK(t, r.api->registry_lookup(&r.e, lit("channels"), lit("t:nope"), &id) == VF_ERR_NOT_FOUND);
    VF_CHECK(t, r.api->voxel_state_lookup(&r.e, lit("core:granite"), &id) == VF_OK && id != 0);
    VF_CHECK(t, r.api->voxel_state_lookup(&r.e, lit("core:cheese"), &id) == VF_ERR_NOT_FOUND);

    const VfChannelId blocks[] = {VF_CHANNEL_BLOCKS}, unknown[] = {40};
    VF_CHECK(t, subscribe(r, "t:watch", blocks, 1) == VF_OK);
    VF_CHECK(t, subscribe(r, "t:watch", blocks, 1) == VF_ERR_ALREADY_EXISTS);
    VF_CHECK(t, subscribe(r, "t:other", unknown, 1) == VF_ERR_INVALID_HANDLE);
    r.tick();
    VF_CHECK(t, r.calls == 0); // nothing changed: not called

    // A command context edits at once; the subscriber sees it in its next phase, exactly once.
    VfSystemCtx cmd{};
    cmd.engine = &r.e;
    const VfVoxelEdit one{{1, 1, 1}, VF_CHANNEL_BLOCKS, id};
    VF_CHECK(t, r.api->voxels_edit(&cmd, &one, 1) == VF_OK);
    u32 v = 0;
    const VfIVec3 at{1, 1, 1};
    VF_CHECK(t, r.api->voxels_read_points(&cmd, VF_CHANNEL_BLOCKS, &at, &v, 1) == VF_OK && v == id);
    r.tick();
    r.tick();
    VF_CHECK(t, r.calls == 1 && r.seen == 1);

    // Hot reload: the owner's subscription goes, the voxels stay.
    r.e.systems.remove_owner(kOwnerGame, r.e.world);
    const VfVoxelEdit two{{2, 1, 1}, VF_CHANNEL_BLOCKS, id};
    VF_CHECK(t, r.api->voxels_edit(&cmd, &two, 1) == VF_OK);
    r.tick();
    VF_CHECK(t, r.calls == 1 && r.e.voxels.logs[VF_PHASE_POST_TICK].empty());
    VF_CHECK(t, r.api->voxels_read_points(&cmd, VF_CHANNEL_BLOCKS, &at, &v, 1) == VF_OK && v == id);
}

} // namespace

void run_world_edit_tests(test::Runner& t) {
    brick_rows(t);
    applier_matches_model(t);
    change_log_edges(t);
    raycast_tests(t);
    threads_agree(t);
    abi_rules(t);
}

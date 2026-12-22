// Native tests of world/: voxel registry, content packs, channels and chunks (phase 4, W1).
#include "test.h"
#include "world/voxel_content.h"
#include "world/voxel_world.h"

#include <map>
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

bool has(const std::vector<std::string>& errors, std::string_view part) {
    for (const std::string& e : errors) {
        if (e.find(part) != std::string::npos) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> errors_of(std::string voxels, std::string manifest = "name = \"core\"") {
    ContentPack p;
    p.manifest = {"pack.toml", std::move(manifest)};
    p.voxels.push_back({"v.toml", std::move(voxels)});
    VoxelRegistry r;
    std::vector<std::string> errors;
    const bool ok = load_voxel_types({&p, 1}, &r, &errors);
    if (ok != errors.empty()) {
        errors.push_back("result and error list disagree");
    }
    return errors;
}

void registry_tests(test::Runner& t) {
    t.begin("world: voxel types from content packs");
    ContentPack core, extra;
    std::string error;
    VF_CHECK(t, read_content_pack("engine/tests/content/core", &core, &error));
    VF_CHECK(t, read_content_pack("engine/tests/content/extra", &extra, &error));
    VF_CHECK(t, core.voxels.size() == 2 && extra.voxels.size() == 1);
    VF_CHECK(t, !read_content_pack("engine/tests/content/missing", &core, &error));

    const ContentPack forward[] = {core, extra}, backward[] = {extra, core};
    VoxelRegistry r, r2;
    std::vector<std::string> errors;
    VF_CHECK(t, load_voxel_types(forward, &r, &errors) && errors.empty());
    VF_CHECK(t, load_voxel_types(backward, &r2, &errors) && errors.empty());
    // air 1, granite 1, basalt 1, marble 1, log 3, birch_log 3, lamp 2 * 4
    VF_CHECK(t, r.state_count() == 18 && r2.state_count() == 18);
    VF_CHECK(t, r.state_name(kAir) == "core:air" && r.state_name(18).empty());
    VF_CHECK(t, !r.find_type("core:stone_base")); // abstract
    for (u32 s = 0; s < r.state_count(); ++s) {
        VoxelState back = 0;
        VF_CHECK(t, r.find_state(r.state_name(s), &back, &error) && back == s);
        VF_CHECK(t, r.state_name(s) == r2.state_name(s)); // pack order does not matter
    }

    t.begin("world: inheritance, defaults, state names");
    VF_CHECK(t, r.find_type("core:granite")->hardness == 4.0f);
    const VoxelType* marble = r.find_type("extra:marble");
    VF_CHECK(t, marble && marble->hardness == 6.0f && marble->ascii == '%');
    VF_CHECK(t, marble && marble->flags == (kVoxelOpaque | kVoxelFullCube | kVoxelOccludes));
    VoxelState s = 0, s_full = 0;
    VF_CHECK(t, r.find_state("extra:birch_log", &s, &error));
    VF_CHECK(t, r.state_name(s) == "extra:birch_log[axis=y]");
    VF_CHECK(t, r.find_state("core:lamp[lit=true]", &s, &error));
    VF_CHECK(t, r.find_state("core:lamp[lit=true,level=0]", &s_full, &error) && s == s_full);
    VF_CHECK(t, r.state_name(s) == "core:lamp[level=0,lit=true]");
    VF_CHECK(t, r.light_filter(s) == 0 && r.type_of(s).light[1] == 12);
    VF_CHECK(t, r.flags(kAir) == 0);

    for (const char* bad : {"core:nope", "core:log[axis=w]", "core:log[size=1]", "core:log[axis=x,axis=y]",
                            "core:log[axis]", "core:log[]", "core:log[axis=x", "core:granite[axis=x]", ""}) {
        s = 77;
        error.clear();
        VF_CHECK(t, !r.find_state(bad, &s, &error) && s == 77 && !error.empty());
    }

    t.begin("world: content errors name file and line");
    VF_CHECK(t, has(errors_of("[a]\n\nhardnes = 1"), "v.toml:3: unknown key 'hardnes'"));
    VF_CHECK(t, has(errors_of("[a]\nhardness = \"x\""), "v.toml:2: 'hardness'"));
    VF_CHECK(t, has(errors_of("[a]\nlight = [1, 2, 16]"), "v.toml:2: 'light'"));
    VF_CHECK(t, has(errors_of("[a\n"), "TOML syntax error"));
    VF_CHECK(t, has(errors_of("[a]\ninherits = \"core:b\""), "unknown type 'core:b'"));
    VF_CHECK(t, has(errors_of("[a]\ninherits = \"other:b\""), "does not list 'other'"));
    VF_CHECK(t, has(errors_of("[a]\ninherits = \"core:b\"\n[b]\ninherits = \"core:a\""), "from itself"));
    VF_CHECK(t, has(errors_of("[a]\ndefault = { axis = \"y\" }"), "unknown property 'axis'"));
    VF_CHECK(t, has(errors_of("[a]\nproperties = { p = [1, 1] }"), "is repeated"));
    VF_CHECK(t, has(errors_of("[air]"), "built into the engine"));
    VF_CHECK(t, has(errors_of("", "name = \"core\"\ndepends = [\"x\"]"), "'x', which is not loaded"));
    VF_CHECK(t, has(errors_of("", "version = \"1\""), "missing 'name'"));
    VF_CHECK(t, errors_of("[a]\nx = 1\n[b]\ny = 1").size() == 2); // all errors, not the first

    t.begin("world: state limit");
    std::string many = "[a]\nproperties = { ";
    for (const char* p : {"a", "b", "c", "d", "e"}) {
        many += std::string(p) + " = [0,1,2,3,4,5,6,7,8,9], ";
    }
    many.resize(many.size() - 2);
    VF_CHECK(t, has(errors_of(many + " }"), "more than 65536 states"));
}

ChannelDesc channel(const char* name, u32 bits, ChannelStorage storage, u32 def = 0) {
    ChannelDesc d;
    d.name = name;
    d.bits = bits;
    d.storage = storage;
    d.default_value = def;
    return d;
}

void channel_tests(test::Runner& t) {
    t.begin("world: channel registry");
    ChannelRegistry reg;
    ChannelId id = 0, again = 0;
    std::string error;
    VF_CHECK(t, reg.count() == 1 && reg.find("core:blocks", &id) && id == kBlocks);
    VF_CHECK(t, reg.add(channel("game:mark", 8, ChannelStorage::Sparse), &id, &error) && id == 1);
    VF_CHECK(t, reg.add(channel("game:mark", 8, ChannelStorage::Sparse), &again, &error) && again == id);
    VF_CHECK(t, !reg.add(channel("game:mark", 16, ChannelStorage::Sparse), &id, &error));
    VF_CHECK(t, !reg.add(channel("mark", 8, ChannelStorage::Sparse), &id, &error));
    VF_CHECK(t, !reg.add(channel("game:a", 3, ChannelStorage::Paletted), &id, &error));
    VF_CHECK(t, !reg.add(channel("game:a", 32, ChannelStorage::Paletted), &id, &error));
    VF_CHECK(t, !reg.add(channel("game:a", 4, ChannelStorage::Dense), &id, &error));
    VF_CHECK(t, !reg.add(channel("game:a", 8, ChannelStorage::Bitset), &id, &error));
    VF_CHECK(t, !reg.add(channel("game:a", 4, ChannelStorage::Sparse, 16), &id, &error));
    VF_CHECK(t, reg.count() == 2);

    t.begin("world: every channel storage against a reference");
    const ChannelDesc descs[] = {channel("t:pal", 16, ChannelStorage::Paletted, 3),
                                 channel("t:d8", 8, ChannelStorage::Dense, 7),
                                 channel("t:d16", 16, ChannelStorage::Dense),
                                 channel("t:d32", 32, ChannelStorage::Dense, 0xFFFFFFFF),
                                 channel("t:sp", 32, ChannelStorage::Sparse, 5),
                                 channel("t:bit", 1, ChannelStorage::Bitset, 1)};
    std::vector<u16> scratch(voxel::kBrickVolume);
    for (const ChannelDesc& d : descs) {
        ChannelData data(d), other(d);
        std::vector<u32> ref(voxel::kBrickVolume, d.default_value);
        Lcg rng{d.bits + 11u};
        bool same = data.is_default();
        for (u32 step = 0; step < 6; ++step) {
            for (u32 k = 0; k < 400; ++k) {
                const u32 idx = rng.next() % voxel::kBrickVolume;
                const u32 v = k % 5 == 0 ? d.default_value : rng.next() % 200 & d.max_value();
                same = same && data.exchange(idx, v) == ref[idx];
                ref[idx] = v;
            }
            const auto lo = [&] { return static_cast<u8>(rng.next() % 16); };
            const auto hi = [&] { return static_cast<u8>(16 + rng.next() % 8); };
            const voxel::LocalBox box{lo(), lo(), lo(), hi(), hi(), hi()};
            const u32 v = step % 2 ? d.default_value : 1u;
            data.fill(box, v);
            for (u32 y = box.y0; y <= box.y1; ++y) {
                for (u32 z = box.z0; z <= box.z1; ++z) {
                    for (u32 x = box.x0; x <= box.x1; ++x) {
                        ref[voxel::local_index(x, y, z)] = v;
                    }
                }
            }
            for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
                same = same && data.get(i) == ref[i];
            }
        }
        VF_CHECK(t, same);
        // The hash depends on values only: rebuild in reverse order.
        for (u32 i = voxel::kBrickVolume; i-- > 0;) {
            (void)other.exchange(i, ref[i]);
        }
        VF_CHECK(t, data.hash(1, scratch.data()) == other.hash(1, scratch.data()));
        (void)other.exchange(9, ref[9] ^ 1u);
        VF_CHECK(t, data.hash(1, scratch.data()) != other.hash(1, scratch.data()));
        VF_CHECK(t, !data.is_default());
        data.fill({0, 0, 0, 31, 31, 31}, d.default_value);
        VF_CHECK(t, data.is_default());
    }
}

void chunk_tests(test::Runner& t) {
    ChannelRegistry reg;
    std::string error;
    ChannelId mark = 0, cache = 0;
    ChannelDesc derived = channel("game:cache", 8, ChannelStorage::Dense);
    derived.derived = true;
    VF_CHECK(t, reg.add(channel("game:mark", 8, ChannelStorage::Sparse, 2), &mark, &error));
    VF_CHECK(t, reg.add(derived, &cache, &error));

    t.begin("world: chunk handles and limits");
    {
        VoxelWorld w(reg, {-64, 63});
        const ChunkHandle a = w.create_chunk({0, 0, 0});
        VF_CHECK(t, a.valid() && w.create_chunk({0, 0, 0}) == a && w.chunk_count() == 1);
        VF_CHECK(t, w.remove_chunk(a) && !w.remove_chunk(a) && !w.resolve(a));
        const ChunkHandle b = w.create_chunk({1, 0, 0}); // reuses the slot
        VF_CHECK(t,
                 b.slot == a.slot && !(b == a) && !w.resolve(a) && w.resolve(b)->coord() == (IVec3{1, 0, 0}));
        VF_CHECK(t, !w.resolve(ChunkHandle{}) && !w.resolve(ChunkHandle{99, 1}));
        VF_CHECK(t, !w.create_chunk({0, 2, 0}).valid() && !w.create_chunk({0, -3, 0}).valid());
        VF_CHECK(t, !w.create_chunk({1 << 20, 0, 0}).valid() && !w.create_chunk({0, 0, INT32_MIN}).valid());
        VF_CHECK(t, !w.find_chunk({1 + (1 << 21), 0, 0}).valid()); // no key wrap-around
        VF_CHECK(t, w.in_world({5, -64, 5}) && !w.in_world({5, -65, 5}) && !w.in_world({1 << 25, 0, 0}));
        u32 v = 9;
        VF_CHECK(t, !w.get({0, 0, 0}, kBlocks, &v) && v == 9 && !w.set({0, 0, 0}, kBlocks, 1));
    }

    t.begin("world: edits across chunks against a reference");
    {
        VoxelWorld w(reg), w2(reg);
        for (i32 y = -1; y <= 0; ++y) {
            for (i32 z = -1; z <= 0; ++z) {
                for (i32 x = -1; x <= 0; ++x) {
                    (void)w.create_chunk({x, y, z});
                    (void)w2.create_chunk({-1 - x, -1 - y, -1 - z}); // another load order
                }
            }
        }
        const IBox all{{-32, -32, -32}, {31, 31, 31}};
        const u64 empty_hash = w.hash();
        const usize empty_bytes = w.memory_bytes();
        VF_CHECK(t, empty_hash == VoxelWorld(reg).hash()); // default chunks do not count
        std::vector<u32> ref(static_cast<usize>(all.volume()), 0), got(ref.size());
        const auto at = [](IVec3 p) {
            return static_cast<usize>((p.y + 32) * 4096 + (p.z + 32) * 64 + (p.x + 32));
        };
        const IBox boxes[] = {
            {{-20, -5, -8}, {10, 12, 3}}, {{-32, -32, -32}, {-1, -1, -1}}, {{-3, -3, -3}, {2, 2, 2}}};
        const u32 values[] = {4, 7, 0};
        for (u32 i = 0; i < 3; ++i) {
            VF_CHECK(t, w.fill_box(boxes[i], kBlocks, values[i]));
            for (i32 y = boxes[i].min.y; y <= boxes[i].max.y; ++y) {
                for (i32 z = boxes[i].min.z; z <= boxes[i].max.z; ++z) {
                    for (i32 x = boxes[i].min.x; x <= boxes[i].max.x; ++x) {
                        ref[at({x, y, z})] = values[i];
                    }
                }
            }
        }
        u32 old = 0;
        VF_CHECK(t, w.set({-20, 0, 0}, kBlocks, 300, &old) && old == 4);
        ref[at({-20, 0, 0})] = 300;
        VF_CHECK(t, w.read_box(all, kBlocks, got.data()) && got == ref);
        // The same voxels written one by one, in another order.
        for (i32 i = 31; i >= -32; --i) {
            for (i32 z = -32; z < 32; ++z) {
                for (i32 x = -32; x < 32; ++x) {
                    (void)w2.set({x, i, z}, kBlocks, ref[at({x, i, z})]);
                }
            }
        }
        VF_CHECK(t, w.hash() == w2.hash() && w.hash() != empty_hash);

        const u64 before = w.hash();
        VF_CHECK(t, w.set({1, 1, 1}, cache, 5) && w.hash() == before); // derived: not in the hash
        VF_CHECK(t, w.set({1, 1, 1}, mark, 5) && w.hash() != before);
        VF_CHECK(t, w.set({1, 1, 1}, mark, 2) && w.hash() == before);
        VF_CHECK(t, w.set({1, 1, 1}, cache, 0) && w.fill_box(all, kBlocks, kAir));
        VF_CHECK(t, w.hash() == empty_hash);
        VF_CHECK(t, w.memory_bytes() < empty_bytes + 8 * 64); // storage is released, not just zeroed

        u32 edge[2] = {9, 9};
        VF_CHECK(t, !w.read_box({{31, 0, 0}, {32, 0, 0}}, mark, edge) && edge[0] == 2 && edge[1] == 2);
        VF_CHECK(t, !w.fill_box({{31, 0, 0}, {32, 0, 0}}, kBlocks, 1));
        VF_CHECK(t, w.get({31, 0, 0}, kBlocks, &old) && old == 1);
    }
}

} // namespace

void run_world_tests(test::Runner& t) {
    registry_tests(t);
    channel_tests(t);
    chunk_tests(t);
}

// Native tests of what the world's picture is made of (phase 5a): light, changed chunks, lids of the
// height cut, textures and models of voxel types, neighbour rules in the world.
#include "app/engine.h"
#include "app/stand_game.h"
#include "blocks/world_blocks.h"
#include "render/world_meshes.h"
#include "render/world_textures.h"
#include "test.h"
#include "voxel/volume.h"
#include "world/light.h"
#include "world/light_probe.h"

#include <algorithm>
#include <format>
#include <memory>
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

VoxelType type(const char* name, u8 flags, u8 filter, u8 r = 0, u8 g = 0, u8 b = 0) {
    VoxelType t;
    t.name = name;
    t.flags = flags;
    t.light_filter = filter;
    t.light[0] = r, t.light[1] = g, t.light[2] = b;
    return t;
}

// 3 x 3 x 3 chunks against a relaxation that knows nothing of regions, roofs and queues.
void light_matches_reference(test::Runner& t) {
    t.begin("light: flood fill equals a naive relaxation, sky and colours");
    constexpr i32 n = 96;
    const auto at = [](i32 x, i32 y, i32 z) { return static_cast<usize>(x + n * (z + n * y)); };
    VoxelRegistry reg;
    std::string error;
    VF_CHECK(t, reg.build({type("t:glass", kVoxelSolid | kVoxelFullCube, 0), type("t:lamp", 7, 15, 15, 9, 0),
                           type("t:leaves", kVoxelSolid | kVoxelFullCube, 2), type("t:moss", 0, 0, 0, 5, 12),
                           type("t:stone", 7, 15)},
                          &error));
    const auto id = [&](const char* name) { return reg.find_type(name)->default_state; };
    const u16 states[] = {id("t:glass"), id("t:lamp"), id("t:leaves"), id("t:moss"), id("t:stone")};
    const std::vector<LightTraits> traits = light_traits(reg);
    LightScratch scratch;
    std::vector<u16> out(kLightSide * kLightSide * kLightSide);
    for (u32 round = 0; round < 4; ++round) {
        Lcg rng{round + 5};
        std::vector<u16> vox(usize{n} * n * n, 0);
        const u32 boxes = round == 0 ? 0 : 60 * round;
        for (u32 i = 0; i < boxes; ++i) {
            const i32 p[3] = {static_cast<i32>(rng.next() % n), static_cast<i32>(rng.next() % n),
                              static_cast<i32>(rng.next() % n)};
            const u16 s = states[rng.next() % 5];
            const i32 size = s == states[1] || s == states[3] ? 1 : 4 + static_cast<i32>(rng.next() % 24);
            const i32 h = std::min(size, 4);
            for (i32 y = p[1]; y < std::min(n, p[1] + h); ++y) {
                for (i32 z = p[2]; z < std::min(n, p[2] + size); ++z) {
                    for (i32 x = p[0]; x < std::min(n, p[0] + size); ++x) {
                        vox[at(x, y, z)] = s;
                    }
                }
            }
        }
        // Reference: channel 0 sky, 1..3 colours; borders are walls far enough from the chunk.
        std::vector<u8> ref[4];
        for (u32 c = 0; c < 4; ++c) {
            ref[c].assign(vox.size(), 0);
            for (i32 z = 0; z < n; ++z) {
                for (i32 x = 0; x < n; ++x) {
                    bool open = true;
                    for (i32 y = n - 1; y >= 0; --y) {
                        const u16 v = vox[at(x, y, z)];
                        open = open && (v == 0 || reg.light_filter(v) == 0);
                        if (c == 0) {
                            ref[c][at(x, y, z)] = open ? 15 : 0;
                        } else {
                            ref[c][at(x, y, z)] = v == 0 ? u8{0} : reg.type_of(v).light[c - 1];
                        }
                    }
                }
            }
            for (bool changed = true; changed;) {
                changed = false;
                for (i32 y = 1; y < n - 1; ++y) {
                    for (i32 z = 1; z < n - 1; ++z) {
                        for (i32 x = 1; x < n - 1; ++x) {
                            const u16 v = vox[at(x, y, z)];
                            const i32 cost = v == 0 ? 1 : std::max<i32>(1, reg.light_filter(v));
                            if (cost >= 15) {
                                continue;
                            }
                            const usize i = at(x, y, z);
                            const i32 best = std::max({ref[c][i + 1], ref[c][i - 1], ref[c][i + n],
                                                       ref[c][i - n], ref[c][i + n * n], ref[c][i - n * n]}) -
                                             cost;
                            if (best > ref[c][i]) {
                                ref[c][i] = static_cast<u8>(best);
                                changed = true;
                            }
                        }
                    }
                }
            }
        }
        std::vector<std::unique_ptr<voxel::Brick>> bricks;
        const voxel::Brick* around[27];
        std::vector<u16> values(voxel::kBrickVolume);
        for (i32 i = 0; i < 27; ++i) {
            for (u32 k = 0; k < voxel::kBrickVolume; ++k) {
                values[k] =
                    vox[at(static_cast<i32>(k & 31) + i % 3 * 32, static_cast<i32>(k >> 10) + i / 9 * 32,
                           static_cast<i32>(k >> 5 & 31) + i / 3 % 3 * 32)];
            }
            bricks.push_back(std::make_unique<voxel::Brick>());
            bricks.back()->assign(values.data());
            around[i] = bricks.back()->empty() ? nullptr : bricks.back().get();
        }
        std::vector<i32> roof(4096, -16);
        for (i32 z = 0; z < 64; ++z) {
            for (i32 x = 0; x < 64; ++x) {
                for (i32 y = 16; y < n; ++y) {
                    const u16 v = vox[at(x + 16, y, z + 16)];
                    if (v != 0 && reg.light_filter(v) != 0) {
                        roof[static_cast<usize>(z * 64 + x)] = y + 1 - 32;
                    }
                }
            }
        }
        const bool uniform = compute_light(around, roof.data(), traits, &scratch, out.data());
        VF_CHECK(t, uniform == (round == 0));
        u32 wrong = 0;
        for (i32 y = 0; y < 32; ++y) {
            for (i32 z = 0; z < 32; ++z) {
                for (i32 x = 0; x < 32; ++x) {
                    const usize i = at(x + 32, y + 32, z + 32);
                    const u16 want =
                        static_cast<u16>(ref[0][i] | ref[1][i] << 4 | ref[2][i] << 8 | ref[3][i] << 12);
                    wrong += (uniform ? out[0] : out[light_index(x, y, z)]) != want;
                }
            }
        }
        VF_CHECK(t, wrong == 0);

        // Voxel by voxel, without the chunk around it: the same.
        ChannelRegistry channels;
        VoxelWorld w{channels};
        std::vector<u32> wide(voxel::kBrickVolume);
        for (i32 i = 0; i < 27; ++i) {
            Chunk* c = w.resolve(w.create_chunk({i % 3, i / 9, i / 3 % 3}));
            if (around[i]) {
                around[i]->decode(values.data());
                std::copy(values.begin(), values.end(), wide.begin());
                c->assign(channels, kBlocks, wide.data());
            }
        }
        LightProbe probe(w, traits);
        u32 differ = 0;
        for (i32 k = 0; k < 6000; ++k) {
            const i32 x = static_cast<i32>(rng.next() % 32), y = static_cast<i32>(rng.next() % 32),
                      z = static_cast<i32>(rng.next() % 32);
            u8 l[4];
            differ += !probe.read({x + 32, y + 32, z + 32}, l);
            const u16 want = uniform ? out[0] : out[light_index(x, y, z)];
            differ += static_cast<u16>(l[0] | l[1] << 4 | l[2] << 8 | l[3] << 12) != want;
        }
        VF_CHECK(t, differ == 0);
        u8 l[4] = {9, 9, 9, 9};
        VF_CHECK(t, !probe.read({-1, 0, 0}, l) && l[0] == 0 && l[3] == 0); // not loaded
    }
}

void changed_chunks(test::Runner& t) {
    t.begin("world: changed chunks are told once, with the neighbours a change touches");
    ChannelRegistry channels;
    VoxelWorld w{channels};
    std::vector<VoxelWorld::ChunkChange> c;
    const ChunkHandle a = w.create_chunk({0, 0, 0});
    VF_CHECK(t, w.take_changes(&c) && c.empty()); // the first look: everything
    VF_CHECK(t, !w.take_changes(&c) && c.empty());
    EditBuffer edits;
    EditApplier applier;
    const EditBuffer* list[] = {&edits};
    const VoxelEdit corner{{0, 5, 31}, kBlocks, 1};
    edits.add(&corner, 1);
    (void)applier.apply(w, list, {}, nullptr);
    VF_CHECK(t, !w.take_changes(&c) && c.size() == 1 && c[0].key == voxel::brick_key({0, 0, 0}));
    const u32 want = 1u << 13 | 1u << 12 | 1u << 16 | 1u << 15;
    VF_CHECK(t, c.size() == 1 && (c[0].lit & want) == want && (c[0].lit >> 4 & 1) != 0 &&
                    (c[0].lit >> 22 & 1) == 0);
    // This chunk, the one to the west, to the south and the diagonal one; none above or below.
    VF_CHECK(t, c.size() == 1 && c[0].near == want);
    (void)applier.apply(w, list, {}, nullptr);
    VF_CHECK(t, !w.take_changes(&c) && c.empty()); // the same value again
    (void)w.set({3, 3, 3}, kBlocks, 2);
    VF_CHECK(t, !w.take_changes(&c) && c.size() == 1 && c[0].near == 1u << 13);
    w.park_chunk(a);
    VF_CHECK(t, !w.take_changes(&c) && c.size() == 1);
    VF_CHECK(t, w.unpark_chunk({0, 0, 0}) && !w.take_changes(&c) && c.size() == 1);
    VF_CHECK(t, w.remove_chunk(w.find_chunk({0, 0, 0})) && !w.take_changes(&c) && c.size() == 1);
}

void lids(test::Runner& t) {
    t.begin("cut: lids cover exactly the hidden top faces");
    std::vector<u64> glass(1024, 0);
    glass[0] = 1u << 3; // state 3 is see-through
    Lcg rng{3};
    for (u32 round = 0; round < 20; ++round) {
        u16 at[1024], above[1024];
        for (u32 i = 0; i < 1024; ++i) {
            at[i] = static_cast<u16>(rng.next() % (round < 10 ? 2 : 4));
            above[i] = static_cast<u16>(rng.next() % 8 == 0 ? 0 : round % 4);
        }
        std::vector<mesh::Quad> quads;
        render::mesh_lid(at, above, 7, glass.data(), &quads);
        std::vector<i32> cover(1024, 0);
        u32 wrong = 0;
        for (const mesh::Quad& q : quads) {
            const u32 x = q.a & 31, z = q.a >> 10 & 31, w = (q.a >> 15 & 31) + 1, h = (q.a >> 20 & 31) + 1;
            wrong += (q.a >> 5 & 31) != 7 || (q.a >> 25) != mesh::kPosY;
            for (u32 k = 0; k < w * h; ++k) {
                const u32 i = (z + k / w) * 32 + x + k % w;
                ++cover[i];
                wrong += at[i] != q.b;
            }
        }
        for (u32 i = 0; i < 1024; ++i) {
            const bool hidden = at[i] != 0 && above[i] != 0 && (at[i] == 3 || above[i] != 3);
            wrong += cover[i] != (hidden ? 1 : 0);
        }
        VF_CHECK(t, wrong == 0);
    }
}

ContentPack pack_of(const char* voxels) {
    ContentPack p;
    p.manifest = {"t/pack.toml", "name = \"t\"\n"};
    p.voxels.push_back({"t/voxels/a.toml", voxels});
    p.dir = "examples/content/nature";
    p.textures = {"log_side", "log_top", "stone_1", "stone_2"};
    return p;
}

void textures(test::Runner& t) {
    t.begin("content: textures, colours and rules of voxel types");
    const ContentPack good = pack_of(R"(
[rock]
textures = ["stone_1", "stone_2"]
texture_rotates = true
[log]
textures = { all = "log_side", up = "t:log_top", down = "log_top" }
texture_axis = "axis"
properties = { axis = ["x", "y", "z"] }
[plain]
color = "#ff8000"
)");
    VoxelRegistry reg;
    std::vector<std::string> errors, warnings;
    VF_CHECK(t, load_voxel_types(std::span(&good, 1), &reg, &errors));
    blocks::WorldBlocks blocks;
    VF_CHECK(t,
             blocks.load(std::span(&good, 1), reg, &errors) && !blocks.has_rules() && !blocks.has_models());
    const render::WorldLooks looks = render::build_looks(reg, blocks, &warnings);
    VF_CHECK(t, warnings.empty() && looks.layers == 4 && looks.size == 16);
    VF_CHECK(t, looks.texels.size() == usize{4} * (256 + 64 + 16 + 4 + 1));
    VF_CHECK(t, looks.states.size() == reg.state_count());
    const auto look = [&](const char* name) {
        VoxelState s = 0;
        std::string error;
        VF_CHECK(t, reg.find_state(name, &s, &error));
        return looks.states[s];
    };
    VF_CHECK(t,
             (look("t:rock").face[0] >> 16 & 255) == 2 && (look("t:rock").face[0] & render::kLookTurns) != 0);
    VF_CHECK(t,
             look("t:plain").color == 0xFF0080FFu && (look("t:plain").face[2] & 0xFFFF) == render::kNoLayer);
    const render::StateLook y = look("t:log[axis=y]"), x = look("t:log[axis=x]"), z = look("t:log[axis=z]");
    const u32 top = y.face[2] & 0xFFFF, side = y.face[0] & 0xFFFF;
    VF_CHECK(t, top != side && (y.face[3] & 0xFFFF) == top && (y.face[4] & 0xFFFF) == side);
    VF_CHECK(t, (x.face[0] & 0xFFFF) == top && (x.face[1] & 0xFFFF) == top && (x.face[2] & 0xFFFF) == side);
    VF_CHECK(t, (z.face[4] & 0xFFFF) == top && (z.face[5] & 0xFFFF) == top && (z.face[2] & 0xFFFF) == side);

    const std::pair<const char*, const char*> bad[] = {
        {"[a]\ntextures = \"nope\"", "no file textures/nope.png"},
        {"[a]\ntextures = \"other:log_top\"", "does not list 'other'"},
        {"[a]\ntextures = { left = \"log_top\" }", "unknown side 'left'"},
        {"[a]\ntextures = []", "1..16"},
        {"[a]\ncolor = \"red\"", "#rrggbb"},
        {"[a]\ntexture_axis = \"axis\"", "unknown property 'axis'"},
        {"[a]\nrules = [{ kind = \"pair\" }]", "bad key 'kind'"},
        {"[a]\ntag_sides = [\"up\"]", "'tag_sides' lists"},
    };
    for (const auto& [text, want] : bad) {
        const ContentPack p = pack_of(text);
        errors.clear();
        VoxelRegistry r;
        VF_CHECK(t, !load_voxel_types(std::span(&p, 1), &r, &errors) && !errors.empty() &&
                        errors[0].find(want) != std::string::npos);
    }
    const std::pair<const char*, const char*> bad_rules[] = {
        {"[a]\nrules = [{ type = \"glue\" }]", "unknown rule 'glue'"},
        {"[a]\nrules = [{ type = \"pair\", property = \"half\" }]", "unknown property 'half'"},
        {"[a]\nrules = [{ type = \"connect_sides\" }]", "north, east, south, west"},
    };
    for (const auto& [text, want] : bad_rules) {
        const ContentPack p = pack_of(text);
        errors.clear();
        VoxelRegistry r;
        VF_CHECK(t, load_voxel_types(std::span(&p, 1), &r, &errors) &&
                        !blocks.load(std::span(&p, 1), r, &errors) && !errors.empty() &&
                        errors[0].find(want) != std::string::npos);
    }
}

// A pole on a plate in a pack of its own: what nobody can see has no face.
void hidden_faces(test::Runner& t) {
    t.begin("content: faces buried in other boxes of a model are left out");
    const auto faces = [&](const char* texture, const char* turn) {
        ContentPack p = pack_of("[pole]\nfull_cube = false\nopaque = false\n");
        p.models.push_back({"examples/content/nature/models/pole.toml", std::format(R"(texture_size = [16, 16]
[textures]
a = "../textures/{0}.png"
[[element]]
name = "plate"
from = [2, 0, 2]
to = [14, 4, 14]
faces = {{ all = {{ texture = "#a" }} }}
[[element]]
name = "pole"
from = [6, 4, 6]
to = [10, 16, 10]
faces = {{ all = {{ texture = "#a" }} }}
{1})",
                                                                                    texture, turn)});
        VoxelRegistry reg;
        std::vector<std::string> errors;
        blocks::WorldBlocks b;
        VoxelState s = 0;
        std::string error;
        VF_CHECK(t, load_voxel_types(std::span(&p, 1), &reg, &errors) &&
                        b.load(std::span(&p, 1), reg, &errors) && reg.find_state("t:pole", &s, &error));
        const auto quads = b.quads(s);
        return std::vector<blocks::WorldQuad>(quads.begin(), quads.end());
    };
    // The bottom of the pole stands on the plate; the plate's top is only partly covered and stays.
    const auto quads = faces("stone_1", "");
    VF_CHECK(t, quads.size() == 11);
    for (const blocks::WorldQuad& q : quads) {
        const bool under = q.face == mesh::kNegY, over = q.face == mesh::kPosY && q.corner[1] == 1;
        VF_CHECK(t, q.side == q.face && q.cull == (under || over ? q.face : 6));
    }
    // A turned box hides nothing and is seen from anywhere.
    const auto turned = faces("stone_1", "rotation = { angles = [0, 45, 0], origin = [8, 8, 8] }");
    VF_CHECK(t, turned.size() == 12 &&
                    std::count_if(turned.begin(), turned.end(), [](const blocks::WorldQuad& q) {
                        return q.side == 6 && q.cull == 6;
                    }) == 6);
}

// Random blocks of the example pack: afterwards no rule has anything left to say, whatever the threads.
void rules_in_world(test::Runner& t) {
    t.begin("world: neighbour rules settle after edits, the same on 1 and 4 threads");
    u64 hashes[2] = {};
    for (u32 run = 0; run < 2; ++run) {
        auto e = std::make_unique<VfEngine>();
        e->jobs.start(run == 0 ? 1 : 4);
        const std::string packs[] = {"examples/content/nature"};
        VF_CHECK(t, load_voxel_content(*e, packs));
        VoxelRuntime& v = e->voxels;
        VF_CHECK(t, v.blocks.has_rules() && v.blocks.has_models() && v.blocks.warnings().empty());
        for (i32 i = 0; i < 8; ++i) {
            (void)v.world.create_chunk({i & 1, i >> 2, i >> 1 & 1});
        }
        const auto id = [&](const char* name) {
            VoxelState s = 0;
            std::string error;
            VF_CHECK(t, v.registry.find_state(name, &s, &error));
            return u32{s};
        };
        const auto edit = [&](const std::vector<VoxelEdit>& list) {
            EditBuffer b;
            b.add(list.data(), static_cast<u32>(list.size()));
            const EditBuffer* bufs[] = {&b};
            return apply_voxel_edits(*e, bufs);
        };
        const auto name_at = [&](IVec3 p) {
            u32 s = 0;
            (void)v.world.get(p, kBlocks, &s);
            return v.registry.state_name(s);
        };
        const u32 fence = id("nature:oak_fence"), stone = id("nature:stone");
        const EditStats st = edit(
            {{{10, 10, 10}, kBlocks, fence}, {{11, 10, 10}, kBlocks, fence}, {{10, 10, 11}, kBlocks, stone}});
        VF_CHECK(t, st.changed == 3 && st.settled == 2);
        VF_CHECK(t, name_at({10, 10, 10}) == "nature:oak_fence[east=true,north=false,south=true,west=false]");
        (void)edit({{{11, 10, 10}, kBlocks, 0}});
        VF_CHECK(t,
                 name_at({10, 10, 10}) == "nature:oak_fence[east=false,north=false,south=true,west=false]");
        // A door loses its other half; across the border of chunks too.
        (void)edit({{{5, 31, 5}, kBlocks, id("nature:oak_door[half=lower]")},
                    {{5, 32, 5}, kBlocks, id("nature:oak_door[half=upper]")}});
        VF_CHECK(t, name_at({5, 32, 5}).find("half=upper") != std::string::npos);
        (void)edit({{{5, 31, 5}, kBlocks, 0}});
        VF_CHECK(t, name_at({5, 32, 5}) == "core:air");
        // At the edge of what is loaded a fence keeps its state.
        (void)edit({{{0, 3, 3}, kBlocks, id("nature:oak_fence[west=true]")}});
        VF_CHECK(t, name_at({0, 3, 3}).find("west=true") != std::string::npos);

        Lcg rng{77};
        std::vector<u32> pool = {stone, 0};
        for (const VoxelType& type : v.registry.types()) {
            if (type.name.starts_with("nature:oak_")) {
                for (u32 k = 0; k < 6; ++k) {
                    pool.push_back(type.first_state + rng.next() % type.state_count);
                }
            }
        }
        for (u32 round = 0; round < 6; ++round) {
            std::vector<VoxelEdit> list;
            for (u32 i = 0; i < 1500; ++i) {
                const IVec3 p{24 + static_cast<i32>(rng.next() % 14), 26 + static_cast<i32>(rng.next() % 12),
                              24 + static_cast<i32>(rng.next() % 14)};
                list.push_back({p, kBlocks, pool[rng.next() % pool.size()]});
            }
            (void)edit(list);
        }
        u32 unsettled = 0, ruled = 0;
        for (i32 y = 24; y < 40; ++y) {
            for (i32 z = 22; z < 40; ++z) {
                for (i32 x = 22; x < 40; ++x) {
                    const auto cell = [&](IVec3 p) {
                        u32 s = 0;
                        (void)v.world.get(p, kBlocks, &s);
                        return v.blocks.cell(s);
                    };
                    const blocks::Cell self = cell({x, y, z});
                    blocks::Cell near[6];
                    for (u32 d = 0; d < 6; ++d) {
                        near[d] = cell(IVec3{x, y, z} + blocks::kDirVec[d]);
                    }
                    u32 state = 0;
                    if (self.type && !self.type->rules.empty()) {
                        ++ruled;
                        unsettled += blocks::apply_rules(self, near, &state) != blocks::Outcome::Same;
                    }
                }
            }
        }
        VF_CHECK(t, ruled > 300 && unsettled == 0);
        std::vector<u32> all(usize{64} * 64 * 64);
        (void)v.world.read_box({{0, 0, 0}, {63, 63, 63}}, kBlocks, all.data());
        for (const u32 s : all) {
            hashes[run] = hashes[run] * 1099511628211ull ^ s;
        }
        // Geometry: a slab covers its floor and hides behind a block under it.
        const u32 slab = id("nature:oak_slab");
        const auto quads = v.blocks.quads(slab);
        VF_CHECK(t, quads.size() == 6 &&
                        v.blocks.cell(slab).type->states[v.blocks.cell(slab).state].full_faces ==
                            1u << blocks::Down);
        VF_CHECK(t, std::any_of(quads.begin(), quads.end(), [](const blocks::WorldQuad& q) {
                     return q.face == 3 && q.cull == 3 && q.corner[1] == 0;
                 }));
    }
    VF_CHECK(t, hashes[0] == hashes[1]);
}

// Every state of every shape must be the same block in the world of the stand, with its pictures.
void stand_in_game(test::Runner& t) {
    t.begin("stand: as in the game every state is the same block with pictures");
    auto e = std::make_unique<VfEngine>();
    e->jobs.start(2);
    BlocksRuntime& b = e->blocks;
    std::string error;
    VF_CHECK(t, b.library.init(&error));
    for (const char* name : {"oak", "pine"}) { // the same types in two families
        blocks::Family f;
        f.name = name;
        f.material.push_back({"main", "planks", name[0] == 'o' ? "#b08650" : "#604020", "", ""});
        for (const char* shape : {"block", "slab", "stairs", "fence", "gate", "wall", "door", "column"}) {
            f.members.emplace_back();
            f.members.back().shape = shape;
        }
        VF_CHECK(t, b.library.put_family(std::move(f), false, &error));
    }
    b.open = true;
    b.bench.reset({48, 16, 48});
    std::vector<std::pair<IVec3, std::string>> placed;
    b.bench.begin();
    i32 n = 0;
    for (const auto& f : b.library.families()) {
        for (const auto& type : f->blocks.types) {
            for (u32 s = 0; s < type->states.size(); ++s, ++n) {
                const IVec3 p{n % 48, n / 48 % 8 * 2, n / 384};
                VF_CHECK(t, p.z < 48 && b.bench.place(p, *f, {type.get(), s}, &error));
            }
        }
    }
    (void)b.bench.commit(true);
    StandGame* g = sync_stand_game(*e);
    VF_CHECK(t, g != nullptr && g->blocks.warnings().empty());
    if (!g) {
        return;
    }
    std::vector<std::string> warnings;
    const render::WorldLooks looks = render::build_looks(g->registry, g->blocks, &warnings, &g->images);
    VF_CHECK(t, warnings.empty() && looks.layers >= 2);
    const auto compare = [&] {
        u32 wrong = 0, seen = 0;
        for (usize i = 0; i < b.bench.cells().size(); ++i) {
            const u16 id = b.bench.cells()[i];
            u32 state = 0;
            (void)g->world.get(b.bench.pos(i), kBlocks, &state);
            if (id == 0) {
                wrong += state != 0;
                continue;
            }
            ++seen;
            const std::string want = b.bench.name(id), have = g->registry.state_name(state);
            const bool oak = want.starts_with("oak:");
            wrong += have != (oak ? "f0:" : "f1:") + want.substr(want.find(':') + 1);
            const bool cube = b.bench.cell(id).type->states[b.bench.cell(id).state].full_faces == 0x3F;
            wrong += !cube && !g->blocks.has_model(state); // a full state may belong to a type with a model
        }
        VF_CHECK(t, wrong == 0);
        return seen;
    };
    const u32 before = compare();
    VF_CHECK(t, before > 400);
    // An edit reaches the same world; a changed family makes a new one.
    b.bench.begin();
    b.bench.erase({0, 0, 0});
    VF_CHECK(t, b.bench.commit(true) > 0 && sync_stand_game(*e) == g && compare() < before);
    const u32 epoch = g->epoch;
    VF_CHECK(t, b.library.put_family(b.library.families()[0]->source, true, &error));
    g = sync_stand_game(*e);
    VF_CHECK(t, g && g->epoch == epoch + 1);
    VF_CHECK(t, b.library.remove_family("pine"));
    g = sync_stand_game(*e);
    u32 lost = 0;
    for (usize i = 0; g && i < b.bench.cells().size(); ++i) {
        u32 state = 0;
        (void)g->world.get(b.bench.pos(i), kBlocks, &state);
        lost += state == g->missing;
    }
    VF_CHECK(t, lost > 200); // shown, in magenta
}

} // namespace

void run_world_view_tests(test::Runner& t) {
    light_matches_reference(t);
    changed_chunks(t);
    lids(t);
    textures(t);
    hidden_faces(t);
    rules_in_world(t);
    stand_in_game(t);
}

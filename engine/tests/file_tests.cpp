// Native tests of model files: .vfmodel round trip and byte-identical saves, validation of bad
// files, .vox import/export round trip and scene transforms, history-independent brick encoding.
#include "core/bytes.h"
#include "core/compress.h"
#include "model/file.h"
#include "model/ops.h"
#include "model/recipe.h"
#include "model/vox.h"
#include "platform/platform.h"
#include "test.h"
#include "voxel/brick_io.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <yyjson.h>

using namespace vf;
using namespace vf::model;

namespace {

// A model with several parts, colours of every kind and bricks of every storage mode.
Model sample_model() {
    Model m = Model::make_default("robot \"mk2\"");
    m.voxel_size = 0.1f;
    m.palette[3].material = Material::Metal;
    m.palette[3].roughness = 0.25f;
    m.palette[4].material = Material::Emissive;
    m.palette[4].emission = 2.5f;
    PaletteEntry glass{10, 200, 255, 128, Material::Glass, 0.1f, 0.0f, ""};
    m.palette.push_back(glass);
    Part& body = m.parts.front();
    fill_box(body.volume, {{0, 0, 0}, {40, 20, 10}}, EditMode::Add, 1); // uniform bricks and paletted edges
    for (i32 i = 0; i < 300; ++i) {
        body.volume.set({i % 31, 25 + i / 31, 3}, static_cast<u16>(1 + i % 20)); // 8-bit paletted
    }
    body.volume.set({-5, -7, -9}, static_cast<u16>(m.palette.size() - 1));
    Part arm;
    arm.id = m.next_part_id++;
    arm.name = "arm.left";
    arm.parent = body.id;
    arm.offset = {41, 10, -2};
    arm.locked = true;
    fill_box(arm.volume, {{0, 0, 0}, {3, 12, 3}}, EditMode::Add, 3);
    m.parts.push_back(std::move(arm));
    Part hidden;
    hidden.id = m.next_part_id++;
    hidden.name = "ghost";
    hidden.visible = false;
    m.parts.push_back(std::move(hidden)); // empty part
    return m;
}

void brick_io_tests(test::Runner& t) {
    t.begin("brick_io: every storage mode round trips; corrupt input is rejected");
    {
        std::vector<u16> scratch(voxel::kBrickVolume);
        voxel::Brick bricks[4];
        bricks[0] = voxel::Brick(7);
        bricks[1].set(voxel::local_index(1, 2, 3), 5); // 1-bit
        for (u32 i = 0; i < 200; ++i) {
            bricks[2].set(voxel::local_index(i % 32, i / 32, 0), static_cast<u16>(i + 1)); // 8-bit
        }
        for (u32 i = 0; i < 300; ++i) {
            bricks[3].set(voxel::local_index(i % 32, i / 32, 1), static_cast<u16>(1000 + i)); // raw16
        }
        for (voxel::Brick& b : bricks) {
            ByteWriter w;
            voxel::write_brick(b, w);
            ByteReader r(w.buffer());
            voxel::Brick back;
            std::string err;
            u64 h1 = 0, h2 = 0;
            std::vector<u16> s1(voxel::kBrickVolume), s2(voxel::kBrickVolume);
            VF_CHECK(t, voxel::read_brick(r, &back, scratch.data(), &err) && r.remaining() == 0);
            VF_CHECK(t, back.hash(h1, s1.data()) == b.hash(h2, s2.data()) && back.same_content(b));
            // Truncation anywhere fails cleanly.
            const std::string& buf = w.buffer();
            for (usize cut : {usize{0}, usize{1}, buf.size() / 2, buf.size() - 1}) {
                if (cut >= buf.size()) {
                    continue;
                }
                ByteReader rt(std::string_view(buf).substr(0, cut));
                VF_CHECK(t, !voxel::read_brick(rt, &back, scratch.data(), &err));
            }
        }
        // A palette index outside the palette.
        ByteWriter w;
        w.put<u8>(1);
        w.put<u8>(1);
        w.put<u16>(1); // one entry, but 1-bit indices may say 1
        w.put<u16>(9);
        for (u32 i = 0; i < 512; ++i) {
            w.put<u64>(~u64{0});
        }
        ByteReader r(w.buffer());
        voxel::Brick back;
        std::string err;
        VF_CHECK(t, !voxel::read_brick(r, &back, scratch.data(), &err) &&
                        err.find("outside its palette") != std::string::npos);
    }

    t.begin("compress: zstd round trip, corrupt and oversized frames fail");
    {
        std::string src(100000, 'a');
        for (usize i = 0; i < src.size(); i += 7) {
            src[i] = static_cast<char>('a' + i % 13);
        }
        const std::string z = compress::zstd_compress(src, compress::kLevelDefault);
        std::string back, err;
        VF_CHECK(t, !z.empty() && z.size() < src.size() / 4);
        VF_CHECK(t, compress::zstd_decompress(z, src.size(), &back, &err) && back == src);
        VF_CHECK(t, !compress::zstd_decompress(z, src.size() - 1, &back, &err));
        std::string bad = z;
        bad[bad.size() / 2] ^= 0x5A;
        VF_CHECK(t, !compress::zstd_decompress(bad, src.size(), &back, &err));
        VF_CHECK(t, !compress::zstd_decompress("nope", 100, &back, &err));
    }
}

void vfmodel_tests(test::Runner& t) {
    t.begin("vfmodel: save/open round trip keeps hash, active part and metadata");
    {
        Model m = sample_model();
        for (Part& p : m.parts) {
            p.volume.compact();
        }
        const u64 h = m.hash();
        const std::string text = model_to_toml(m, 2, "robot.vfmodel.bin");
        const std::string bin = model_to_bin(m);
        Model back;
        u32 active = 0;
        std::string err;
        VF_CHECK(t, model_from_files(text, "robot.vfmodel.toml", bin, &back, &active, &err));
        if (!err.empty()) {
            std::fprintf(stderr, "  note: %s\n", err.c_str());
        }
        VF_CHECK(t,
                 back.hash() == h && active == 2 && back.name == m.name && back.voxel_size == m.voxel_size);
        VF_CHECK(t, back.palette.size() == m.palette.size() && back.palette[3].material == Material::Metal &&
                        back.palette[3].roughness == 0.25f && back.palette[4].emission == 2.5f &&
                        back.palette.back().a == 128 && back.palette.back().material == Material::Glass);
        const Part* arm = back.find_part("arm.left");
        VF_CHECK(t, arm && arm->locked && arm->parent == 1 && (arm->offset == IVec3{41, 10, -2}));
        const Part* ghost = back.find_part("ghost");
        VF_CHECK(t, ghost && !ghost->visible && ghost->volume.count() == 0);
        // Saving what was opened gives the same bytes: the files are canonical.
        for (Part& p : back.parts) {
            p.volume.compact();
        }
        VF_CHECK(t, model_to_toml(back, active, "robot.vfmodel.bin") == text && model_to_bin(back) == bin);
    }

    t.begin("vfmodel: equal content in different storage gives identical files");
    {
        Model a = Model::make_default("same"), b = Model::make_default("same");
        fill_box(a.parts[0].volume, {{0, 0, 0}, {33, 33, 33}}, EditMode::Add, 5);
        // b: write voxel by voxel with extra colours on the way, then remove them
        for (i32 x = 0; x <= 33; ++x) {
            for (i32 y = 0; y <= 33; ++y) {
                for (i32 z = 0; z <= 33; ++z) {
                    b.parts[0].volume.set({x, y, z}, static_cast<u16>(1 + (x + y + z) % 30));
                }
            }
        }
        fill_box(b.parts[0].volume, {{0, 0, 0}, {33, 33, 33}}, EditMode::Paint, 5);
        for (Model* m : {&a, &b}) {
            for (Part& p : m->parts) {
                p.volume.compact();
            }
        }
        VF_CHECK(t, a.hash() == b.hash() && model_to_bin(a) == model_to_bin(b) &&
                        model_to_toml(a, 1, "x.vfmodel.bin") == model_to_toml(b, 1, "x.vfmodel.bin"));
    }

    t.begin("vfmodel: bad files give errors with file, line and a hint");
    {
        Model m = sample_model();
        const std::string text = model_to_toml(m, 1, "r.vfmodel.bin");
        const std::string bin = model_to_bin(m);
        struct Case {
            std::string from, to, expect;
        };
        const Case cases[] = {
            {"format = \"vfmodel\"", "format = \"vfmodle\"", "'format' must be \"vfmodel\""},
            {"version = 2", "version = 99", "newer than this engine"},
            {"voxel_size = 0.1", "voxel_size = \"big\"", "'voxel_size' must be a number"},
            {"index = 3,", "index = 4,", "palette indices must go 1, 2, 3"},
            {"index = 1, color = \"#", "index = 1, color = \"white", "is not a colour"},
            {"name = \"arm.left\"", "name = \"ghost\"", "used twice"},
            {"parent = 0", "parent = 2", "its own ancestor"},
            {"locked = true", "lockd = true", "unknown key 'lockd'"},
            {"[[parts]]\nid = 1", "[[parts]]\nid = = 1", "TOML syntax error"},
        };
        for (const Case& c : cases) {
            std::string bad = text;
            const usize at = bad.find(c.from);
            VF_CHECK(t, at != std::string::npos);
            if (at == std::string::npos) {
                std::fprintf(stderr, "  note: %s\n", c.from.c_str());
                continue;
            }
            bad.replace(at, c.from.size(), c.to);
            Model out;
            u32 active = 0;
            std::string err;
            const bool ok = model_from_files(bad, "r.vfmodel.toml", bin, &out, &active, &err);
            VF_CHECK(t, !ok && err.find(c.expect) != std::string::npos && err.starts_with("r.vfmodel.toml"));
            if (ok || err.find(c.expect) == std::string::npos) {
                std::fprintf(stderr, "  note: %s -> %s\n", c.to.c_str(), err.c_str());
            }
        }
        // Voxels file: wrong magic, truncated, voxels of an unknown part.
        Model out;
        u32 active = 0;
        std::string err;
        VF_CHECK(t, !model_from_files(text, "r.vfmodel.toml", "XXXXXXXXXXXX", &out, &active, &err));
        VF_CHECK(
            t, !model_from_files(text, "r.vfmodel.toml", bin.substr(0, bin.size() - 5), &out, &active, &err));
        Model other = sample_model();
        other.parts[0].id = 9;
        other.next_part_id = 10;
        VF_CHECK(t, !model_from_files(text, "r.vfmodel.toml", model_to_bin(other), &out, &active, &err) &&
                        err.find("does not list") != std::string::npos);
    }

    t.begin("vfmodel: save_model/load_model on disk, atomic overwrite");
    {
        const std::string dir = platform::temp_dir() + "vf_file_tests";
        const std::string path = dir + "/sub/robot.vfmodel.toml";
        Model m = sample_model();
        usize tb = 0, bb = 0;
        std::string err;
        VF_CHECK(t, save_model(m, 1, path, &tb, &bb, &err) && tb > 0 && bb > 0);
        VF_CHECK(t, platform::file_exists(path) && platform::file_exists(bin_path_for(path)));
        VF_CHECK(t, !platform::file_exists(path + ".tmp"));
        fill_box(m.parts[0].volume, {{100, 0, 0}, {110, 5, 5}}, EditMode::Add, 2);
        VF_CHECK(t, save_model(m, 1, path, &tb, &bb, &err));
        Model back;
        u32 active = 0;
        VF_CHECK(t, load_model(path, &back, &active, &err) && back.hash() == m.hash());
        VF_CHECK(t, !save_model(m, 1, dir + "/x.toml", &tb, &bb, &err) &&
                        err.find(".vfmodel.toml") != std::string::npos);
        VF_CHECK(t, !load_model(dir + "/missing.vfmodel.toml", &back, &active, &err));
        platform::file_delete(path);
        platform::file_delete(bin_path_for(path));
        platform::dir_remove_empty(dir + "/sub");
        platform::dir_remove_empty(dir);
    }
}

// A .vox file with one 3x2x1 model rotated by a transform node, built by hand.
std::string handmade_vox(const char* rot) {
    ByteWriter c;
    auto chunk = [&](const char* id, ByteWriter& body) {
        c.bytes(id, 4);
        c.put<i32>(static_cast<i32>(body.size()));
        c.put<i32>(0);
        c.bytes(body.buffer().data(), body.size());
    };
    auto str = [](ByteWriter& w, std::string_view s) {
        w.put<i32>(static_cast<i32>(s.size()));
        w.bytes(s.data(), s.size());
    };
    ByteWriter size;
    size.put<i32>(3);
    size.put<i32>(2);
    size.put<i32>(1);
    chunk("SIZE", size);
    ByteWriter xyzi;
    xyzi.put<i32>(2);
    const u8 v[] = {0, 0, 0, 1, 2, 1, 0, 2};
    xyzi.bytes(v, sizeof(v));
    chunk("XYZI", xyzi);
    ByteWriter trn0;
    trn0.put<i32>(0);
    trn0.put<i32>(0);
    trn0.put<i32>(1); // child: group
    trn0.put<i32>(-1);
    trn0.put<i32>(-1);
    trn0.put<i32>(1);
    trn0.put<i32>(0);
    chunk("nTRN", trn0);
    ByteWriter grp;
    grp.put<i32>(1);
    grp.put<i32>(0);
    grp.put<i32>(1);
    grp.put<i32>(2);
    chunk("nGRP", grp);
    ByteWriter trn;
    trn.put<i32>(2);
    trn.put<i32>(1);
    str(trn, "_name");
    str(trn, "wing");
    trn.put<i32>(3);
    trn.put<i32>(-1);
    trn.put<i32>(0);
    trn.put<i32>(1);
    trn.put<i32>(rot ? 2 : 1);
    str(trn, "_t");
    str(trn, "10 20 30");
    if (rot) {
        str(trn, "_r");
        str(trn, rot);
    }
    chunk("nTRN", trn);
    ByteWriter shp;
    shp.put<i32>(3);
    shp.put<i32>(0);
    shp.put<i32>(1);
    shp.put<i32>(0);
    shp.put<i32>(0);
    chunk("nSHP", shp);
    ByteWriter rgba;
    for (u32 i = 0; i < 256; ++i) {
        rgba.put<u8>(static_cast<u8>(i));
        rgba.put<u8>(static_cast<u8>(255 - i));
        rgba.put<u8>(7);
        rgba.put<u8>(255);
    }
    chunk("RGBA", rgba);
    ByteWriter f;
    f.bytes("VOX ", 4);
    f.put<i32>(200);
    f.bytes("MAIN", 4);
    f.put<i32>(0);
    f.put<i32>(static_cast<i32>(c.size()));
    f.bytes(c.buffer().data(), c.size());
    return f.take();
}

// Voxel positions of a part in model coordinates (offset applied), with values.
std::vector<std::pair<IVec3, u16>> world_voxels(const Part& p) {
    std::vector<std::pair<IVec3, u16>> out;
    p.volume.visit_box(p.volume.bounds(), [&](IVec3 q, u16 v) {
        if (v) {
            out.push_back({q + p.offset, v});
        }
    });
    return out;
}

void vox_tests(test::Runner& t) {
    t.begin("vox: scene transforms (translation, 90-degree rotation), Z-up to Y-up");
    {
        Model m;
        std::string err;
        VF_CHECK(t, vox_import(handmade_vox(nullptr), "h", &m, &err) && m.parts.size() == 1);
        // pivot (1, 1, 0); vox voxel (0,0,0) -> (-1,-1,0) + (10,20,30) = (9,19,30) -> engine (9, 30, -19)
        // vox voxel (2,1,0) -> (1,0,0) + t = (11,20,30) -> engine (11, 30, -20)
        std::vector<std::pair<IVec3, u16>> v = world_voxels(m.parts[0]);
        VF_CHECK(t, m.parts[0].name == "wing" && v.size() == 2);
        if (v.size() == 2) {
            VF_CHECK(t, (v[0].first == IVec3{11, 30, -20} && v[0].second == 2 &&
                         v[1].first == IVec3{9, 30, -19} && v[1].second == 1) ||
                            (v[1].first == IVec3{11, 30, -20} && v[1].second == 2 &&
                             v[0].first == IVec3{9, 30, -19} && v[0].second == 1));
        }
        VF_CHECK(t, m.palette.size() == 256 && m.palette[1].r == 0 && m.palette[1].g == 255 &&
                        m.palette[2].r == 1);
        // _r = 1: row0 picks y, row1 picks x (r0 = 1, r1 = 0): rotation by 90 degrees about Z.
        Model r;
        VF_CHECK(t, vox_import(handmade_vox("1"), "h", &r, &err));
        // (-1,-1,0) -> (y, x, -z)... with no sign bits: (-1,-1,0); (1,0,0) -> (0,1,0) + t = (10,21,30) ->
        // (10, 30, -21)
        std::vector<std::pair<IVec3, u16>> rv = world_voxels(r.parts[0]);
        bool found = false;
        for (const auto& [p, val] : rv) {
            found = found || (p == IVec3{10, 30, -21} && val == 2);
        }
        VF_CHECK(t, rv.size() == 2 && found);
        VF_CHECK(t, !vox_import(handmade_vox("3"), "h", &r, &err)); // r0 = 3 is invalid
        VF_CHECK(t, !vox_import("VOX \x96\0\0\0", "h", &r, &err));
        VF_CHECK(t, !vox_import("PNG", "h", &r, &err) && err.find("not a MagicaVoxel") != std::string::npos);
    }

    t.begin("vox: export -> import keeps model.hash (parts, offsets, colours, materials)");
    {
        // .vox stores 255 colours and no names, parents or locks: build a model within those limits.
        Model m;
        std::string err;
        VF_CHECK(t, vox_import(handmade_vox(nullptr), "rt", &m, &err));
        m.palette[3].material = Material::Metal;
        m.palette[3].roughness = 0.25f;
        m.palette[9].material = Material::Emissive;
        m.palette[9].emission = 3.0f;
        Part& p = m.parts[0];
        fill_box(p.volume, {{0, 0, 0}, {20, 7, 4}}, EditMode::Add, 3);
        p.volume.set({5, 9, 1}, 9);
        Part leg;
        leg.id = m.next_part_id++;
        leg.name = "leg";
        leg.offset = {-40, -3, 17};
        leg.visible = false;
        fill_box(leg.volume, {{0, 0, 0}, {2, 9, 2}}, EditMode::Add, 200);
        m.parts.push_back(std::move(leg));
        std::string data;
        VF_CHECK(t, vox_export(m, &data, &err));
        Model back;
        VF_CHECK(t, vox_import(data, "rt", &back, &err) && back.parts.size() == 2);
        // Import normalises each part's offset to its bounds; compare voxels in model space.
        for (usize i = 0; i < m.parts.size() && i < back.parts.size(); ++i) {
            VF_CHECK(t, back.parts[i].name == m.parts[i].name &&
                            back.parts[i].visible == m.parts[i].visible &&
                            world_voxels(back.parts[i]).size() == world_voxels(m.parts[i]).size());
            u64 ha = 0, hb = 0;
            for (const auto& [q, v] : world_voxels(m.parts[i])) {
                ha += (static_cast<u64>(q.x * 73856093) ^ static_cast<u64>(q.y * 19349663) ^
                       static_cast<u64>(q.z * 83492791)) *
                      v;
            }
            for (const auto& [q, v] : world_voxels(back.parts[i])) {
                hb += (static_cast<u64>(q.x * 73856093) ^ static_cast<u64>(q.y * 19349663) ^
                       static_cast<u64>(q.z * 83492791)) *
                      v;
            }
            VF_CHECK(t, ha == hb);
        }
        VF_CHECK(t, back.palette[3].material == Material::Metal && back.palette[3].roughness == 0.25f &&
                        back.palette[9].emission == 3.0f);
        // The second trip is exact: the imported model has the canonical offsets already.
        std::string data2;
        Model back2;
        VF_CHECK(t, vox_export(back, &data2, &err) && vox_import(data2, "rt", &back2, &err));
        VF_CHECK(t, back2.hash() == back.hash() && data2 == data);
    }

    t.begin("vox: export limits (colours > 255, parts > 256 voxels)");
    {
        Model m = Model::make_default("big");
        std::string data, err;
        fill_box(m.parts[0].volume, {{0, 0, 0}, {256, 0, 0}}, EditMode::Add, 1);
        VF_CHECK(t, !vox_export(m, &data, &err) && err.find("256") != std::string::npos);
        Model c = Model::make_default("colours");
        for (u32 i = 0; i < 300; ++i) {
            c.palette.push_back({static_cast<u8>(i), static_cast<u8>(i / 2), 3, 255});
            c.parts[0].volume.set({static_cast<i32>(i % 100), static_cast<i32>(i / 100), 0},
                                  static_cast<u16>(c.palette.size() - 1));
        }
        VF_CHECK(t, !vox_export(c, &data, &err) && err.find("255") != std::string::npos);
        // Colours above 255 but fewer than 256 used: remapped, colours kept.
        Model r = Model::make_default("remap");
        for (u32 i = 0; i < 300; ++i) {
            r.palette.push_back({static_cast<u8>(i), 1, 2, 255});
        }
        r.parts[0].volume.set({0, 0, 0}, 299);
        r.parts[0].volume.set({1, 0, 0}, 5);
        Model back;
        VF_CHECK(t, vox_export(r, &data, &err) && vox_import(data, "remap", &back, &err));
        const std::vector<std::pair<IVec3, u16>> v = world_voxels(back.parts[0]);
        bool ok = v.size() == 2;
        for (const auto& [q, val] : v) {
            const PaletteEntry& want = r.palette[q.x == 0 ? 299 : 5];
            ok = ok && back.palette[val].r == want.r && back.palette[val].g == want.g &&
                 back.palette[val].b == want.b;
        }
        VF_CHECK(t, ok);
    }
}

// Expands a recipe and returns the args of step `i` (or the error).
std::string step_args(const std::string& text, usize i, const char* overrides = nullptr) {
    yyjson_doc* doc = overrides ? yyjson_read(overrides, std::strlen(overrides), 0) : nullptr;
    Recipe r;
    std::string err;
    const bool ok = recipe_expand(text, "r.toml", doc ? yyjson_doc_get_root(doc) : nullptr, &r, &err);
    yyjson_doc_free(doc);
    if (!ok) {
        return "ERROR " + err;
    }
    return i < r.steps.size() ? r.steps[i].cmd + " " + r.steps[i].args : "NO STEP";
}

void recipe_tests(test::Runner& t) {
    t.begin("recipe: parameters, expressions, repeat, interpolation");
    {
        const std::string text =
            "[params]\nw = 8\nh = 2.5\nc = \"wood\"\nhollow = true\n"
            "[[step]]\ncmd = \"model.fill_box\"\n"
            "args = { min = [0, \"=-w // 3\", \"=7 % -3\"], max = [\"=w*2 - 1\", \"=h * 2\", "
            "\"=round(h)\"], color = \"$c\", flag = \"$hollow\", n = \"part_{w}_{c}_{{x}}\" }\n"
            "[[step]]\ncmd = \"model.part.add\"\nrepeat = \"=floor(w / 4)\"\n"
            "args = { name = \"leg_{i}\", offset = [\"=i * (w - 1)\", \"=max(1, sqrt(16), i)\", 0] }\n";
        VF_CHECK(t, step_args(text, 0) == "model.fill_box {\"color\":\"wood\",\"flag\":true,\"max\":[15,5,3],"
                                          "\"min\":[0,-3,-2],\"n\":\"part_8_wood_{x}\"}");
        VF_CHECK(t, step_args(text, 2) == "model.part.add {\"name\":\"leg_1\",\"offset\":[7,4,0]}");
        VF_CHECK(t, step_args(text, 3) == "NO STEP");
        // Overrides: numbers stay numbers, a float makes "=w*2-1" a float.
        VF_CHECK(t, step_args(text, 0, "{\"w\": 4, \"c\": \"red\"}")
                        .starts_with("model.fill_box {\"color\":\"red\",\"flag\":true,\"max\":[7,5,3]"));
        VF_CHECK(t, step_args(text, 0, "{\"w\": 4.5}").find("\"max\":[8.0,") != std::string::npos ||
                        step_args(text, 0, "{\"w\": 4.5}").find("\"max\":[8,") != std::string::npos);
        VF_CHECK(t, step_args(text, 3, "{\"w\": 12}") ==
                        "model.part.add {\"name\":\"leg_2\",\"offset\":[22,4,0]}");
    }

    t.begin("recipe: errors name the line and say what to fix");
    {
        struct Case {
            const char* text;
            const char* overrides;
            const char* expect;
        };
        const Case cases[] = {
            {"[[step]]\ncmd = \"model.fill_box\"\nargs = { max = \"=w + 1\" }\n", nullptr,
             "r.toml:3: in \"w + 1\": unknown name 'w'"},
            {"[[step]]\ncmd = \"model.fill_box\"\nargs = { max = \"=1 / 0\" }\n", nullptr,
             "division by zero"},
            {"[[step]]\ncmd = \"model.fill_box\"\nargs = { max = \"=(1 + 2\" }\n", nullptr, "missing ')'"},
            {"[[step]]\ncmd = \"model.fill_box\"\nargs = { max = \"=sin(1)\" }\n", nullptr,
             "unknown function 'sin'"},
            {"[[step]]\ncmd = \"model.fill_box\"\nargs = { a = \"$nope\" }\n", nullptr,
             "unknown parameter 'nope'"},
            {"[[step]]\ncmd = \"model.fill_box\"\nargs = { a = \"x{1\" }\n", nullptr, "unclosed '{'"},
            {"[[step]]\ncmd = \"model.fill_box\"\nargs = { model = 1 }\n", nullptr, "remove 'model'"},
            {"[[step]]\ncmd = \"model.fill_box\"\nrepeat = 20000\n", nullptr, "it must be in 0..10000"},
            {"[[step]]\ncmd = \"model.fill_box\"\nrepet = 2\n", nullptr, "unknown key 'repet'"},
            {"[params]\ni = 1\n[[step]]\ncmd = \"model.fill_box\"\n", nullptr, "not 'i'"},
            {"[params]\nw = 1\n[[step]]\ncmd = \"model.fill_box\"\n", "{\"v\": 2}",
             "has no parameter 'v' (it has: w)"},
            {"[params]\nw = 1\n[[step]]\ncmd = \"model.fill_box\"\n", "{\"w\": \"big\"}",
             "'w' must be a number"},
            {"[model]\npalette = \"rgb\"\n[[step]]\ncmd = \"model.fill_box\"\n", nullptr,
             "'palette' must be"},
            {"description = \"x\"\n", nullptr, "at least one [[step]]"},
            {"[[step]\ncmd = 1\n", nullptr, "TOML syntax error"},
        };
        for (const Case& c : cases) {
            const std::string got = step_args(c.text, 0, c.overrides);
            const bool ok = got.starts_with("ERROR r.toml") || (c.overrides && got.starts_with("ERROR "));
            VF_CHECK(t, ok && got.find(c.expect) != std::string::npos);
            if (!ok || got.find(c.expect) == std::string::npos) {
                std::fprintf(stderr, "  note: expected '%s', got: %s\n", c.expect, got.c_str());
            }
        }
    }

    t.begin("recipe: recipe_to_toml reads back to the same steps (literal $, =, braces)");
    {
        Recipe r;
        r.name = "q \"x\"";
        r.voxel_size = 0.25f;
        r.palette = "empty";
        r.steps.push_back({"model.part.add", "{\"name\":\"$money\",\"offset\":[1,-2,3]}", 0});
        r.steps.push_back({"model.palette.set",
                           "{\"entries\":[{\"color\":\"#ff0000\",\"name\":\"=eq {a}\","
                           "\"roughness\":0.25,\"emission\":2.0}]}",
                           0});
        r.steps.push_back({"model.fill_box", "{}", 0});
        r.steps.push_back(
            {"model.line",
             "{\"from\":[0,0,0],\"to\":[3,3,3],\"radius\":1.5,\"mode\":\"add\",\"weird key\":true}", 0});
        const std::string text = recipe_to_toml(r);
        Recipe back;
        std::string err;
        VF_CHECK(t, recipe_expand(text, "rec.toml", nullptr, &back, &err));
        if (!err.empty()) {
            std::fprintf(stderr, "  note: %s\n%s\n", err.c_str(), text.c_str());
        }
        VF_CHECK(t, back.name == r.name && back.voxel_size == 0.25f && back.palette == "empty" &&
                        back.steps.size() == 4);
        for (usize i = 0; i < r.steps.size() && i < back.steps.size(); ++i) {
            // Key order is TOML's (sorted); compare parsed JSON.
            yyjson_doc* a = yyjson_read(r.steps[i].args.data(), r.steps[i].args.size(), 0);
            yyjson_doc* b = yyjson_read(back.steps[i].args.data(), back.steps[i].args.size(), 0);
            const bool same = a && b && yyjson_equals(yyjson_doc_get_root(a), yyjson_doc_get_root(b));
            VF_CHECK(t, same && back.steps[i].cmd == r.steps[i].cmd);
            if (!same) {
                std::fprintf(stderr, "  note: %s != %s\n", r.steps[i].args.c_str(),
                             back.steps[i].args.c_str());
            }
            yyjson_doc_free(a);
            yyjson_doc_free(b);
        }
    }

    t.begin("brush: sphere and cube strokes, single stamps, modes");
    {
        voxel::Volume v;
        const IVec3 one[] = {{0, 0, 0}};
        VF_CHECK(t, brush_stroke(v, one, 1, 0.0f, BrushShape::Sphere, EditMode::Add, 3) ==
                        1); // radius < 0.5: one voxel
        VF_CHECK(t, brush_stroke(v, one, 1, 2.0f, BrushShape::Sphere, EditMode::Add, 3) == 33 - 1);
        VF_CHECK(t, v.count() == 33); // |p|^2 <= 4: 1 + 6 + 12 + 8 + 6
        VF_CHECK(t, brush_stroke(v, one, 1, 2.0f, BrushShape::Sphere, EditMode::Add, 3) == 0);
        VF_CHECK(t, brush_stroke(v, one, 1, 1.0f, BrushShape::Sphere, EditMode::Paint, 4) == 7);
        VF_CHECK(t, brush_stroke(v, one, 1, 9.0f, BrushShape::Sphere, EditMode::Remove, 0) == 33 &&
                        v.count() == 0);
        // Cube stroke: half-size 1 stamped along a diagonal, rounding is symmetric.
        const IVec3 seg[] = {{0, 0, 0}, {4, 2, 0}};
        voxel::Volume c;
        brush_stroke(c, seg, 2, 1.0f, BrushShape::Cube, EditMode::Add, 5);
        VF_CHECK(t, c.get({-1, -1, -1}) == 5 && c.get({5, 3, 1}) == 5 && c.get({5, -1, 0}) == 0 &&
                        c.get({-1, 3, 0}) == 0);
        voxel::Volume back;
        const IVec3 rev[] = {{4, 2, 0}, {0, 0, 0}};
        brush_stroke(back, rev, 2, 1.0f, BrushShape::Cube, EditMode::Add, 5);
        u64 h1 = 0, h2 = 0;
        VF_CHECK(t, c.hash() == back.hash() && c.count() == back.count());
        (void)h1;
        (void)h2;
    }
}

void version_path_tests(test::Runner& t) {
    t.begin("vfmodel: incremental version paths (model.save incremental)");
    static std::vector<std::string> existing;
    const PathExistsFn exists = [](std::string_view p) {
        for (const std::string& e : existing) {
            if (e == p) {
                return true;
            }
        }
        return false;
    };
    existing.clear();
    VF_CHECK(t, next_version_path("d/robot.vfmodel.toml", exists) == "d/robot_001.vfmodel.toml");
    VF_CHECK(t, next_version_path("d/robot_001.vfmodel.toml", exists) == "d/robot_002.vfmodel.toml");
    VF_CHECK(t, next_version_path("d/robot_0099.vfmodel.toml", exists) == "d/robot_0100.vfmodel.toml");
    VF_CHECK(t, next_version_path("d/robot_12.vfmodel.toml", exists) ==
                    "d/robot_12_001.vfmodel.toml"); // 2 digits: a name
    VF_CHECK(t, next_version_path("d/007.vfmodel.toml", exists) == "d/007_001.vfmodel.toml");
    VF_CHECK(t, next_version_path("d/robot.vox", exists).empty());
    // Existing versions (either file) are skipped.
    existing = {"d/robot_001.vfmodel.toml", "d/robot_002.vfmodel.bin"};
    VF_CHECK(t, next_version_path("d/robot.vfmodel.toml", exists) == "d/robot_003.vfmodel.toml");
    existing.clear();
}
} // namespace

void run_file_tests(test::Runner& t) {
    brick_io_tests(t);
    vfmodel_tests(t);
    vox_tests(t);
    recipe_tests(t);
    version_path_tests(t);
}

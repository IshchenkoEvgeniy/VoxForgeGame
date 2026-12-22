// Native tests of mesh export and voxelization (E3.3): our own files come back exactly, simple bodies
// match their definition, damaged files give errors.
#include "model/mesh_export.h"
#include "model/ops.h"
#include "model/tri_mesh.h"
#include "model/voxelize.h"
#include "platform/platform.h"
#include "test.h"

#include <cmath>
#include <format>

#define CHECK(cond)    VF_CHECK(t, cond)
#define CHECK_EQ(a, b) VF_CHECK(t, (a) == (b))

using namespace vf;
using namespace vf::model;

namespace {

const std::string kDir = "target/test-meshes/";

std::string write(test::Runner& t, const std::string& name, std::string_view data) {
    std::string error;
    CHECK(platform::file_write_atomic(kDir + name, data, &error));
    return kDir + name;
}

// Same solid voxels and the same colours where they can be seen (a mesh has no colours inside),
// whatever the palette indices.
bool same_look(const Model& a, const voxel::Volume& va, IVec3 da, const Model& b, const voxel::Volume& vb,
               IVec3 db) {
    IBox box = va.bounds();
    box = {box.min + da, box.max + da};
    IBox other = vb.bounds();
    box.extend(IBox{other.min + db, other.max + db});
    for (i32 y = box.min.y; y <= box.max.y; ++y) {
        for (i32 z = box.min.z; z <= box.max.z; ++z) {
            for (i32 x = box.min.x; x <= box.max.x; ++x) {
                const u16 p = va.get(IVec3{x, y, z} - da), q = vb.get(IVec3{x, y, z} - db);
                const PaletteEntry &e = a.palette[p], &f = b.palette[q];
                bool seen = false;
                for (const IVec3 n :
                     {IVec3{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}) {
                    seen |= va.get(IVec3{x, y, z} - da + n) == 0;
                }
                if ((p == 0) != (q == 0) || (p != 0 && seen && (e.r != f.r || e.g != f.g || e.b != f.b))) {
                    return false;
                }
            }
        }
    }
    return true;
}

Model sample_model() {
    Model m = Model::make_default("round trip");
    m.voxel_size = 1.0f / 16.0f;
    voxel::Volume& v = m.parts[0].volume;
    // A noisy lump with holes, single voxels and brick borders.
    u32 rng = 11;
    v.apply_box({{-9, -3, 25}, {40, 20, 45}}, false, [&](IVec3 p, u16) {
        rng = rng * 1664525u + 1013904223u;
        const u32 r = rng >> 24;
        return p.y < 6 || r < 120 ? static_cast<u16>(1 + r % 12) : u16{0};
    });
    Part arm;
    arm.id = m.next_part_id++;
    arm.name = "arm";
    arm.parent = m.parts[0].id;
    arm.offset = {-30, 7, 2};
    fill_box(arm.volume, {{0, 0, 0}, {3, 12, 0}}, EditMode::Add, 5);
    m.parts.push_back(std::move(arm));
    m.parts[0].offset = {4, 5, 6};
    return m;
}

void test_round_trip(test::Runner& t) {
    t.begin("mesh files: export and voxelization give the same voxels");
    const Model m = sample_model();
    std::string error, data, mtl;
    MeshStats stats;
    for (const char* ext : {"glb", "gltf", "obj"}) {
        const std::string name = std::format("trip.{}", ext);
        if (std::string_view(ext) == "obj") {
            CHECK(export_obj(m, "trip.mtl", &data, &mtl, &stats, &error));
            write(t, "trip.mtl", mtl);
        } else {
            CHECK(export_gltf(m, std::string_view(ext) == "glb", &data, &stats, &error));
        }
        CHECK_EQ(stats.parts, 2);
        TriMesh mesh;
        CHECK(load_mesh(write(t, name, data), &mesh, &error));
        CHECK_EQ(mesh.triangle_count(), stats.quads * 2);
        VoxelizeDesc d;
        d.voxel_size = 1.0 / 16.0;
        Model back;
        VoxelizeStats vs;
        CHECK(voxelize(mesh, d, &back, &vs, &error));
        CHECK_EQ(vs.open_objects, 0);
        CHECK_EQ(back.parts.size(), 2);
        CHECK_EQ(back.voxel_count(), m.voxel_count());
        for (usize i = 0; i < 2 && back.parts.size() == 2; ++i) {
            CHECK_EQ(back.parts[i].name, m.parts[i].name);
            CHECK(same_look(m, m.parts[i].volume, m.parts[i].offset, back, back.parts[i].volume, {}));
        }
    }
    Model empty = Model::make_default("empty");
    CHECK(!export_gltf(empty, true, &data, &stats, &error));
}

struct ObjText {
    std::string text;
    i32 count = 0;
    void vertex(f64 x, f64 y, f64 z) {
        text += std::format("v {} {} {}\n", x, y, z);
        ++count;
    }
};

// A sphere of `n` x 2n quads; `open` leaves out a cap.
std::string sphere(f64 cx, f64 cy, f64 cz, f64 r, i32 n, bool flip, bool open, i32* base) {
    ObjText o;
    for (i32 i = 0; i <= n; ++i) {
        for (i32 j = 0; j < 2 * n; ++j) {
            const f64 a = 3.14159265358979 * i / n, b = 3.14159265358979 * j / n;
            o.vertex(cx + r * std::sin(a) * std::cos(b), cy + r * std::cos(a),
                     cz + r * std::sin(a) * std::sin(b));
        }
    }
    for (i32 i = open ? n / 3 : 0; i < n; ++i) {
        for (i32 j = 0; j < 2 * n; ++j) {
            const i32 k = (j + 1) % (2 * n);
            i32 q[4] = {i * 2 * n + j, i * 2 * n + k, (i + 1) * 2 * n + k, (i + 1) * 2 * n + j};
            if (flip) {
                std::swap(q[1], q[3]);
            }
            o.text += std::format("f {} {} {} {}\n", *base + q[0] + 1, *base + q[1] + 1, *base + q[2] + 1,
                                  *base + q[3] + 1);
        }
    }
    *base += o.count;
    return o.text;
}

bool voxelized(const std::string& name, const std::string& text, const VoxelizeDesc& d, Model* m,
               VoxelizeStats* s) {
    TriMesh mesh;
    std::string error;
    const bool ok = parse_mesh(name, text, &mesh, &error) && voxelize(mesh, d, m, s, &error);
    if (!ok) {
        std::fprintf(stderr, "  note: %s: %s\n", name.c_str(), error.c_str());
    }
    return ok;
}

// Voxels whose centre is further than `slack` from the surface must agree with the ball.
bool is_ball(const voxel::Volume& v, f64 cx, f64 cy, f64 cz, f64 r, f64 slack, bool hollow) {
    const i32 e = static_cast<i32>(r) + 3;
    for (i32 y = -e; y <= e; ++y) {
        for (i32 z = -e; z <= e; ++z) {
            for (i32 x = -e; x <= e; ++x) {
                const IVec3 p{static_cast<i32>(std::floor(cx)) + x, static_cast<i32>(std::floor(cy)) + y,
                              static_cast<i32>(std::floor(cz)) + z};
                const f64 dx = p.x + 0.5 - cx, dy = p.y + 0.5 - cy, dz = p.z + 0.5 - cz;
                const f64 dist = std::sqrt(dx * dx + dy * dy + dz * dz) - r;
                if (std::abs(dist) > slack && (v.get(p) != 0) != (dist < 0 && !hollow)) {
                    return false;
                }
            }
        }
    }
    return true;
}

void test_shapes(test::Runner& t) {
    t.begin("mesh files: spheres, holes, overlaps, thin plates");
    VoxelizeDesc d;
    d.voxel_size = 1;
    Model m;
    VoxelizeStats s;
    for (const bool flip : {false, true}) { // faces turned inside out are still a ball
        i32 base = 0;
        CHECK(voxelized("ball.obj", sphere(3.3, 20.1, -7.6, 12.4, 32, flip, false, &base), d, &m, &s));
        CHECK_EQ(s.open_objects, 0);
        CHECK(is_ball(m.parts[0].volume, 3.3, 20.1, -7.6, 12.4, 0.75, false));
    }
    // Two overlapping balls in one object stay filled where they meet.
    i32 base = 0;
    std::string two = sphere(0, 0, 0, 10, 24, false, false, &base);
    two += sphere(8, 0, 0, 10, 24, false, false, &base);
    CHECK(voxelized("two.obj", two, d, &m, &s));
    CHECK(m.parts[0].volume.get({4, 0, 0}) != 0);
    CHECK_EQ(s.open_objects, 0);
    // An open bowl: recognised, its shell is there.
    base = 0;
    CHECK(voxelized("bowl.obj", sphere(0, 0, 0, 10, 24, false, true, &base), d, &m, &s));
    CHECK_EQ(s.open_objects, 1);
    CHECK(m.parts[0].volume.get({0, -10, 0}) != 0);
    CHECK_EQ(m.parts[0].volume.get({0, 8, 0}), 0);
    // Only the surface.
    d.fill = VoxelFill::Surface;
    base = 0;
    CHECK(voxelized("shell.obj", sphere(0, 0, 0, 10, 24, false, false, &base), d, &m, &s));
    CHECK(is_ball(m.parts[0].volume, 0, 0, 0, 10, 1.1, true));
    CHECK(m.parts[0].volume.count() > 900);
    d.fill = VoxelFill::Auto;
    // A closed plate thinner than a voxel does not disappear.
    const std::string plate = "v 0 5.1 0\nv 10 5.1 0\nv 10 5.1 10\nv 0 5.1 10\n"
                              "v 0 5.3 0\nv 10 5.3 0\nv 10 5.3 10\nv 0 5.3 10\n"
                              "f 1 2 3 4\nf 8 7 6 5\nf 1 5 6 2\nf 2 6 7 3\nf 3 7 8 4\nf 4 8 5 1\n";
    CHECK(voxelized("plate.obj", plate, d, &m, &s));
    CHECK_EQ(m.parts[0].volume.count(), 100);
    CHECK(m.parts[0].volume.bounds() == (IBox{{0, 5, 0}, {9, 5, 9}}));
    // By resolution: the longest side, starting on a voxel.
    d = {};
    d.resolution = 40;
    CHECK(voxelized("plate.obj", plate, d, &m, &s));
    CHECK_EQ(m.parts[0].volume.bounds().size().x, 40);
    CHECK(std::abs(m.voxel_size - 0.25f) < 1e-6f);
    // Objects become parts, or one.
    const std::string named =
        "o a\nv 0 0 0\nv 4 0 0\nv 0 4 0\nv 0 0 4\nf 1 3 2\nf 1 2 4\nf 1 4 3\nf 2 3 4\n"
        "o a\nv 9 0 0\nv 13 0 0\nv 9 4 0\nv 9 0 4\nf -4 -2 -3\nf -4 -3 -1\nf -4 -1 -2\nf -3 -2 -1\n";
    CHECK(voxelized("named.obj", named, d, &m, &s));
    CHECK_EQ(m.parts.size(), 2);
    CHECK_EQ(m.parts[1].name, "a.001");
    d.split = false;
    CHECK(voxelized("named.obj", named, d, &m, &s));
    CHECK_EQ(m.parts.size(), 1);
}

void test_damage(test::Runner& t) {
    t.begin("mesh files: damaged files give errors, never a crash");
    TriMesh mesh;
    std::string error, data;
    MeshStats stats;
    CHECK(!load_mesh(kDir + "missing.glb", &mesh, &error));
    for (const char* bad : {"v 1 2\n", "v a b c\n", "v 0 0 0\nf 1 2 3\n", "v 0 0 0\nf 1 1 -9\n", "",
                            "v nan 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"}) {
        CHECK(!parse_mesh("bad.obj", bad, &mesh, &error));
        CHECK(!error.empty());
    }
    Model m = Model::make_default("d");
    fill_box(m.parts[0].volume, {{0, 0, 0}, {5, 5, 5}}, EditMode::Add, 3);
    m.parts[0].volume.set({7, 7, 7}, 4);
    CHECK(export_gltf(m, true, &data, &stats, &error));
    // Cut anywhere, or with changed bytes in the JSON and the data: an error or some mesh.
    for (usize n = 0; n < data.size(); n += 1 + data.size() / 60) {
        CHECK(!parse_mesh("cut.glb", std::string_view(data).substr(0, n), &mesh, &error));
    }
    u32 rng = 3, loaded = 0;
    for (i32 i = 0; i < 300; ++i) {
        std::string broken = data;
        for (i32 k = 0; k < 3; ++k) {
            rng = rng * 1664525u + 1013904223u;
            const usize at = 20 + (rng >> 8) % (i % 2 == 0 ? 2000u : static_cast<u32>(data.size() - 20));
            broken[at] = static_cast<char>(i % 4 == 0 ? '0' + rng % 10 : rng >> 3);
        }
        Model out;
        VoxelizeStats vs;
        if (parse_mesh("cut.glb", broken, &mesh, &error)) {
            voxelize(mesh, {}, &out, &vs, &error);
            ++loaded;
        }
    }
    CHECK(loaded > 0);
    // Too fine: an error instead of all the memory.
    CHECK(parse_mesh("ok.glb", data, &mesh, &error));
    VoxelizeDesc d;
    d.voxel_size = 1e-5;
    Model out;
    VoxelizeStats vs;
    CHECK(!voxelize(mesh, d, &out, &vs, &error));
}

} // namespace

void run_mesh_file_tests(test::Runner& t) {
    test_round_trip(t);
    test_shapes(t);
    test_damage(t);
}

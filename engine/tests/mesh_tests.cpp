// Mesher tests: greedy quads cover exactly the exposed faces, with their colours.
#include "mesh/mesher.h"
#include "test.h"
#include "voxel/raycast.h"
#include "voxel/volume.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

using namespace vf;

namespace {

constexpr IVec3 kNormal[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
constexpr i32 kU[3][3] = {{0, 1, 0}, {1, 0, 0}, {1, 0, 0}}; // tangent u per axis
constexpr i32 kV[3][3] = {{0, 0, 1}, {0, 0, 1}, {0, 1, 0}}; // tangent v per axis

struct Decoded {
    IVec3 p;
    u32 w, h, face, color;
};
Decoded decode(mesh::Quad q) {
    return {
        {static_cast<i32>(q.a & 31), static_cast<i32>((q.a >> 5) & 31), static_cast<i32>((q.a >> 10) & 31)},
        ((q.a >> 15) & 31) + 1,
        ((q.a >> 20) & 31) + 1,
        (q.a >> 25) & 7,
        q.b & 0xFFFF};
}

// Checks the mesh of `brick` against a naive face count: every exposed face of every voxel is
// covered by exactly one quad of its colour, and quads cover nothing else.
bool mesh_matches_naive(const voxel::Volume& vol, IVec3 brick, const mesh::BrickMesh& m) {
    const IVec3 origin{brick.x * 32, brick.y * 32, brick.z * 32};
    std::vector<u8> covered(32 * 32 * 32 * 6, 0);
    for (u32 f = 0; f < 6; ++f) {
        for (u32 i = m.face_start[f]; i < m.face_start[f] + m.face_count[f]; ++i) {
            const Decoded d = decode(m.quads[i]);
            if (d.face != f) {
                return false;
            }
            const u32 axis = f / 2;
            for (u32 b = 0; b < d.h; ++b) {
                for (u32 a = 0; a < d.w; ++a) {
                    const IVec3 p{
                        d.p.x + static_cast<i32>(a) * kU[axis][0] + static_cast<i32>(b) * kV[axis][0],
                        d.p.y + static_cast<i32>(a) * kU[axis][1] + static_cast<i32>(b) * kV[axis][1],
                        d.p.z + static_cast<i32>(a) * kU[axis][2] + static_cast<i32>(b) * kV[axis][2]};
                    if (p.x > 31 || p.y > 31 || p.z > 31) {
                        return false;
                    }
                    const IVec3 wp = origin + p;
                    if (vol.get(wp) != d.color || vol.get(wp + kNormal[f]) != 0) {
                        return false; // wrong colour, or the face is hidden
                    }
                    u8& c = covered[((static_cast<u32>(p.y) * 32 + static_cast<u32>(p.z)) * 32 +
                                     static_cast<u32>(p.x)) *
                                        6 +
                                    f];
                    if (c++ != 0) {
                        return false; // covered twice
                    }
                }
            }
        }
    }
    for (i32 y = 0; y < 32; ++y) {
        for (i32 z = 0; z < 32; ++z) {
            for (i32 x = 0; x < 32; ++x) {
                const IVec3 wp = origin + IVec3{x, y, z};
                if (vol.get(wp) == 0) {
                    continue;
                }
                for (u32 f = 0; f < 6; ++f) {
                    const bool exposed = vol.get(wp + kNormal[f]) == 0;
                    const u8 c = covered[((static_cast<u32>(y) * 32 + static_cast<u32>(z)) * 32 +
                                          static_cast<u32>(x)) *
                                             6 +
                                         f];
                    if (exposed != (c == 1)) {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

u32 mesh_of(const voxel::Volume& vol, IVec3 brick, mesh::Scratch* s, mesh::BrickMesh* m) {
    mesh::gather(vol, brick, s);
    mesh::mesh_brick(s, m);
    return static_cast<u32>(m->quads.size());
}

// Which faces of a brick see each other: what the renderer walks along.
void test_passages(vf::test::Runner& t) {
    auto s = std::make_unique<vf::mesh::Scratch>();
    vf::mesh::BrickMesh mesh;
    const std::vector<u64> glass(1024, 0);
    u8 open[6];
    const auto fill = [&](auto&& solid) {
        for (u32 y = 0; y < 34; ++y) {
            for (u32 z = 0; z < 34; ++z) {
                for (u32 x = 0; x < 34; ++x) {
                    s->voxels[vf::mesh::padded_index(x, y, z)] = solid(x, y, z) ? u16{1} : u16{0};
                }
            }
        }
        vf::mesh::mesh_brick(s.get(), &mesh, glass.data());
        vf::mesh::find_passages(*s, open);
    };
    const auto all = [&](u8 v) { return std::all_of(open, open + 6, [v](u8 o) { return o == v; }); };
    fill([](u32, u32, u32) { return false; });
    VF_CHECK(t, all(0x3F));
    fill([](u32, u32, u32) { return true; });
    VF_CHECK(t, all(0));
    fill([](u32 x, u32, u32) { return x == 16; }); // a wall between -X and +X
    VF_CHECK(t, open[0] == 0x3D && open[1] == 0x3E && open[2] == 0x3F);
    fill([](u32 x, u32 y, u32 z) { return x == 16 && (y != 9 || z != 20); }); // with a hole
    VF_CHECK(t, all(0x3F));
    // A crooked tunnel from -X to +Y, and a hollow that touches nothing.
    fill([](u32 x, u32 y, u32 z) {
        return !((y == 5 && z == 7 && x <= 12) || (x == 12 && z == 7 && y >= 5) ||
                 (x > 20 && x < 25 && y > 20 && y < 25 && z > 20 && z < 25));
    });
    VF_CHECK(t, open[1] == 0x06 && open[2] == 0x06 && open[0] == 0 && open[3] == 0 && open[4] == 0);
}

} // namespace

void run_mesh_tests(test::Runner& t) {
    t.begin("mesh: passages through a brick");
    test_passages(t);
    t.begin("mesh: greedy brick mesher");
    auto s = std::make_unique<mesh::Scratch>();
    auto m = std::make_unique<mesh::BrickMesh>();

    {
        voxel::Volume v;
        VF_CHECK(t, mesh_of(v, {0, 0, 0}, s.get(), m.get()) == 0);
        v.set({3, 4, 5}, 7);
        VF_CHECK(t, mesh_of(v, {0, 0, 0}, s.get(), m.get()) == 6);
        VF_CHECK(t, mesh_matches_naive(v, {0, 0, 0}, *m));
        const Decoded d = decode(m->quads[0]);
        VF_CHECK(t, (d.p == IVec3{3, 4, 5}) && d.w == 1 && d.h == 1 && d.face == mesh::kPosX && d.color == 7);
        VF_CHECK(t,
                 m->occupancy[mesh::padded_index(4, 5, 6) >> 5] & (1u << (mesh::padded_index(4, 5, 6) & 31)));
    }
    {
        // A box of one colour: six quads; two colours side by side do not merge.
        voxel::Volume v;
        v.fill_box({{2, 2, 2}, {9, 5, 7}}, 3);
        VF_CHECK(t, mesh_of(v, {0, 0, 0}, s.get(), m.get()) == 6);
        VF_CHECK(t, mesh_matches_naive(v, {0, 0, 0}, *m));
        v.fill_box({{10, 2, 2}, {12, 5, 7}}, 4);
        VF_CHECK(t, mesh_of(v, {0, 0, 0}, s.get(), m.get()) == 10); // 5 + 5: the shared sides are hidden
        VF_CHECK(t, mesh_matches_naive(v, {0, 0, 0}, *m));
    }
    {
        // A full brick: one 32×32 quad per side; an opaque neighbour hides the shared side.
        voxel::Volume v;
        v.fill_box({{0, 0, 0}, {31, 31, 31}}, 1);
        VF_CHECK(t, mesh_of(v, {0, 0, 0}, s.get(), m.get()) == 6);
        const Decoded d = decode(m->quads[m->face_start[mesh::kPosY]]);
        VF_CHECK(t, d.w == 32 && d.h == 32 && (d.p == IVec3{0, 31, 0}));
        v.set({32, 10, 10}, 2);
        VF_CHECK(t, mesh_of(v, {0, 0, 0}, s.get(), m.get()) > 6); // +X side now has a hole
        VF_CHECK(t, mesh_matches_naive(v, {0, 0, 0}, *m));
        VF_CHECK(t, mesh_of(v, {1, 0, 0}, s.get(), m.get()) == 5); // the neighbour's -X face is hidden
        VF_CHECK(t, mesh_matches_naive(v, {1, 0, 0}, *m));
        v.set({-1, 40, 40}, 1);
        VF_CHECK(t, mesh_of(v, {-1, 1, 1}, s.get(), m.get()) == 6); // negative brick coordinates
        VF_CHECK(t, mesh_matches_naive(v, {-1, 1, 1}, *m));
    }
    {
        // Pseudo-random noise of three colours around brick borders: always equal to naive.
        voxel::Volume v;
        u32 seed = 12345;
        auto next = [&] {
            seed = seed * 1664525u + 1013904223u;
            return seed >> 8;
        };
        for (int i = 0; i < 20000; ++i) {
            const IVec3 p{static_cast<i32>(next() % 40) - 4, static_cast<i32>(next() % 40) - 4,
                          static_cast<i32>(next() % 40) - 4};
            v.set(p, static_cast<u16>(1 + next() % 3));
        }
        bool ok = true;
        for (const IVec3 b : {IVec3{0, 0, 0}, IVec3{-1, 0, 0}, IVec3{1, 1, 1}, IVec3{0, -1, 1}}) {
            mesh_of(v, b, s.get(), m.get());
            ok = ok && mesh_matches_naive(v, b, *m);
        }
        VF_CHECK(t, ok);
    }
    {
        // Change tracking: writes, put_brick and clear report their bricks once, in key order.
        voxel::Volume v;
        v.set({1, 1, 1}, 1);
        v.track_changes(true);
        std::vector<u64> keys;
        v.take_changes(&keys);
        VF_CHECK(t, keys.size() == 1 && keys[0] == voxel::brick_key({0, 0, 0}));
        v.take_changes(&keys);
        VF_CHECK(t, keys.empty());
        v.set({40, 1, 1}, 2);
        v.set({41, 1, 1}, 2);
        v.fill_box({{-5, 0, 0}, {-1, 0, 0}}, 3);
        v.take_changes(&keys);
        VF_CHECK(t, keys.size() == 2 && keys[0] == voxel::brick_key({-1, 0, 0}) &&
                        keys[1] == voxel::brick_key({1, 0, 0}));
        v.clear();
        v.take_changes(&keys);
        VF_CHECK(t, keys.size() == 3);
    }
}

void run_raycast_tests(test::Runner& t) {
    t.begin("raycast: DDA picking");
    voxel::Volume v;
    v.set({5, 5, 5}, 3);
    v.set({5, 5, 9}, 4);
    voxel::RayHit hit;
    {
        const f32 o[3] = {5.5f, 5.5f, -10.0f}, d[3] = {0, 0, 2};
        VF_CHECK(t, voxel::raycast(v, o, d, 1000.0f, nullptr, &hit));
        VF_CHECK(t, (hit.voxel == IVec3{5, 5, 5}) && (hit.normal == IVec3{0, 0, -1}) && hit.value == 3);
        VF_CHECK(t, std::abs(hit.t - 15.0f) < 1e-4f);
        VF_CHECK(t, !voxel::raycast(v, o, d, 10.0f, nullptr, &hit)); // too short
        const IBox clip{{0, 0, 7}, {20, 20, 20}};                    // hides the first voxel
        VF_CHECK(t, voxel::raycast(v, o, d, 1000.0f, &clip, &hit) && (hit.voxel == IVec3{5, 5, 9}) &&
                        (hit.normal == IVec3{0, 0, -1}));
    }
    {
        // From the other side, from inside the bounds, and a miss.
        const f32 o[3] = {5.2f, 5.7f, 30.0f}, d[3] = {0, 0, -1};
        VF_CHECK(t, voxel::raycast(v, o, d, 1000.0f, nullptr, &hit) && (hit.voxel == IVec3{5, 5, 9}) &&
                        (hit.normal == IVec3{0, 0, 1}));
        const f32 inside[3] = {5.5f, 5.5f, 7.5f};
        VF_CHECK(t, voxel::raycast(v, inside, d, 1000.0f, nullptr, &hit) && (hit.voxel == IVec3{5, 5, 5}) &&
                        (hit.normal == IVec3{0, 0, 1}));
        const f32 miss[3] = {6.5f, 5.5f, 30.0f};
        VF_CHECK(t, !voxel::raycast(v, miss, d, 1000.0f, nullptr, &hit));
    }
    {
        // Diagonal: enters a box of voxels through the top or a side, never skips a cell.
        voxel::Volume box;
        box.fill_box({{10, 0, 10}, {19, 9, 19}}, 1);
        const f32 o[3] = {0.3f, 22.0f, 0.6f}, d[3] = {1, -1, 1};
        VF_CHECK(t, voxel::raycast(box, o, d, 1000.0f, nullptr, &hit));
        const bool entered_top = hit.voxel.y == 9 && hit.normal == IVec3{0, 1, 0};
        const bool entered_side = (hit.voxel.x == 10 && hit.normal == IVec3{-1, 0, 0}) ||
                                  (hit.voxel.z == 10 && hit.normal == IVec3{0, 0, -1});
        VF_CHECK(t, entered_top || entered_side);
        const f32 down[3] = {12.5f, 50.0f, 12.5f}, dd[3] = {0, -1, 0};
        VF_CHECK(t, voxel::raycast(box, down, dd, 1000.0f, nullptr, &hit) &&
                        (hit.voxel == IVec3{12, 9, 12}) && (hit.normal == IVec3{0, 1, 0}) &&
                        std::abs(hit.t - 40.0f) < 1e-4f);
    }
}

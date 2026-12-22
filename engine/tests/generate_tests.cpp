// Native tests of sculpt brushes, generators, pictures and procedural colouring (E3.2).
#include "model/generate.h"
#include "model/image.h"
#include "model/ops.h"
#include "model/sculpt.h"
#include "test.h"

#include <cmath>
#include <set>
#include <stb_image_write.h>

using namespace vf;
using namespace vf::model;

#define CHECK(cond)    VF_CHECK(t, cond)
#define CHECK_EQ(a, b) VF_CHECK(t, (a) == (b))

namespace {

voxel::Volume slab() { // top face at y = 11
    voxel::Volume v;
    fill_box(v, {{-20, 0, -20}, {20, 11, 20}}, EditMode::Add, 3);
    return v;
}

u64 stroke(voxel::Volume& v, SculptBrush b, std::vector<IVec3> pts, f32 radius, f32 strength, u16 color = 0,
           u32 first = 0) {
    SculptDesc d;
    d.brush = b;
    d.radius = radius;
    d.strength = strength;
    d.color = color;
    d.first_dab = first;
    return sculpt_stroke(v, pts.data(), pts.size(), d);
}

i32 height(const voxel::Volume& v, i32 x, i32 z) {
    for (i32 y = 60; y >= -20; --y) {
        if (v.get({x, y, z}) != 0) {
            return y;
        }
    }
    return -100;
}

void test_sculpt(test::Runner& t) {
    t.begin("generate: sculpt");
    // A dab raises a mound: highest in the middle, symmetric, nothing outside the radius.
    voxel::Volume v = slab();
    CHECK(stroke(v, SculptBrush::Draw, {{0, 11, 0}}, 8, 4) > 0);
    CHECK_EQ(height(v, 0, 0), 15);
    bool symmetric = true, inside = true, solid = true;
    for (i32 z = -20; z <= 20; ++z) {
        for (i32 x = -20; x <= 20; ++x) {
            const i32 h = height(v, x, z);
            symmetric &= h == height(v, -x, z) && h == height(v, z, x);
            inside &= x * x + z * z < 64 || h == 11;
            for (i32 y = 0; y <= h; ++y) {
                solid &= v.get({x, y, z}) == 3; // no holes, the colour of the surface
            }
        }
    }
    CHECK(symmetric);
    CHECK(inside);
    CHECK(solid);

    // Reversed, it digs; many weak dabs add up to about the same as one strong dab.
    v = slab();
    stroke(v, SculptBrush::Draw, {{0, 11, 0}}, 8, -3);
    CHECK_EQ(height(v, 0, 0), 8);
    v = slab();
    for (u32 i = 0; i < 16; ++i) {
        stroke(v, SculptBrush::Draw, {{0, 11, 0}}, 8, 0.25f, 0, i);
    }
    CHECK(height(v, 0, 0) >= 14 && height(v, 0, 0) <= 16);
    CHECK(height(v, 4, 0) > 11 && height(v, 4, 0) < height(v, 0, 0));

    // Colour of added voxels.
    v = slab();
    stroke(v, SculptBrush::Clay, {{-6, 11, 0}, {6, 11, 0}}, 6, 1, 7);
    CHECK_EQ(v.get({0, 12, 0}), 7);
    CHECK_EQ(v.get({0, 11, 0}), 3);

    // Clay fills dents, flatten takes bumps off, smooth removes single voxels and keeps a plane.
    v = slab();
    fill_box(v, {{-1, 10, -1}, {1, 11, 1}}, EditMode::Remove, 0);
    stroke(v, SculptBrush::Clay, {{0, 9, 0}}, 8, 1);
    CHECK(height(v, 0, 0) >= 11);
    v = slab();
    fill_box(v, {{-1, 12, -1}, {1, 13, 1}}, EditMode::Add, 5);
    for (u32 i = 0; i < 6; ++i) {
        stroke(v, SculptBrush::Flatten, {{0, 11, 0}}, 8, 1, 0, i);
    }
    CHECK(height(v, 0, 0) <= 12);
    v = slab();
    const u64 before = v.hash();
    CHECK_EQ(stroke(v, SculptBrush::Smooth, {{0, 11, 0}}, 6, 2), 0);
    CHECK_EQ(v.hash(), before);
    v.set({0, 12, 0}, 4);
    stroke(v, SculptBrush::Smooth, {{0, 11, 0}}, 6, 1);
    CHECK_EQ(v.hash(), before);

    // Inflate against a naive distance: a lone voxel far inside the brush becomes a ball.
    v.clear();
    v.set({5, 5, 5}, 2);
    stroke(v, SculptBrush::Inflate, {{5, 5, 5}}, 40, 3);
    bool ball = true;
    for (i32 y = 0; y <= 10; ++y) {
        for (i32 z = 0; z <= 10; ++z) {
            for (i32 x = 0; x <= 10; ++x) {
                const i32 d2 = (x - 5) * (x - 5) + (y - 5) * (y - 5) + (z - 5) * (z - 5);
                ball &= (v.get({x, y, z}) == 2) == (d2 <= 9);
            }
        }
    }
    CHECK(ball);
    stroke(v, SculptBrush::Inflate, {{5, 5, 5}}, 40, -8);
    CHECK_EQ(v.count(), 0);

    // Grab pulls a connected spike up to the target.
    v = slab();
    stroke(v, SculptBrush::Grab, {{0, 11, 0}, {0, 26, 0}}, 7, 1);
    CHECK_EQ(height(v, 0, 0), 26);
    CHECK_EQ(height(v, 12, 0), 11);
    bool connected = true;
    for (i32 y = 0; y <= 26; ++y) {
        connected &= v.get({0, y, 0}) != 0;
    }
    CHECK(connected);

    // Pushed inwards the same brush leaves a dent.
    v = slab();
    stroke(v, SculptBrush::Grab, {{0, 11, 0}, {0, 6, 0}}, 7, 1);
    CHECK_EQ(height(v, 0, 0), 6);
    CHECK_EQ(height(v, 12, 0), 11);

    // Pinch narrows a ridge, crease cuts below the surface.
    voxel::Volume ridge = slab();
    fill_box(ridge, {{-5, 12, -20}, {5, 16, 20}}, EditMode::Add, 4);
    voxel::Volume pinched = ridge;
    stroke(pinched, SculptBrush::Pinch, {{0, 16, 0}}, 12, 3);
    CHECK(height(pinched, 5, 0) < 16);
    CHECK_EQ(height(pinched, 0, 0), 16);
    v = slab();
    stroke(v, SculptBrush::Crease, {{0, 11, 0}}, 8, 4);
    CHECK(height(v, 0, 0) < 9);
    CHECK_EQ(height(v, 9, 0), 11);

    // Empty space stays empty; normals point outwards.
    voxel::Volume none;
    for (u32 b = 0; b < static_cast<u32>(SculptBrush::Count); ++b) {
        CHECK_EQ(stroke(none, static_cast<SculptBrush>(b), {{0, 0, 0}, {5, 0, 0}}, 5, 2), 0);
    }
    f32 n[3];
    v = slab();
    CHECK(sculpt_normal(v, {0, 11, 0}, 6, n));
    CHECK(n[1] > 0.99f);
    CHECK(sculpt_normal(v, {20, 5, 0}, 3, n));
    CHECK(n[0] > 0.99f);
    CHECK(!sculpt_normal(none, {0, 0, 0}, 6, n));
}

void test_generators(test::Runner& t) {
    t.begin("generate: generators");
    // A straight profile is a cylinder; compare with the definition.
    LatheDesc d;
    d.profile = {{{5.5f, 0, 0}, 0}, {{5.5f, 7, 0}, 0}};
    d.at = {40, -3, 8};
    voxel::Volume v;
    const u64 made = lathe(v, d, EditMode::Add, 2);
    CHECK_EQ(made, v.count());
    bool same = true;
    for (i32 y = -6; y <= 8; ++y) {
        for (i32 z = -10; z <= 10; ++z) {
            for (i32 x = -10; x <= 10; ++x) {
                const bool in = y >= 0 && y < 7 && static_cast<f32>(x * x + z * z) < 5.5f * 5.5f;
                same &= (v.get(IVec3{40 + x, -3 + y, 8 + z}) != 0) == in;
            }
        }
    }
    CHECK(same);
    // Even: two voxels around the axis; along X.
    v.clear();
    d = {};
    d.profile = {{{1, 0, 0}, 0}, {{1, 3, 0}, 0}};
    d.even = true;
    d.axis = 0;
    lathe(v, d, EditMode::Add, 1);
    CHECK_EQ(v.count(), 12);
    CHECK(v.bounds() == (IBox{{0, -1, -1}, {2, 0, 0}}));
    // A closed outline has a hole; removing works too.
    v.clear();
    d = {};
    d.profile = {{{4, 0, 0}, 0}, {{8, 0, 0}, 0}, {{8, 2, 0}, 0}, {{4, 2, 0}, 0}};
    d.closed = true;
    lathe(v, d, EditMode::Add, 1);
    CHECK_EQ(v.get({0, 0, 0}), 0);
    CHECK_EQ(v.get({6, 1, 0}), 1);
    lathe(v, d, EditMode::Remove, 0);
    CHECK_EQ(v.count(), 0);

    // A tube is one piece whatever its radius and direction, and passes through its points.
    for (const f32 r : {0.0f, 0.5f, 3.0f}) {
        std::vector<CurvePoint> pts{
            {{0, 0, 0}, r}, {{13, 5, -7}, r}, {{20, 30, 4}, r * 0.5f}, {{-9, 22, 19}, r}},
            samples;
        sample_curve(pts, true, false, 1.0f, &samples);
        Model m = Model::make_default("t");
        Part& part = m.parts[0];
        CHECK(tube(part.volume, samples, EditMode::Add, 1) <= tube_work(samples));
        u64 largest = 0;
        CHECK_EQ(count_components(m, &part, part.volume.bounds(), 1u << 24, &largest), 1);
        for (const CurvePoint& p : pts) {
            CHECK(part.volume.get(
                      {static_cast<i32>(p.p.x), static_cast<i32>(p.p.y), static_cast<i32>(p.p.z)}) != 0);
        }
    }
}

std::string png_of(i32 w, i32 h, const std::vector<u32>& px) {
    std::string out;
    stbi_write_png_to_func(
        [](void* ctx, void* data, int size) {
            static_cast<std::string*>(ctx)->append(static_cast<const char*>(data), static_cast<usize>(size));
        },
        &out, w, h, 4, px.data(), w * 4);
    return out;
}

void test_images(test::Runner& t) {
    t.begin("generate: images");
    const u32 R = pack_rgba(255, 0, 0, 255), G = pack_rgba(0, 255, 0, 255), B = pack_rgba(0, 0, 255, 255),
              T = pack_rgba(9, 9, 9, 0);
    Image img;
    std::string error;
    const std::string png = png_of(3, 2, {R, G, T, B, B, R});
    CHECK(decode_image(png, &img, &error));
    CHECK_EQ(img.width, 3);
    CHECK_EQ(img.at(1, 0), G);
    CHECK(!decode_image("not a picture", &img, &error));
    CHECK(!decode_image(png.substr(0, 40), &img, &error));

    // Upright when looked at from the front: the first row is on top, columns go to +X.
    CHECK(decode_image(png, &img, &error));
    Model m = Model::make_default("i");
    std::vector<u16> colors;
    CHECK(quantize_to_palette(m, img.pixels, 32, &colors, &error));
    voxel::Volume& v = m.parts[0].volume;
    ImageDesc d;
    d.at = {5, 1, 2};
    d.depth = 2;
    CHECK_EQ(image_voxels(v, img, colors, d, EditMode::Add), 10);
    CHECK_EQ(v.get({5, 2, 2}), colors[0]);
    CHECK_EQ(v.get({6, 2, 3}), colors[1]);
    CHECK_EQ(v.get({7, 2, 2}), 0);
    CHECK_EQ(v.get({7, 1, 2}), colors[5]);
    CHECK_EQ(colors[0], colors[5]);

    // Heights by brightness, stacked layers.
    v.clear();
    img = {2, 1, {pack_rgba(0, 0, 0, 255), pack_rgba(255, 255, 255, 255)}};
    d = {ImageAs::Height, 1, 9, 1, {}};
    image_voxels(v, img, {1, 2}, d, EditMode::Add);
    CHECK_EQ(height(v, 0, 0), 0);
    CHECK_EQ(height(v, 1, 0), 8);
    v.clear();
    img = {1, 3, {R, G, B}};
    d = {ImageAs::Layers, 1, 1, 3, {}};
    image_voxels(v, img, {1, 2, 3}, d, EditMode::Add);
    CHECK_EQ(v.get({0, 2, 0}), 1);
    CHECK_EQ(v.get({0, 0, 0}), 3);

    // Many colours are reduced to the limit, and close to the originals; order does not matter.
    std::vector<u32> many;
    for (u32 i = 0; i < 4096; ++i) {
        many.push_back(pack_rgba((i & 15) * 17, (i >> 4 & 15) * 17, (i >> 8 & 15) * 17, 255));
    }
    Model a = Model::make_default("a"), b = Model::make_default("b");
    const usize base = a.palette.size();
    CHECK(quantize_to_palette(a, many, 64, &colors, &error));
    CHECK(a.palette.size() - base <= 64 && a.palette.size() - base >= 32);
    f64 err = 0;
    for (usize i = 0; i < many.size(); ++i) {
        err += std::abs(static_cast<i32>(many[i] & 0xFF) - static_cast<i32>(a.palette[colors[i]].r));
    }
    CHECK(err / 4096 < 40);
    std::vector<u32> reversed(many.rbegin(), many.rend());
    std::vector<u16> colors2;
    CHECK(quantize_to_palette(b, reversed, 64, &colors2, &error));
    CHECK_EQ(a.palette.size(), b.palette.size());
    CHECK(std::equal(colors.begin(), colors.end(), colors2.rbegin()));
    // Only existing colours.
    CHECK(quantize_to_palette(b, {R}, 0, &colors2, &error));
    CHECK_EQ(a.palette.size(), b.palette.size());
    const Image big = resize_image(img, 4, 6);
    CHECK_EQ(big.at(3, 5), B);
    CHECK_EQ(big.at(0, 0), R);
}

void test_colouring(test::Runner& t) {
    t.begin("generate: colouring");
    Model m = Model::make_default("c");
    voxel::Volume& v = m.parts[0].volume;
    fill_box(v, {{0, 0, 0}, {19, 20, 19}}, EditMode::Add, 1);
    GradientDesc g;
    CHECK(blend_colors(m, {1, 6}, 5, &g.table));
    CHECK_EQ(g.table.size(), 5);
    CHECK_EQ(g.table.front(), 1);
    CHECK_EQ(g.table.back(), 6);
    g.from = {0, 0, 0};
    g.to = {0, 20, 0};
    PaintFilter f;
    f.box = v.bounds();
    const u64 count = v.count();
    gradient(v, g, f);
    CHECK_EQ(v.count(), count);
    CHECK_EQ(v.get({3, 0, 3}), 1);
    CHECK_EQ(v.get({3, 10, 3}), g.table[2]);
    CHECK_EQ(v.get({3, 20, 3}), 6);

    // Noise: the share of changed voxels, only the asked colours, the same with the same seed.
    voxel::Volume w;
    fill_box(w, {{0, 0, 0}, {31, 31, 31}}, EditMode::Add, 2);
    ColorNoiseDesc n;
    n.rows = {{3, 4}};
    n.amount = 0.25f;
    n.seed = 5;
    f = {};
    f.box = w.bounds();
    voxel::Volume w2 = w;
    const u64 changed = color_noise(w, n, f);
    CHECK(changed > 32768 / 5 && changed < 32768 / 3);
    color_noise(w2, n, f);
    CHECK_EQ(w.hash(), w2.hash());
    n.amount = 1;
    n.scale = 8;
    n.rows = {{3, 4, 5}};
    color_noise(w, n, f);
    std::set<u16> seen;
    w.visit_box(w.bounds(), [&](IVec3, u16 c) { seen.insert(c); });
    CHECK_EQ(seen.size(), 3);
    // A filter by colour and by mask.
    voxel::Volume mask;
    mask.set({0, 0, 0}, 1);
    w.set({0, 0, 0}, 9);
    w.set({1, 0, 0}, 9);
    f.mask = &mask;
    f.only = 9;
    n.rows = {{10}};
    n.scale = 1;
    CHECK_EQ(color_noise(w, n, f), 1);
    CHECK_EQ(w.get({1, 0, 0}), 9);

    std::vector<u16> shades;
    CHECK(color_shades(m, 4, 0.2f, 5, &shades));
    CHECK_EQ(shades[2], 4);
    CHECK(m.palette[shades[0]].r <= m.palette[4].r && m.palette[shades[4]].r >= m.palette[4].r);
}

} // namespace

void run_generate_tests(test::Runner& t) {
    test_sculpt(t);
    test_generators(t);
    test_images(t);
    test_colouring(t);
}

// Native tests of phase 3 E5 that need no GPU: glass in the mesher, the GIF encoder, overlapping parts,
// mirrored poses and clips.
#include "mesh/mesher.h"
#include "model/check.h"
#include "model/model.h"
#include "render/gif.h"
#include "test.h"
#include "voxel/volume.h"

#include <cmath>
#include <memory>

using namespace vf;
using namespace vf::model;

namespace {

// A plain GIF reader for the subset the encoder writes: every frame as shown, RGBA.
bool read_gif(const std::string& s, u32* w, u32* h, std::vector<std::vector<u8>>* frames,
              std::vector<u32>* delays) {
    const auto* d = reinterpret_cast<const u8*>(s.data());
    auto u16_at = [&](usize i) { return u32{d[i]} | u32{d[i + 1]} << 8; };
    if (s.size() < 800 || s.substr(0, 6) != "GIF89a" || d[10] != 0xF7) {
        return false;
    }
    *w = u16_at(6), *h = u16_at(8);
    const u8* palette = d + 13;
    usize i = 13 + 768;
    std::vector<u8> canvas(usize{*w} * *h * 4);
    bool clear = false;
    u32 empty = 256;
    while (i < s.size() && d[i] != 0x3B) {
        if (d[i] == 0x21) {
            if (d[i + 1] == 0xF9) {
                clear = (d[i + 3] >> 2 & 7) == 2;
                delays->push_back(u16_at(i + 4));
                empty = (d[i + 3] & 1) != 0 ? d[i + 6] : 256u;
            }
            i += 2;
            while (d[i] != 0) {
                i += usize{d[i]} + 1;
            }
            ++i;
            continue;
        }
        if (d[i] != 0x2C || d[i + 9] != 0 || d[i + 10] != 8) {
            return false;
        }
        i += 11;
        std::string bytes;
        while (d[i] != 0) {
            bytes.append(s, i + 1, d[i]);
            i += usize{d[i]} + 1;
        }
        ++i;
        std::vector<std::vector<u8>> table;
        auto reset = [&] {
            table.clear();
            for (u32 c = 0; c < 258; ++c) {
                table.push_back({static_cast<u8>(c)});
            }
        };
        reset();
        std::vector<u8> px, prev;
        u32 size = 9, bits = 0, n = 0;
        bool end = false;
        for (usize b = 0; b < bytes.size() && !end; ++b) {
            bits |= u32{static_cast<u8>(bytes[b])} << n;
            n += 8;
            while (n >= size && !end) {
                const u32 code = bits & ((1u << size) - 1);
                bits >>= size;
                n -= size;
                if (code == 256) {
                    reset();
                    size = 9;
                    prev.clear();
                    continue;
                }
                if (code == 257) {
                    end = true;
                    continue;
                }
                std::vector<u8> cur;
                if (code < table.size()) {
                    cur = table[code];
                } else if (code == table.size() && !prev.empty()) {
                    cur = prev;
                    cur.push_back(prev[0]);
                } else {
                    return false;
                }
                px.insert(px.end(), cur.begin(), cur.end());
                if (!prev.empty() && table.size() < 4096) {
                    prev.push_back(cur[0]);
                    table.push_back(prev);
                    if (table.size() == usize{1} << size && size < 12) {
                        ++size;
                    }
                }
                prev = cur;
            }
        }
        if (!end || px.size() != usize{*w} * *h) {
            return false;
        }
        for (usize k = 0; k < px.size(); ++k) {
            if (px[k] != empty) {
                for (usize c = 0; c < 3; ++c) {
                    canvas[k * 4 + c] = palette[usize{px[k]} * 3 + c];
                }
                canvas[k * 4 + 3] = 255;
            }
        }
        frames->push_back(canvas);
        if (clear) {
            std::fill(canvas.begin(), canvas.end(), u8{0});
        }
    }
    return i + 1 == s.size();
}

void gif_tests(test::Runner& t) {
    t.begin("render: GIF files");
    constexpr u32 kW = 200, kH = 150;
    // Few colours: exact. The second frame changes a corner, the third is noise of the same colours.
    std::vector<render::GifFrame> film(3);
    const u8 colors[4][3] = {{10, 20, 30}, {250, 240, 8}, {130, 0, 255}, {0, 200, 90}};
    u32 seed = 7;
    for (u32 f = 0; f < 3; ++f) {
        film[f].delay = 3 + f;
        film[f].rgba.resize(usize{kW} * kH * 4);
        for (u32 i = 0; i < kW * kH; ++i) {
            seed = seed * 1664525u + 1013904223u;
            const u32 c = f == 2 ? seed >> 30 : f == 1 && i % kW < 20 && i / kW < 9 ? 2u : i / 900 % 2;
            for (usize k = 0; k < 3; ++k) {
                film[f].rgba[i * 4 + k] = colors[c][k];
            }
            film[f].rgba[i * 4 + 3] = f == 0 && i < 50 ? u8{0} : u8{255};
        }
    }
    u32 w = 0, h = 0;
    std::vector<std::vector<u8>> back;
    std::vector<u32> delays;
    const std::string solid = render::encode_gif(film, kW, kH, false, true);
    VF_CHECK(t, read_gif(solid, &w, &h, &back, &delays));
    VF_CHECK(t, w == kW && h == kH && back.size() == 3 && delays == (std::vector<u32>{3, 4, 5}));
    auto same_rgb = [&](usize f) {
        for (usize i = 0; i < back[f].size(); ++i) {
            if (i % 4 != 3 && back[f][i] != film[f].rgba[i]) {
                return false;
            }
        }
        return true;
    };
    VF_CHECK(t, back.size() == 3 && same_rgb(0) && same_rgb(1) && same_rgb(2));
    back.clear(), delays.clear();
    VF_CHECK(t, read_gif(render::encode_gif(film, kW, kH, true, false), &w, &h, &back, &delays));
    VF_CHECK(t, back.size() == 3 && back[0][3] == 0 && back[0][60 * 4 + 3] == 255 && back[1][3] == 255);
    // Many colours: 255 of them stay close.
    std::vector<render::GifFrame> smooth(1);
    smooth[0].rgba.resize(256 * 256 * 4);
    for (u32 i = 0; i < 65536; ++i) {
        const u8 px[4] = {static_cast<u8>(i & 255), static_cast<u8>(i >> 8), 100, 255};
        std::copy(px, px + 4, smooth[0].rgba.begin() + i * 4);
    }
    back.clear(), delays.clear();
    VF_CHECK(t, read_gif(render::encode_gif(smooth, 256, 256, false, true), &w, &h, &back, &delays));
    int worst = 0;
    for (usize i = 0; !back.empty() && i < back[0].size(); ++i) {
        worst = std::max(worst, std::abs(back[0][i] - smooth[0].rgba[i]));
    }
    VF_CHECK(t, back.size() == 1 && worst <= 24);
}

void glass_tests(test::Runner& t) {
    t.begin("mesh: glass");
    auto s = std::make_unique<mesh::Scratch>();
    auto m = std::make_unique<mesh::BrickMesh>();
    std::vector<u64> glass(1024);
    glass[0] = 1u << 5; // colour 5
    auto count = [&](const voxel::Volume& v, const u64* mask, u16 color) {
        mesh::gather(v, {0, 0, 0}, s.get());
        mesh::mesh_brick(s.get(), m.get(), mask);
        u32 n = 0;
        for (const mesh::Quad& q : m->quads) {
            n += (q.b & 0xFFFF) == color ? 1u : 0u;
        }
        return n;
    };
    voxel::Volume v;
    v.set({5, 5, 5}, 1); // stone in a glass box
    for (const IVec3 d : {IVec3{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}) {
        v.set(IVec3{5, 5, 5} + d, 5);
    }
    VF_CHECK(t, count(v, nullptr, 1) == 0);                                     // opaque: the stone is buried
    VF_CHECK(t, count(v, glass.data(), 1) == 6);                                // seen through the glass
    VF_CHECK(t, count(v, glass.data(), 5) == 30 && count(v, nullptr, 5) == 30); // glass: outer faces only
    mesh::mesh_brick(s.get(), m.get(), glass.data());
    const u32 bit = mesh::padded_index(7, 6, 6), stone = mesh::padded_index(6, 6, 6);
    VF_CHECK(t, (m->occupancy[bit >> 5] >> (bit & 31) & 1) == 0);
    VF_CHECK(t, (m->occupancy[stone >> 5] >> (stone & 31) & 1) == 1);

    Model model = Model::make_default("glass");
    VF_CHECK(t, glass_mask(model).empty());
    PaletteEntry g;
    g.material = Material::Glass;
    model.palette.resize(70);
    model.palette[69] = g;
    VF_CHECK(t, glass_mask(model).size() == 1024 && glass_mask(model)[1] == u64{1} << 5);
}

Part& add_part(Model& m, const char* name, IVec3 offset, IBox box, u16 color) {
    Part p;
    p.id = m.next_part_id++;
    p.name = name;
    p.offset = offset;
    p.volume.fill_box(box, color);
    m.parts.push_back(std::move(p));
    return m.parts.back();
}

void overlap_tests(test::Runner& t) {
    t.begin("model: overlapping parts");
    Model m = Model::make_default("face");
    m.parts[0].volume.fill_box({{0, 0, 0}, {9, 9, 9}}, 1);
    add_part(m, "mouth", {3, 2, 9}, {{0, 0, 0}, {3, 0, 0}}, 2);
    std::vector<Overlap> o = find_overlaps(m);
    VF_CHECK(t, o.size() == 1 && o[0].voxels == 4 && o[0].a == m.parts[0].id && o[0].b == m.parts[1].id);
    VF_CHECK(t, o.size() == 1 && o[0].sample.z == 9 && o[0].sample.y == 2);
    m.parts[1].offset = {3, 2, 10}; // in front of the face
    VF_CHECK(t, find_overlaps(m).empty());
    m.parts[1].offset = {3, 2, 5}; // buried
    VF_CHECK(t, find_overlaps(m).empty());
    m.parts[1].offset = {3, 2, 9};
    m.parts[1].volume.fill_box({{0, 0, 0}, {3, 0, 0}}, 1); // the same colour: nothing to see
    VF_CHECK(t, find_overlaps(m).empty());
    // Frames: hidden at rest and never shown with the body.
    m.parts[1].volume.fill_box({{0, 0, 0}, {3, 0, 0}}, 2);
    m.parts[1].visible = false;
    Clip c;
    c.id = m.rig.next_clip_id++;
    c.length = 10;
    c.set_visible(m.parts[1].id, {0, false});
    c.set_visible(m.parts[1].id, {5, true});
    c.set_visible(m.parts[0].id, {0, true});
    c.set_visible(m.parts[0].id, {5, false});
    m.rig.clips.push_back(c);
    VF_CHECK(t, find_overlaps(m).empty());
    m.rig.clips[0].set_visible(m.parts[0].id, {6, true});
    VF_CHECK(t, find_overlaps(m).size() == 1);
}

bool near(const Vec3& a, const Vec3& b) {
    return std::abs(a[0] - b[0]) < 1e-3f && std::abs(a[1] - b[1]) < 1e-3f && std::abs(a[2] - b[2]) < 1e-3f;
}

void mirror_tests(test::Runner& t) {
    t.begin("rig: left and right");
    Rig r;
    r.bones = {{1, "spine", 0, {0, 0, 0}, {0, 8, 0}},        {2, "arm.L", 1, {4, 7, 1}, {12, 7, 1}},
               {3, "arm.R", 1, {-4, 7, 1}, {-12, 7, 1}},     {4, "left_leg", 1, {2, 0, 0}, {2, -6, 0}},
               {5, "right_leg", 1, {-2, 0, 0}, {-2, -6, 0}}, {6, "lamp", 1, {0, 9, 0}, {0, 10, 0}},
               {7, "tail_l", 1, {0, 9, 0}, {0, 10, 0}}};
    VF_CHECK(t, counterpart(r, 1) == 1 && counterpart(r, 2) == 3 && counterpart(r, 3) == 2);
    VF_CHECK(t, counterpart(r, 4) == 5 && counterpart(r, 5) == 4 && counterpart(r, 6) == 6);
    VF_CHECK(t, counterpart(r, 7) == 7); // there is no tail_r

    // The mirrored pose moves the mirrored points to the mirrored places.
    Pose p;
    p.set({1, {1, 2, 3}, {10, 20, 30}, {1, 1, 1}});
    p.set({2, {0.5f, 0, -1}, {-35, 50, 70}, {1, 2, 1}});
    const Pose q = mirror_pose(r, p, {});
    std::vector<Affine> a, b;
    bone_matrices(r, p, &a);
    bone_matrices(r, q, &b);
    for (const Vec3 v : {Vec3{9, 6, 2}, Vec3{4, 0, -3}}) {
        const Vec3 arm = a[1].point(v), back = b[2].point({-v[0], v[1], v[2]});
        VF_CHECK(t, near({-arm[0], arm[1], arm[2]}, back));
    }
    VF_CHECK(t, mirror_pose(r, q, {}) == p);
    const Pose half = mirror_pose(r, p, {3}); // only the other arm: both raised
    VF_CHECK(t, half.get(2) == p.get(2) && half.get(3) == mirrored(p.get(2), 3) && half.get(1) == p.get(1));

    // The other leg of a walk: half a cycle later, closed at the seam.
    Clip c;
    c.length = 24;
    for (const auto& [f, x] : {std::pair{0, 30.0f}, {6, 0.0f}, {12, -30.0f}, {18, 5.0f}, {24, 30.0f}}) {
        Key k;
        k.frame = f;
        k.value = {x, 4, 0};
        c.set_key(4, Channel::Rotation, k);
    }
    const Clip w = mirror_clip(r, c, {5}, 12);
    const Track *left = w.find_track(4, Channel::Rotation), *right = w.find_track(5, Channel::Rotation);
    VF_CHECK(t, left && right && *left == *c.find_track(4, Channel::Rotation));
    for (i32 f = 0; right && f <= 24; ++f) {
        const Vec3 l = sample(*left, static_cast<f32>((f + 12) % 24), true, 24);
        VF_CHECK(t, near(sample(*right, static_cast<f32>(f), true, 24), {l[0], -l[1], -l[2]}));
    }
    // An odd shift puts the seam between keys: a key is added there.
    const Clip odd = mirror_clip(r, c, {5}, -3);
    const Track* o = odd.find_track(5, Channel::Rotation);
    VF_CHECK(t, o && o->keys.front().frame == 0 && o->keys.back().frame == 24 &&
                    o->keys.front().value == o->keys.back().value);
    VF_CHECK(t, o && near(sample(*o, 3, true, 24), {0, -4, 0}));
    VF_CHECK(t, mirror_clip(r, mirror_clip(r, c, {}, 0), {}, 0) == c);
}

} // namespace

void run_render_tests(test::Runner& t) {
    gif_tests(t);
    glass_tests(t);
    overlap_tests(t);
    mirror_tests(t);
}

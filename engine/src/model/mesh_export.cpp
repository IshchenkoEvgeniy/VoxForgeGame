#include "model/mesh_export.h"

#include "core/json.h"
#include "mesh/mesher.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <memory>
#include <stb_image_write.h>
#include <tuple>
#include <unordered_map>

namespace vf::model {
namespace {

constexpr u64 kMaxQuads = 16u << 20; // 64 M vertices: about 2 GB of glTF

struct Quad {
    IVec3 corner[4]; // counter-clockwise from outside, voxel corners in part coordinates
    u8 face;         // mesh::Face
    u16 color;
};

void part_quads(const Part& part, const std::vector<u64>& glass, mesh::Scratch* scratch,
                std::vector<Quad>* out) {
    constexpr IVec3 kUnit[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    auto scaled = [](IVec3 v, i32 k) { return IVec3{v.x * k, v.y * k, v.z * k}; };
    mesh::BrickMesh bm;
    const voxel::Volume& volume = part.shown();
    for (const IVec3 brick : volume.sorted_bricks()) {
        mesh::gather(volume, brick, scratch);
        mesh::mesh_brick(scratch, &bm, glass.empty() ? nullptr : glass.data());
        for (const mesh::Quad& q : bm.quads) {
            const u32 face = q.a >> 25 & 7, axis = face / 2;
            const IVec3 local{static_cast<i32>(q.a & 31), static_cast<i32>(q.a >> 5 & 31),
                              static_cast<i32>(q.a >> 10 & 31)};
            const IVec3 u = scaled(kUnit[axis == 0 ? 1 : 0], static_cast<i32>(q.a >> 15 & 31) + 1);
            const IVec3 v = scaled(kUnit[axis == 2 ? 1 : 2], static_cast<i32>(q.a >> 20 & 31) + 1);
            IVec3 p = scaled(brick, voxel::kBrickSize) + local;
            const bool positive = (face & 1) == 0;
            if (positive) {
                p = p + kUnit[axis];
            }
            Quad r;
            r.face = static_cast<u8>(face);
            r.color = static_cast<u16>(q.b & 0xFFFF);
            // u x v points to +X, -Y, +Z.
            const bool keep = positive == (axis != 1);
            r.corner[0] = p;
            r.corner[1] = p + (keep ? u : v);
            r.corner[2] = p + u + v;
            r.corner[3] = p + (keep ? v : u);
            out->push_back(r);
        }
    }
}

f32 normal_axis(u32 face, u32 axis) {
    return face / 2 == axis ? ((face & 1) == 0 ? 1.0f : -1.0f) : 0.0f;
}

void append_f32(std::string& out, f32 v) {
    char b[4];
    std::memcpy(b, &v, 4);
    out.append(b, 4);
}
void append_u32(std::string& out, u32 v) {
    char b[4];
    std::memcpy(b, &v, 4);
    out.append(b, 4);
}
void align4(std::string& out, char fill) {
    out.append((4 - out.size() % 4) % 4, fill);
}

std::string base64(std::string_view data) {
    static constexpr char kChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(data.size() / 3 * 4 + 4);
    for (usize i = 0; i < data.size(); i += 3) {
        u32 v = 0;
        const usize n = std::min<usize>(3, data.size() - i);
        for (usize k = 0; k < 3; ++k) {
            v = v << 8 | (k < n ? static_cast<u8>(data[i + k]) : 0u);
        }
        for (usize k = 0; k < 4; ++k) {
            out += k <= n ? kChars[v >> (18 - 6 * k) & 63] : '=';
        }
    }
    return out;
}

// Palette colours that share a glTF material.
using MaterialKey = std::tuple<u8, f32, f32, bool>; // kind, roughness, emission, transparent
MaterialKey material_key(const PaletteEntry& e) {
    const f32 emission = e.material == Material::Emissive ? (e.emission > 0 ? e.emission : 1.0f) : 0.0f;
    return {static_cast<u8>(e.material), e.roughness, emission, e.a < 255 || e.material == Material::Glass};
}

bool nothing(const MeshStats& s, std::string* error) {
    if (s.quads == 0) {
        *error = "nothing to export: the model has no visible voxels";
        return true;
    }
    if (s.quads > kMaxQuads) {
        *error = std::format("the mesh has {} faces, the limit is {}", s.quads, kMaxQuads);
        return true;
    }
    return false;
}

// ---- skeleton and animations ----

// Unit quaternion x, y, z, w of a pure rotation.
std::array<f32, 4> quaternion(const Affine& r) {
    const auto& m = r.m;
    std::array<f32, 4> q{};
    const f32 trace = m[0][0] + m[1][1] + m[2][2];
    if (trace > 0) {
        const f32 s = std::sqrt(trace + 1) * 2;
        q = {(m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s, s / 4};
    } else {
        const usize i = m[0][0] > m[1][1] && m[0][0] > m[2][2] ? 0 : m[1][1] > m[2][2] ? 1 : 2;
        const usize j = (i + 1) % 3, k = (i + 2) % 3;
        const f32 s = std::sqrt(1 + m[i][i] - m[j][j] - m[k][k]) * 2;
        q[i] = s / 4;
        q[j] = (m[j][i] + m[i][j]) / s;
        q[k] = (m[k][i] + m[i][k]) / s;
        q[3] = (m[k][j] - m[j][k]) / s;
    }
    const f32 len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (f32& x : q) {
        x /= len;
    }
    return q;
}

// Is the part switched on and off by any clip?
bool animated_visibility(const Model& m, u32 part) {
    for (const Clip& c : m.rig.clips) {
        for (const VisibleTrack& t : c.visible) {
            if (t.part == part) {
                return true;
            }
        }
    }
    return false;
}

constexpr u64 kMaxAnimationFloats = 16'000'000;

} // namespace

bool export_gltf(const Model& m, bool binary, std::string* out, MeshStats* stats, std::string* error) {
    const usize n = m.parts.size();
    std::vector<std::vector<Quad>> quads(n);
    auto scratch = std::make_unique<mesh::Scratch>();
    const std::vector<u64> glass = glass_mask(m);
    *stats = {};
    std::vector<u8> switched(n);
    for (usize i = 0; i < n; ++i) {
        switched[i] = animated_visibility(m, m.parts[i].id);
        if (m.parts[i].visible || switched[i]) {
            part_quads(m.parts[i], glass, scratch.get(), &quads[i]);
            stats->quads += quads[i].size();
            stats->parts += !quads[i].empty();
            if (stats->quads > kMaxQuads) {
                break;
            }
        }
    }
    if (nothing(*stats, error)) {
        return false;
    }
    // Nodes: parts with voxels and the parents above them.
    auto index_of = [&](u32 id) {
        for (usize i = 0; i < n; ++i) {
            if (m.parts[i].id == id) {
                return static_cast<i32>(i);
            }
        }
        return -1;
    };
    std::vector<i32> parent(n), node(n, -1);
    std::vector<u8> used(n);
    for (usize i = 0; i < n; ++i) {
        parent[i] = m.parts[i].parent != 0 ? index_of(m.parts[i].parent) : -1;
    }
    for (usize i = 0; i < n; ++i) {
        usize guard = 0;
        for (i32 k = quads[i].empty() ? -1 : static_cast<i32>(i); k >= 0 && guard <= n; ++guard) {
            used[static_cast<usize>(k)] = 1;
            k = parent[static_cast<usize>(k)];
        }
    }
    i32 nodes = 0;
    for (usize i = 0; i < n; ++i) {
        node[i] = used[i] ? nodes++ : -1;
    }
    // Bones follow the parts; then a mesh node for each part that clips switch on and off.
    const Rig& rig = m.rig;
    const i32 first_bone = nodes;
    nodes += static_cast<i32>(rig.bones.size());
    auto bone_index = [&](u32 id) {
        for (usize i = 0; i < rig.bones.size(); ++i) {
            if (rig.bones[i].id == id) {
                return static_cast<i32>(i);
            }
        }
        return -1;
    };
    std::vector<i32> hang(n, -1), mesh_node(n, -1); // bone a part hangs under; -1: under its parent part
    for (usize i = 0; i < n; ++i) {
        const u32 bone = part_bone(m, m.parts[i]);
        if (bone != 0 && (parent[i] < 0 || part_bone(m, m.parts[static_cast<usize>(parent[i])]) != bone)) {
            hang[i] = bone_index(bone);
        }
        if (node[i] >= 0 && switched[i]) {
            mesh_node[i] = nodes++;
        }
    }

    // The palette as a texture, 256 colours a row.
    const u32 tex_w = 256, tex_h = static_cast<u32>((m.palette.size() + tex_w - 1) / tex_w);
    std::vector<u8> pixels(static_cast<usize>(tex_w) * tex_h * 4, 255);
    std::map<MaterialKey, u32> materials; // key -> glTF material, numbered in palette order
    std::vector<MaterialKey> material_list;
    std::vector<u32> color_material(m.palette.size());
    std::vector<u8> color_used(m.palette.size());
    for (const auto& list : quads) {
        for (const Quad& q : list) {
            color_used[q.color] = 1;
        }
    }
    for (usize i = 1; i < m.palette.size(); ++i) {
        const PaletteEntry& e = m.palette[i];
        pixels[4 * i] = e.r;
        pixels[4 * i + 1] = e.g;
        pixels[4 * i + 2] = e.b;
        // Glass that was never made transparent still has to look like glass elsewhere.
        pixels[4 * i + 3] = e.material == Material::Glass && e.a == 255 ? u8{100} : e.a;
        if (color_used[i]) {
            const auto [it, added] =
                materials.try_emplace(material_key(e), static_cast<u32>(material_list.size()));
            if (added) {
                material_list.push_back(it->first);
            }
            color_material[i] = it->second;
        }
    }

    std::string bin;
    stbi_write_png_to_func(
        [](void* ctx, void* data, int size) {
            static_cast<std::string*>(ctx)->append(static_cast<const char*>(data), static_cast<usize>(size));
        },
        &bin, static_cast<int>(tex_w), static_cast<int>(tex_h), 4, pixels.data(),
        static_cast<int>(tex_w * 4));
    const usize png_size = bin.size();
    align4(bin, '\0');

    JsonWriter views, accessors, meshes;
    views.begin_array();
    accessors.begin_array();
    meshes.begin_array();
    views.begin_object();
    views.key("buffer");
    views.u64(0);
    views.key("byteOffset");
    views.u64(0);
    views.key("byteLength");
    views.u64(png_size);
    views.end_object();
    u32 view_count = 1, accessor_count = 0, mesh_count = 0;
    std::vector<i32> mesh_of(n, -1);
    auto add_view = [&](usize offset, u32 target, u32 stride) {
        views.begin_object();
        views.key("buffer");
        views.u64(0);
        views.key("byteOffset");
        views.u64(offset);
        views.key("byteLength");
        views.u64(bin.size() - offset);
        if (stride != 0) {
            views.key("byteStride");
            views.u64(stride);
        }
        if (target != 0) {
            views.key("target");
            views.u64(target);
        }
        views.end_object();
        return view_count++;
    };
    auto add_accessor = [&](u32 view, u32 offset, u32 component, usize count, const char* type) {
        accessors.begin_object();
        accessors.key("bufferView");
        accessors.u64(view);
        accessors.key("byteOffset");
        accessors.u64(offset);
        accessors.key("componentType");
        accessors.u64(component);
        accessors.key("count");
        accessors.u64(count);
        accessors.key("type");
        accessors.string(type);
        return accessor_count++;
    };
    const f32 vs = m.voxel_size;
    for (usize i = 0; i < n; ++i) {
        std::vector<Quad>& list = quads[i];
        if (list.empty()) {
            continue;
        }
        std::stable_sort(list.begin(), list.end(), [&](const Quad& a, const Quad& b) {
            return color_material[a.color] < color_material[b.color];
        });
        mesh_of[i] = static_cast<i32>(mesh_count++);
        meshes.begin_object();
        meshes.key("name");
        meshes.string(m.parts[i].name);
        meshes.key("primitives");
        meshes.begin_array();
        for (usize begin = 0; begin < list.size();) {
            const u32 material = color_material[list[begin].color];
            usize end = begin;
            while (end < list.size() && color_material[list[end].color] == material) {
                ++end;
            }
            const usize offset = bin.size();
            IVec3 lo = list[begin].corner[0], hi = lo;
            for (usize k = begin; k < end; ++k) {
                const Quad& q = list[k];
                const f32 u = (static_cast<f32>(q.color % tex_w) + 0.5f) / static_cast<f32>(tex_w);
                const f32 v = (static_cast<f32>(q.color / tex_w) + 0.5f) / static_cast<f32>(tex_h);
                for (const IVec3 c : q.corner) {
                    lo = min3(lo, c);
                    hi = max3(hi, c);
                    append_f32(bin, static_cast<f32>(c.x) * vs);
                    append_f32(bin, static_cast<f32>(c.y) * vs);
                    append_f32(bin, static_cast<f32>(c.z) * vs);
                    for (u32 a = 0; a < 3; ++a) {
                        append_f32(bin, normal_axis(q.face, a));
                    }
                    append_f32(bin, u);
                    append_f32(bin, v);
                }
            }
            const usize count = (end - begin) * 4;
            const u32 vertices = add_view(offset, 34962, 32);
            const usize index_offset = bin.size();
            for (u32 k = 0; k < static_cast<u32>(end - begin); ++k) {
                for (const u32 c : {0u, 1u, 2u, 0u, 2u, 3u}) {
                    append_u32(bin, 4 * k + c);
                }
            }
            const u32 indices = add_view(index_offset, 34963, 0);
            const u32 pos = add_accessor(vertices, 0, 5126, count, "VEC3");
            for (const bool max : {false, true}) {
                const IVec3 c = max ? hi : lo;
                accessors.key(max ? "max" : "min");
                accessors.begin_array();
                for (const i32 x : {c.x, c.y, c.z}) {
                    accessors.f64(static_cast<f64>(static_cast<f32>(x) * vs));
                }
                accessors.end_array();
            }
            accessors.end_object();
            const u32 normal = add_accessor(vertices, 12, 5126, count, "VEC3");
            accessors.end_object();
            const u32 uv = add_accessor(vertices, 24, 5126, count, "VEC2");
            accessors.end_object();
            const u32 index = add_accessor(indices, 0, 5125, (end - begin) * 6, "SCALAR");
            accessors.end_object();
            meshes.begin_object();
            meshes.key("attributes");
            meshes.begin_object();
            meshes.key("POSITION");
            meshes.u64(pos);
            meshes.key("NORMAL");
            meshes.u64(normal);
            meshes.key("TEXCOORD_0");
            meshes.u64(uv);
            meshes.end_object();
            meshes.key("indices");
            meshes.u64(index);
            meshes.key("material");
            meshes.u64(material);
            meshes.end_object();
            begin = end;
        }
        meshes.end_array();
        meshes.end_object();
        list = {};
    }
    // Animations: every frame is sampled, so any player shows the same motion.
    JsonWriter animations;
    animations.begin_array();
    u64 floats = 0;
    for (const Clip& c : rig.clips) {
        const usize frames = static_cast<usize>(c.length) + 1;
        std::vector<u32> bones;
        for (const Track& t : c.tracks) {
            if (bones.empty() || bones.back() != t.bone) {
                bones.push_back(t.bone);
            }
        }
        floats += u64{frames} * (1 + bones.size() * 10);
        if (floats > kMaxAnimationFloats) {
            *error = std::format("clip '{}' is too long to export ({} frames)", c.name, c.length);
            return false;
        }
        std::vector<std::pair<const VisibleTrack*, usize>> shown; // with the part's index
        for (const VisibleTrack& t : c.visible) {
            const i32 i = index_of(t.part);
            if (i >= 0 && mesh_node[static_cast<usize>(i)] >= 0) {
                shown.emplace_back(&t, static_cast<usize>(i));
            }
        }
        if (bones.empty() && shown.empty()) {
            continue;
        }
        auto times = [&](usize count, auto&& frame_of) {
            const usize offset = bin.size();
            for (usize i = 0; i < count; ++i) {
                append_f32(bin, static_cast<f32>(frame_of(i)) / c.fps);
            }
            const u32 a = add_accessor(add_view(offset, 0, 0), 0, 5126, count, "SCALAR");
            accessors.key("min");
            accessors.begin_array();
            accessors.f64(static_cast<f64>(static_cast<f32>(frame_of(usize{0})) / c.fps));
            accessors.end_array();
            accessors.key("max");
            accessors.begin_array();
            accessors.f64(static_cast<f64>(static_cast<f32>(frame_of(count - 1)) / c.fps));
            accessors.end_array();
            accessors.end_object();
            return a;
        };
        JsonWriter samplers, channels;
        samplers.begin_array();
        channels.begin_array();
        u32 sampler = 0;
        auto add_channel = [&](u32 input, u32 output, const char* interpolation, i32 target,
                               const char* path) {
            samplers.begin_object();
            samplers.key("input");
            samplers.u64(input);
            samplers.key("output");
            samplers.u64(output);
            samplers.key("interpolation");
            samplers.string(interpolation);
            samplers.end_object();
            channels.begin_object();
            channels.key("sampler");
            channels.u64(sampler++);
            channels.key("target");
            channels.begin_object();
            channels.key("node");
            channels.i64(target);
            channels.key("path");
            channels.string(path);
            channels.end_object();
            channels.end_object();
        };
        if (!bones.empty()) {
            const u32 input = times(frames, [](usize i) { return i; });
            std::vector<Pose> poses(frames);
            for (usize f = 0; f < frames; ++f) {
                apply_clip(c, static_cast<f32>(f), &poses[f]);
            }
            for (const u32 id : bones) {
                const i32 index = bone_index(id);
                const Bone& b = rig.bones[static_cast<usize>(index)];
                const Bone* up = rig.find_bone(b.parent);
                for (const Channel ch : {Channel::Location, Channel::Rotation, Channel::Scale}) {
                    if (!c.find_track(id, ch)) {
                        continue;
                    }
                    const usize offset = bin.size();
                    std::array<f32, 4> last{0, 0, 0, 1};
                    for (usize f = 0; f < frames; ++f) {
                        const BonePose p = poses[f].get(id);
                        if (ch == Channel::Rotation) {
                            std::array<f32, 4> q = quaternion(rotation_matrix(p.rotation));
                            // The nearer of the two equal quaternions: players blend the short way.
                            const f32 d = q[0] * last[0] + q[1] * last[1] + q[2] * last[2] + q[3] * last[3];
                            for (f32& x : q) {
                                x = d < 0 ? -x : x;
                                append_f32(bin, x);
                            }
                            last = q;
                        } else {
                            for (usize a = 0; a < 3; ++a) {
                                append_f32(bin,
                                           ch == Channel::Scale
                                               ? p.scale[a]
                                               : (b.head[a] - (up ? up->head[a] : 0) + p.location[a]) * vs);
                            }
                        }
                    }
                    const u32 output = add_accessor(add_view(offset, 0, 0), 0, 5126, frames,
                                                    ch == Channel::Rotation ? "VEC4" : "VEC3");
                    accessors.end_object();
                    add_channel(input, output, "LINEAR", first_bone + index,
                                ch == Channel::Location   ? "translation"
                                : ch == Channel::Rotation ? "rotation"
                                                          : "scale");
                }
            }
        }
        for (const auto& [t, i] : shown) {
            // The first key also holds before it; a clip starts at 0 in every player.
            const usize lead = t->keys.front().frame > 0 ? 1 : 0;
            const usize count = t->keys.size() + lead;
            const u32 input = times(count, [&](usize k) { return k < lead ? 0 : t->keys[k - lead].frame; });
            const usize offset = bin.size();
            for (usize k = 0; k < count; ++k) {
                for (u32 a = 0; a < 3; ++a) {
                    append_f32(bin, t->keys[k < lead ? 0 : k - lead].visible ? 1.0f : 0.0f);
                }
            }
            const u32 output = add_accessor(add_view(offset, 0, 0), 0, 5126, count, "VEC3");
            accessors.end_object();
            add_channel(input, output, "STEP", mesh_node[i], "scale");
        }
        samplers.end_array();
        channels.end_array();
        animations.begin_object();
        animations.key("name");
        animations.string(c.name);
        animations.key("samplers");
        animations.raw(samplers.str());
        animations.key("channels");
        animations.raw(channels.str());
        animations.key("extras");
        animations.begin_object();
        animations.key("loop");
        animations.string(loop_name(c.loop));
        animations.key("duration");
        animations.f64(static_cast<f64>(static_cast<f32>(c.length) / c.fps));
        animations.key("events");
        animations.begin_array();
        for (const ClipEvent& ev : c.events) {
            animations.begin_object();
            animations.key("time");
            animations.f64(static_cast<f64>(static_cast<f32>(ev.frame) / c.fps));
            animations.key("name");
            animations.string(ev.name);
            animations.end_object();
        }
        animations.end_array();
        animations.end_object();
        animations.end_object();
        ++stats->clips;
    }
    animations.end_array();
    stats->bones = rig.bones.size();

    views.end_array();
    accessors.end_array();
    meshes.end_array();

    JsonWriter j;
    j.begin_object();
    j.key("asset");
    j.raw(R"({"version":"2.0","generator":"VoxForge"})");
    bool strength = false;
    for (const MaterialKey& k : material_list) {
        strength |= std::get<2>(k) > 1.0f;
    }
    if (strength) {
        j.key("extensionsUsed");
        j.raw(R"(["KHR_materials_emissive_strength"])");
    }
    j.key("scene");
    j.u64(0);
    j.key("scenes");
    j.begin_array();
    j.begin_object();
    j.key("name");
    j.string(m.name);
    j.key("nodes");
    j.begin_array();
    for (usize i = 0; i < n; ++i) {
        if (node[i] >= 0 && parent[i] < 0 && hang[i] < 0) {
            j.i64(node[i]);
        }
    }
    for (usize i = 0; i < rig.bones.size(); ++i) {
        if (rig.bones[i].parent == 0) {
            j.i64(first_bone + static_cast<i32>(i));
        }
    }
    j.end_array();
    j.end_object();
    j.end_array();
    j.key("nodes");
    j.begin_array();
    for (usize i = 0; i < n; ++i) {
        if (node[i] < 0) {
            continue;
        }
        const Part& p = m.parts[i];
        // Part offsets are in model coordinates, node ones relative to the parent node.
        Vec3 t{static_cast<f32>(p.offset.x), static_cast<f32>(p.offset.y), static_cast<f32>(p.offset.z)};
        if (hang[i] >= 0) {
            for (usize a = 0; a < 3; ++a) {
                t[a] -= rig.bones[static_cast<usize>(hang[i])].head[a];
            }
        } else if (parent[i] >= 0) {
            const IVec3 base = m.parts[static_cast<usize>(parent[i])].offset;
            t = {t[0] - static_cast<f32>(base.x), t[1] - static_cast<f32>(base.y),
                 t[2] - static_cast<f32>(base.z)};
        }
        j.begin_object();
        j.key("name");
        j.string(p.name);
        j.key("translation");
        j.begin_array();
        for (const f32 x : t) {
            j.f64(static_cast<f64>(x * vs));
        }
        j.end_array();
        if (mesh_of[i] >= 0 && mesh_node[i] < 0) {
            j.key("mesh");
            j.i64(mesh_of[i]);
        }
        bool open = false;
        for (usize k = 0; k < n; ++k) {
            if (node[k] >= 0 && parent[k] == static_cast<i32>(i) && hang[k] < 0) {
                if (!open) {
                    j.key("children");
                    j.begin_array();
                    open = true;
                }
                j.i64(node[k]);
            }
        }
        if (mesh_node[i] >= 0) {
            if (!open) {
                j.key("children");
                j.begin_array();
                open = true;
            }
            j.i64(mesh_node[i]);
        }
        if (open) {
            j.end_array();
        }
        j.end_object();
    }
    for (usize i = 0; i < rig.bones.size(); ++i) {
        const Bone& b = rig.bones[i];
        const Bone* up = rig.find_bone(b.parent);
        j.begin_object();
        j.key("name");
        j.string(b.name);
        j.key("translation");
        j.begin_array();
        for (usize a = 0; a < 3; ++a) {
            j.f64(static_cast<f64>((b.head[a] - (up ? up->head[a] : 0)) * vs));
        }
        j.end_array();
        std::vector<i32> children;
        for (usize k = 0; k < rig.bones.size(); ++k) {
            if (rig.bones[k].parent == b.id) {
                children.push_back(first_bone + static_cast<i32>(k));
            }
        }
        for (usize k = 0; k < n; ++k) {
            if (node[k] >= 0 && hang[k] == static_cast<i32>(i)) {
                children.push_back(node[k]);
            }
        }
        if (!children.empty()) {
            j.key("children");
            j.begin_array();
            for (const i32 k : children) {
                j.i64(k);
            }
            j.end_array();
        }
        j.end_object();
    }
    for (usize i = 0; i < n; ++i) {
        if (mesh_node[i] < 0) {
            continue;
        }
        j.begin_object();
        j.key("name");
        j.string(m.parts[i].name + ".mesh");
        if (mesh_of[i] >= 0) {
            j.key("mesh");
            j.i64(mesh_of[i]);
        }
        if (!m.parts[i].visible) {
            j.key("scale");
            j.raw("[0,0,0]");
        }
        j.end_object();
    }
    j.end_array();
    if (stats->clips > 0) {
        j.key("animations");
        j.raw(animations.str());
    }
    j.key("materials");
    j.begin_array();
    for (const auto& [kind, roughness, emission, transparent] : material_list) {
        j.begin_object();
        j.key("name");
        j.string(std::format("{}_{:.2f}", material_name(static_cast<Material>(kind)), roughness));
        j.key("pbrMetallicRoughness");
        j.begin_object();
        j.key("baseColorTexture");
        j.raw(R"({"index":0})");
        j.key("metallicFactor");
        j.f64(static_cast<Material>(kind) == Material::Metal ? 1.0 : 0.0);
        j.key("roughnessFactor");
        j.f64(static_cast<f64>(roughness));
        j.end_object();
        if (transparent) {
            j.key("alphaMode");
            j.string("BLEND");
        }
        if (emission > 0) {
            j.key("emissiveTexture");
            j.raw(R"({"index":0})");
            const f64 factor = std::min(static_cast<f64>(emission), 1.0);
            j.key("emissiveFactor");
            j.begin_array();
            j.f64(factor);
            j.f64(factor);
            j.f64(factor);
            j.end_array();
            if (emission > 1.0f) {
                j.key("extensions");
                j.raw(std::format(R"({{"KHR_materials_emissive_strength":{{"emissiveStrength":{}}}}})",
                                  emission));
            }
        }
        j.end_object();
    }
    j.end_array();
    j.key("textures");
    j.raw(R"([{"sampler":0,"source":0}])");
    j.key("samplers");
    j.raw(R"([{"magFilter":9728,"minFilter":9728,"wrapS":33071,"wrapT":33071}])");
    j.key("images");
    j.raw(R"([{"name":"palette","mimeType":"image/png","bufferView":0}])");
    j.key("meshes");
    j.raw(meshes.str());
    j.key("accessors");
    j.raw(accessors.str());
    j.key("bufferViews");
    j.raw(views.str());
    j.key("buffers");
    j.begin_array();
    j.begin_object();
    j.key("byteLength");
    j.u64(bin.size());
    if (!binary) {
        j.key("uri");
        j.string("data:application/octet-stream;base64," + base64(bin));
    }
    j.end_object();
    j.end_array();
    j.end_object();
    std::string json = j.take();
    if (!binary) {
        *out = std::move(json);
        return true;
    }
    align4(json, ' ');
    const u64 total = 12 + 8 + json.size() + 8 + bin.size();
    if (total > 0xFFFFFFFFull) {
        *error = "the file would exceed 4 GB, the limit of .glb";
        return false;
    }
    out->clear();
    out->reserve(total);
    append_u32(*out, 0x46546C67); // "glTF"
    append_u32(*out, 2);
    append_u32(*out, static_cast<u32>(total));
    append_u32(*out, static_cast<u32>(json.size()));
    append_u32(*out, 0x4E4F534A); // "JSON"
    *out += json;
    append_u32(*out, static_cast<u32>(bin.size()));
    append_u32(*out, 0x004E4942); // "BIN"
    *out += bin;
    return true;
}

bool export_obj(const Model& m, std::string_view mtl_name, std::string* obj, std::string* mtl,
                MeshStats* stats, std::string* error) {
    *stats = {};
    auto scratch = std::make_unique<mesh::Scratch>();
    const std::vector<u64> glass = glass_mask(m);
    std::vector<u8> used(m.palette.size());
    // Names go into a line-based format: no spaces or line breaks.
    auto clean = [](std::string_view s) {
        std::string r;
        for (const char c : s) {
            r += static_cast<u8>(c) <= ' ' ? '_' : c;
        }
        return r;
    };
    auto material = [&](u16 c) {
        return m.palette[c].name.empty() ? std::format("color_{}", c)
                                         : std::format("color_{}_{}", c, clean(m.palette[c].name));
    };
    *obj = std::format(
        "# VoxForge\nmtllib {}\nvn 1 0 0\nvn -1 0 0\nvn 0 1 0\nvn 0 -1 0\nvn 0 0 1\nvn 0 0 -1\n", mtl_name);
    u64 vertices = 0;
    for (const Part& part : m.parts) {
        std::vector<Quad> list;
        if (part.visible) {
            part_quads(part, glass, scratch.get(), &list);
        }
        if (list.empty()) {
            continue;
        }
        stats->quads += list.size();
        ++stats->parts;
        if (stats->quads > kMaxQuads) {
            break;
        }
        std::stable_sort(list.begin(), list.end(),
                         [](const Quad& a, const Quad& b) { return a.color < b.color; });
        *obj += std::format("o {}\n", clean(part.name));
        std::unordered_map<u64, u64> index;
        std::string faces;
        u16 color = 0;
        for (const Quad& q : list) {
            if (q.color != color) {
                color = q.color;
                used[color] = 1;
                faces += std::format("usemtl {}\n", material(color));
            }
            faces += 'f';
            for (const IVec3 c : q.corner) {
                const auto [it, added] = index.try_emplace(voxel::brick_key(c), vertices + 1);
                if (added) {
                    ++vertices;
                    const IVec3 w = c + part.offset;
                    *obj += std::format("v {} {} {}\n", static_cast<f32>(w.x) * m.voxel_size,
                                        static_cast<f32>(w.y) * m.voxel_size,
                                        static_cast<f32>(w.z) * m.voxel_size);
                }
                faces += std::format(" {}//{}", it->second, q.face + 1);
            }
            faces += '\n';
        }
        *obj += faces;
    }
    if (nothing(*stats, error)) {
        return false;
    }
    *mtl = "# VoxForge\n";
    for (usize i = 1; i < used.size(); ++i) {
        if (!used[i]) {
            continue;
        }
        const PaletteEntry& e = m.palette[i];
        auto rgb = [&](f32 k) {
            return std::format("{:.6f} {:.6f} {:.6f}", static_cast<f32>(e.r) / 255.0f * k,
                               static_cast<f32>(e.g) / 255.0f * k, static_cast<f32>(e.b) / 255.0f * k);
        };
        const f32 smooth = 1.0f - e.roughness;
        *mtl += std::format("\nnewmtl {}\nKd {}\nNs {:.1f}\n", material(static_cast<u16>(i)), rgb(1),
                            smooth * smooth * 1000.0f);
        if (e.material == Material::Metal) {
            *mtl += "Pm 1\n";
        }
        if (e.material == Material::Emissive) {
            *mtl += std::format("Ke {}\n", rgb(e.emission > 0 ? e.emission : 1.0f));
        }
        if (e.a < 255 || e.material == Material::Glass) {
            *mtl += std::format("d {:.3f}\n", e.a < 255 ? static_cast<f32>(e.a) / 255.0f : 0.4f);
        }
    }
    return true;
}

} // namespace vf::model

#include "model/mesh_export.h"

#include "core/json.h"
#include "mesh/mesher.h"

#include <algorithm>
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

void part_quads(const Part& part, mesh::Scratch* scratch, std::vector<Quad>* out) {
    constexpr IVec3 kUnit[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    auto scaled = [](IVec3 v, i32 k) { return IVec3{v.x * k, v.y * k, v.z * k}; };
    mesh::BrickMesh bm;
    const voxel::Volume& volume = part.shown();
    for (const IVec3 brick : volume.sorted_bricks()) {
        mesh::gather(volume, brick, scratch);
        mesh::mesh_brick(scratch, &bm);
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

} // namespace

bool export_gltf(const Model& m, bool binary, std::string* out, MeshStats* stats, std::string* error) {
    const usize n = m.parts.size();
    std::vector<std::vector<Quad>> quads(n);
    auto scratch = std::make_unique<mesh::Scratch>();
    *stats = {};
    for (usize i = 0; i < n; ++i) {
        if (m.parts[i].visible) {
            part_quads(m.parts[i], scratch.get(), &quads[i]);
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
        views.key("target");
        views.u64(target);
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
        if (node[i] >= 0 && parent[i] < 0) {
            j.i64(node[i]);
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
        const IVec3 base = parent[i] >= 0 ? m.parts[static_cast<usize>(parent[i])].offset : IVec3{};
        const IVec3 t = p.offset - base; // part offsets are in model coordinates, node ones relative
        j.begin_object();
        j.key("name");
        j.string(p.name);
        j.key("translation");
        j.begin_array();
        for (const i32 x : {t.x, t.y, t.z}) {
            j.f64(static_cast<f64>(static_cast<f32>(x) * vs));
        }
        j.end_array();
        if (mesh_of[i] >= 0) {
            j.key("mesh");
            j.i64(mesh_of[i]);
        }
        bool open = false;
        for (usize k = 0; k < n; ++k) {
            if (node[k] >= 0 && parent[k] == static_cast<i32>(i)) {
                if (!open) {
                    j.key("children");
                    j.begin_array();
                    open = true;
                }
                j.i64(node[k]);
            }
        }
        if (open) {
            j.end_array();
        }
        j.end_object();
    }
    j.end_array();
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
            part_quads(part, scratch.get(), &list);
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

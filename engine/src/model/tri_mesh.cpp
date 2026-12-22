#include "model/tri_mesh.h"

#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <cgltf.h>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <memory>
#include <unordered_map>

namespace vf::model {
namespace {

constexpr usize kMaxFileBytes = 1u << 30;

const std::array<f32, 256>& linear_table() {
    static const std::array<f32, 256> table = [] { // constant table
        std::array<f32, 256> t{};
        for (usize i = 0; i < 256; ++i) {
            const f32 c = static_cast<f32>(i) / 255.0f;
            t[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    return table;
}

u32 to_srgb(f32 v) {
    v = std::clamp(v, 0.0f, 1.0f);
    const f32 c = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    return static_cast<u32>(c * 255.0f + 0.5f);
}

bool finite(const MeshTriangle& t) {
    for (const MeshVertex& v : t.v) {
        for (const f64 x : v.p) {
            if (!(std::abs(x) < 1e12)) {
                return false;
            }
        }
        if (!std::isfinite(v.uv[0]) || !std::isfinite(v.uv[1]) || !std::isfinite(v.color[0]) ||
            !std::isfinite(v.color[1]) || !std::isfinite(v.color[2])) {
            return false;
        }
    }
    return true;
}

std::string join_path(std::string_view dir, std::string_view file) {
    return dir.empty() ? std::string(file) : std::format("{}/{}", dir, file);
}

bool ends_with_ci(std::string_view s, std::string_view suffix) {
    if (s.size() < suffix.size()) {
        return false;
    }
    s = s.substr(s.size() - suffix.size());
    return std::equal(s.begin(), s.end(), suffix.begin(),
                      [](char a, char b) { return (a >= 'A' && a <= 'Z' ? a - 'A' + 'a' : a) == b; });
}

// ---- glTF ----

// cgltf opens external buffers itself: through the engine's file layer (UTF-8 paths, size limit).
cgltf_result read_file(const cgltf_memory_options*, const cgltf_file_options*, const char* path,
                       cgltf_size* size, void** data) {
    std::string content, error;
    if (!platform::file_read_all(path, &content, kMaxFileBytes, &error)) {
        return cgltf_result_file_not_found;
    }
    if (content.size() < *size) { // cgltf asks for as many bytes as the buffer has
        return cgltf_result_data_too_short;
    }
    void* copy = std::malloc(content.size() + 1);
    if (!copy) {
        return cgltf_result_out_of_memory;
    }
    std::memcpy(copy, content.data(), content.size());
    *size = content.size();
    *data = copy;
    return cgltf_result_success;
}
void release_file(const cgltf_memory_options*, const cgltf_file_options*, void* data) {
    std::free(data);
}

const char* gltf_error(cgltf_result r) {
    switch (r) {
    case cgltf_result_data_too_short:
        return "the file is cut off";
    case cgltf_result_unknown_format:
        return "not a glTF file";
    case cgltf_result_invalid_json:
        return "damaged JSON";
    case cgltf_result_invalid_gltf:
        return "invalid glTF";
    case cgltf_result_file_not_found:
        return "a .bin file it refers to is missing";
    case cgltf_result_legacy_gltf:
        return "glTF 1.0 is not supported, export glTF 2.0";
    default:
        return "cannot be read";
    }
}

bool gltf_image(const cgltf_image& src, std::string_view dir, Image* out, std::string* error) {
    if (src.buffer_view) {
        const u8* data = cgltf_buffer_view_data(src.buffer_view);
        if (!data) {
            *error = "an image without data";
            return false;
        }
        return decode_image({reinterpret_cast<const char*>(data), src.buffer_view->size}, out, error);
    }
    if (!src.uri) {
        *error = "an image without data";
        return false;
    }
    const std::string_view uri = src.uri;
    if (uri.starts_with("data:")) {
        const usize comma = uri.find(',');
        if (comma == uri.npos || uri.substr(0, comma).find("base64") == uri.npos) {
            *error = "an image with an unknown data URI";
            return false;
        }
        const usize chars = uri.size() - comma - 1;
        usize size = chars / 4 * 3;
        for (usize i = uri.size(); i > comma + 1 && uri[i - 1] == '=' && size > 0; --i) {
            --size;
        }
        cgltf_options options{};
        void* data = nullptr;
        if (chars % 4 != 0 ||
            cgltf_load_buffer_base64(&options, size, src.uri + comma + 1, &data) != cgltf_result_success) {
            *error = "an image with damaged base64";
            return false;
        }
        const bool ok = decode_image({static_cast<const char*>(data), size}, out, error);
        std::free(data);
        return ok;
    }
    std::string file(uri);
    file.resize(cgltf_decode_uri(file.data()));
    return load_image(join_path(dir, file), out, error);
}

bool load_gltf(const std::string& path, std::string_view data, TriMesh* out, std::string* error) {
    cgltf_options options{};
    options.file.read = read_file;
    options.file.release = release_file;
    cgltf_data* raw = nullptr;
    cgltf_result r = cgltf_parse(&options, data.data(), data.size(), &raw);
    const std::unique_ptr<cgltf_data, void (*)(cgltf_data*)> g(raw, cgltf_free);
    if (r == cgltf_result_success) {
        for (usize i = 0; i < g->extensions_required_count; ++i) {
            const std::string_view name = g->extensions_required[i];
            if (name.find("draco") != name.npos || name.find("meshopt") != name.npos) {
                *error = std::format("compressed with {}, which is not supported: export without compression",
                                     name);
                return false;
            }
        }
        r = cgltf_load_buffers(&options, g.get(), path.c_str());
    }
    if (r == cgltf_result_success) {
        r = cgltf_validate(g.get());
    }
    if (r != cgltf_result_success) {
        *error = gltf_error(r);
        return false;
    }
    const std::string dir = platform::path_parent(path);
    std::vector<i32> image_of(g->images_count, -1);
    out->materials.push_back({}); // of primitives without a material
    for (usize i = 0; i < g->materials_count; ++i) {
        const cgltf_material& m = g->materials[i];
        MeshMaterial mm;
        const cgltf_texture* tex = nullptr;
        if (m.has_pbr_metallic_roughness) {
            std::copy_n(m.pbr_metallic_roughness.base_color_factor, 4, mm.color);
            tex = m.pbr_metallic_roughness.base_color_texture.texture;
        } else if (m.has_pbr_specular_glossiness) {
            std::copy_n(m.pbr_specular_glossiness.diffuse_factor, 4, mm.color);
            tex = m.pbr_specular_glossiness.diffuse_texture.texture;
        }
        if (m.alpha_mode == cgltf_alpha_mode_mask) {
            mm.cutoff = std::max(m.alpha_cutoff, 1e-3f);
        }
        if (tex && tex->image) {
            i32& index = image_of[cgltf_image_index(g.get(), tex->image)];
            if (index < 0) {
                Image img;
                if (!gltf_image(*tex->image, dir, &img, error)) {
                    return false;
                }
                index = static_cast<i32>(out->images.size());
                out->images.push_back(std::move(img));
            }
            mm.image = index;
            mm.repeat = !tex->sampler || tex->sampler->wrap_s != cgltf_wrap_mode_clamp_to_edge;
        }
        out->materials.push_back(mm);
    }

    usize total = 0;
    std::vector<f32> pos, uv, col;
    for (usize ni = 0; ni < g->nodes_count; ++ni) {
        const cgltf_node& node = g->nodes[ni];
        if (!node.mesh) {
            continue;
        }
        f32 w[16];
        cgltf_node_transform_world(&node, w);
        MeshObject obj;
        obj.name = node.name ? node.name : node.mesh->name ? node.mesh->name : std::format("node_{}", ni);
        // A mirroring transform turns triangles inside out.
        const f32 det = w[0] * (w[5] * w[10] - w[9] * w[6]) - w[4] * (w[1] * w[10] - w[9] * w[2]) +
                        w[8] * (w[1] * w[6] - w[5] * w[2]);
        for (usize pi = 0; pi < node.mesh->primitives_count; ++pi) {
            const cgltf_primitive& prim = node.mesh->primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles &&
                prim.type != cgltf_primitive_type_triangle_strip &&
                prim.type != cgltf_primitive_type_triangle_fan) {
                continue; // points and lines have no surface
            }
            const cgltf_accessor* position = cgltf_find_accessor(&prim, cgltf_attribute_type_position, 0);
            if (!position || position->type != cgltf_type_vec3) {
                continue;
            }
            const u32 material =
                prim.material ? static_cast<u32>(cgltf_material_index(g.get(), prim.material)) + 1 : 0;
            i32 set = 0;
            if (prim.material) {
                const cgltf_material& m = *prim.material;
                set = m.has_pbr_metallic_roughness ? m.pbr_metallic_roughness.base_color_texture.texcoord
                                                   : m.pbr_specular_glossiness.diffuse_texture.texcoord;
            }
            const usize vertices = position->count;
            auto read = [&](const cgltf_accessor* a, usize comps, std::vector<f32>* v) {
                if (!a || a->count != vertices || cgltf_num_components(a->type) != comps) {
                    return false;
                }
                v->assign(vertices * comps, 0.0f);
                return cgltf_accessor_unpack_floats(a, v->data(), v->size()) == v->size();
            };
            if (!read(position, 3, &pos)) {
                *error = std::format("mesh '{}' has unreadable positions", obj.name);
                return false;
            }
            const bool has_uv = read(cgltf_find_accessor(&prim, cgltf_attribute_type_texcoord, set), 2, &uv);
            const cgltf_accessor* color = cgltf_find_accessor(&prim, cgltf_attribute_type_color, 0);
            const usize cc = color ? cgltf_num_components(color->type) : 0;
            const bool has_color = (cc == 3 || cc == 4) && read(color, cc, &col);
            const usize count = prim.indices ? prim.indices->count : vertices;
            const bool list = prim.type == cgltf_primitive_type_triangles;
            const usize tris = list ? count / 3 : count < 3 ? 0 : count - 2;
            total += tris;
            if (total > kMaxTriangles) {
                *error = std::format("more than {} triangles: simplify the model first", kMaxTriangles);
                return false;
            }
            auto vertex = [&](usize k, MeshVertex* v) {
                const usize i = prim.indices ? cgltf_accessor_read_index(prim.indices, k) : k;
                if (i >= vertices) {
                    return false;
                }
                const f32* q = &pos[3 * i];
                for (usize c = 0; c < 3; ++c) {
                    v->p[c] = static_cast<f64>(w[c]) * static_cast<f64>(q[0]) +
                              static_cast<f64>(w[4 + c]) * static_cast<f64>(q[1]) +
                              static_cast<f64>(w[8 + c]) * static_cast<f64>(q[2]) +
                              static_cast<f64>(w[12 + c]);
                    v->color[c] = has_color ? col[cc * i + c] : 1.0f;
                }
                v->uv[0] = has_uv ? uv[2 * i] : 0.0f;
                v->uv[1] = has_uv ? uv[2 * i + 1] : 0.0f;
                return true;
            };
            for (usize t = 0; t < tris; ++t) {
                usize a = 3 * t, b = a + 1, c = a + 2;
                if (prim.type == cgltf_primitive_type_triangle_strip) {
                    a = t;
                    b = t + 1 + (t & 1);
                    c = t + 2 - (t & 1);
                } else if (prim.type == cgltf_primitive_type_triangle_fan) {
                    a = 0;
                    b = t + 1;
                    c = t + 2;
                }
                if (det < 0) {
                    std::swap(b, c);
                }
                MeshTriangle tri;
                tri.material = material;
                if (!vertex(a, &tri.v[0]) || !vertex(b, &tri.v[1]) || !vertex(c, &tri.v[2]) || !finite(tri)) {
                    *error = std::format("mesh '{}' has a triangle with an invalid vertex", obj.name);
                    return false;
                }
                obj.triangles.push_back(tri);
            }
        }
        if (!obj.triangles.empty()) {
            out->objects.push_back(std::move(obj));
        }
    }
    return true;
}

// ---- OBJ ----

// Words of a line; `rest` keeps names with spaces.
struct Line {
    std::string_view text;
    std::string_view word() {
        const usize a = text.find_first_not_of(" \t\r");
        if (a == text.npos) {
            text = {};
            return {};
        }
        const usize b = std::min(text.find_first_of(" \t\r", a), text.size());
        const std::string_view w = text.substr(a, b - a);
        text.remove_prefix(b);
        return w;
    }
    std::string_view rest() const {
        const usize a = text.find_first_not_of(" \t\r");
        const usize b = text.find_last_not_of(" \t\r");
        return a == text.npos ? std::string_view{} : text.substr(a, b - a + 1);
    }
};

template <class T> bool number(std::string_view s, T* out) {
    if (!s.empty() && s[0] == '+') {
        s.remove_prefix(1);
    }
    const auto r = std::from_chars(s.data(), s.data() + s.size(), *out);
    return r.ec == std::errc{} && r.ptr == s.data() + s.size();
}

template <class F> bool each_line(std::string_view data, F&& fn) { // fn(line, number) -> continue
    usize n = 0;
    while (!data.empty()) {
        const usize e = std::min(data.find('\n'), data.size());
        if (!fn(Line{data.substr(0, e)}, ++n)) {
            return false;
        }
        data.remove_prefix(std::min(e + 1, data.size()));
    }
    return true;
}

// Missing or partly unreadable libraries leave materials white: the shape matters more.
void load_mtl(const std::string& path, TriMesh* out, std::unordered_map<std::string, u32>* by_name) {
    std::string data, ignored;
    if (!platform::file_read_all(path, &data, kMaxFileBytes, &ignored)) {
        return;
    }
    const std::string dir = platform::path_parent(path);
    MeshMaterial* m = nullptr;
    each_line(data, [&](Line l, usize) {
        const std::string_view key = l.word();
        if (key == "newmtl") {
            (*by_name)[std::string(l.rest())] = static_cast<u32>(out->materials.size());
            m = &out->materials.emplace_back();
        } else if (m && key == "Kd") {
            for (usize c = 0; c < 3; ++c) { // written as sRGB by the usual tools
                f32 v = 0;
                if (number(l.word(), &v)) {
                    const f32 s = std::clamp(v, 0.0f, 1.0f);
                    m->color[c] = s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
                }
            }
        } else if (m && key == "map_Kd") {
            Image img;
            if (load_image(join_path(dir, l.rest()), &img, &ignored)) {
                m->image = static_cast<i32>(out->images.size());
                out->images.push_back(std::move(img));
            }
        }
        return true;
    });
}

bool load_obj(const std::string& path, std::string_view data, TriMesh* out, std::string* error) {
    std::vector<std::array<f64, 3>> pos;
    std::vector<std::array<f32, 3>> colors; // only if a vertex has one
    std::vector<std::array<f32, 2>> uv;
    std::unordered_map<std::string, u32> materials;
    out->materials.push_back({});
    out->objects.push_back({out->name, {}});
    u32 material = 0;
    usize total = 0;
    std::vector<MeshVertex> face;
    const std::string dir = platform::path_parent(path);
    const bool ok = each_line(data, [&](Line l, usize n) {
        auto fail = [&](std::string_view why) {
            *error = std::format("line {}: {}", n, why);
            return false;
        };
        const std::string_view key = l.word();
        if (key == "v") {
            std::array<f64, 6> v{0, 0, 0, 1, 1, 1};
            usize k = 0;
            for (std::string_view w = l.word(); !w.empty() && k < 6; w = l.word(), ++k) {
                if (!number(w, &v[k])) {
                    return fail("a vertex coordinate is not a number");
                }
            }
            if (k < 3) {
                return fail("a vertex needs three coordinates");
            }
            pos.push_back({v[0], v[1], v[2]});
            if (k == 6 || !colors.empty()) {
                colors.resize(pos.size() - 1, {1, 1, 1});
                colors.push_back(k == 6 ? std::array<f32, 3>{static_cast<f32>(v[3]), static_cast<f32>(v[4]),
                                                             static_cast<f32>(v[5])}
                                        : std::array<f32, 3>{1, 1, 1});
            }
        } else if (key == "vt") {
            std::array<f32, 2> t{};
            if (!number(l.word(), &t[0]) || !number(l.word(), &t[1])) {
                return fail("a texture coordinate is not a number");
            }
            t[1] = 1.0f - t[1]; // OBJ counts from the bottom of the picture
            uv.push_back(t);
        } else if (key == "f") {
            face.clear();
            for (std::string_view w = l.word(); !w.empty(); w = l.word()) {
                const usize slash = w.find('/');
                i64 vi = 0, ti = 0;
                if (!number(w.substr(0, slash), &vi)) {
                    return fail("a face index is not a number");
                }
                vi = vi < 0 ? vi + static_cast<i64>(pos.size()) : vi - 1;
                if (vi < 0 || vi >= static_cast<i64>(pos.size())) {
                    return fail("a face refers to a vertex that does not exist");
                }
                MeshVertex v{};
                std::copy_n(pos[static_cast<usize>(vi)].data(), 3, v.p);
                for (usize c = 0; c < 3; ++c) {
                    v.color[c] =
                        static_cast<usize>(vi) < colors.size() ? colors[static_cast<usize>(vi)][c] : 1.0f;
                }
                if (slash != w.npos) {
                    const std::string_view t = w.substr(slash + 1, w.find('/', slash + 1) - slash - 1);
                    if (!t.empty()) {
                        if (!number(t, &ti)) {
                            return fail("a face index is not a number");
                        }
                        ti = ti < 0 ? ti + static_cast<i64>(uv.size()) : ti - 1;
                        if (ti < 0 || ti >= static_cast<i64>(uv.size())) {
                            return fail("a face refers to a texture coordinate that does not exist");
                        }
                        std::copy_n(uv[static_cast<usize>(ti)].data(), 2, v.uv);
                    }
                }
                face.push_back(v);
            }
            for (usize i = 2; i < face.size(); ++i) {
                MeshTriangle t{{face[0], face[i - 1], face[i]}, material};
                if (!finite(t)) {
                    return fail("a vertex is not a finite number");
                }
                if (++total > kMaxTriangles) {
                    return fail(
                        std::format("more than {} triangles: simplify the model first", kMaxTriangles));
                }
                out->objects.back().triangles.push_back(t);
            }
        } else if (key == "o" || key == "g") {
            if (out->objects.back().triangles.empty()) {
                out->objects.back().name = std::string(l.rest());
            } else {
                out->objects.push_back({std::string(l.rest()), {}});
            }
        } else if (key == "usemtl") {
            const auto it = materials.find(std::string(l.rest()));
            material = it == materials.end() ? 0 : it->second;
        } else if (key == "mtllib") {
            load_mtl(join_path(dir, l.rest()), out, &materials);
        }
        return true;
    });
    std::erase_if(out->objects, [](const MeshObject& o) { return o.triangles.empty(); });
    return ok;
}

} // namespace

usize TriMesh::triangle_count() const {
    usize n = 0;
    for (const MeshObject& o : objects) {
        n += o.triangles.size();
    }
    return n;
}

u32 TriMesh::sample(const MeshTriangle& t, const f32 w[3]) const {
    const MeshMaterial& m = materials[t.material];
    f32 c[4];
    for (usize k = 0; k < 3; ++k) {
        c[k] = m.color[k] * (t.v[0].color[k] * w[0] + t.v[1].color[k] * w[1] + t.v[2].color[k] * w[2]);
    }
    c[3] = m.color[3];
    u32 texel = 0xFFFFFFFF;
    if (m.image >= 0) {
        const Image& img = images[static_cast<usize>(m.image)];
        auto coord = [&](usize k, i32 size) {
            f32 u = t.v[0].uv[k] * w[0] + t.v[1].uv[k] * w[1] + t.v[2].uv[k] * w[2];
            u = m.repeat ? u - std::floor(u) : std::clamp(u, 0.0f, 1.0f);
            return std::clamp(static_cast<i32>(u * static_cast<f32>(size)), 0, size - 1);
        };
        texel = img.at(coord(0, img.width), coord(1, img.height));
    }
    u32 out = 0;
    for (u32 k = 0; k < 3; ++k) {
        const u32 s = texel >> (8 * k) & 0xFF;
        // Exact colours stay exact: no round trip through linear light without a factor.
        out |= (c[k] == 1.0f ? s : to_srgb(linear_table()[s] * c[k])) << (8 * k);
    }
    const f32 a = std::clamp(static_cast<f32>(texel >> 24) * c[3], 0.0f, 255.0f);
    return out | static_cast<u32>(a + 0.5f) << 24;
}

bool is_mesh_path(std::string_view path) {
    return ends_with_ci(path, ".gltf") || ends_with_ci(path, ".glb") || ends_with_ci(path, ".obj");
}

bool load_mesh(std::string_view path, TriMesh* out, std::string* error) {
    std::string data;
    return platform::file_read_all(path, &data, kMaxFileBytes, error) && parse_mesh(path, data, out, error);
}

bool parse_mesh(std::string_view path, std::string_view data, TriMesh* out, std::string* error) {
    const std::string p(path);
    std::string why;
    *out = {};
    out->name = platform::path_filename_stem(p);
    const bool ok = ends_with_ci(p, ".obj") ? load_obj(p, data, out, &why) : load_gltf(p, data, out, &why);
    if (ok && out->objects.empty()) {
        why = "no triangles in the file";
    }
    if (!why.empty()) {
        *error = std::format("{}: {}", p, why);
        return false;
    }
    return true;
}

} // namespace vf::model

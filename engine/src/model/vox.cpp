#include "model/vox.h"

#include "core/bytes.h"
#include "platform/platform.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <format>
#include <map>
#include <set>
#include <vector>

namespace vf::model {
namespace {

constexpr usize kMaxVoxFile = 512u << 20;
constexpr i32 kMaxVoxSize = 256;
constexpr i32 kMaxDepth = 64;

constexpr u32 tag(const char (&s)[5]) {
    return static_cast<u32>(static_cast<u8>(s[0])) | static_cast<u32>(static_cast<u8>(s[1])) << 8 |
           static_cast<u32>(static_cast<u8>(s[2])) << 16 | static_cast<u32>(static_cast<u8>(s[3])) << 24;
}

using Dict = std::map<std::string, std::string>;

// Engine (x, y, z) = vox (x, z, -y) and back.
IVec3 from_vox(IVec3 v) {
    return {v.x, v.z, -v.y};
}
IVec3 to_vox(IVec3 p) {
    return {p.x, -p.z, p.y};
}

// 3x3 signed permutation matrix (rows), from the packed _r byte.
struct Rot {
    i32 m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};

    IVec3 apply(IVec3 v) const {
        return {m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
                m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z};
    }
    Rot operator*(const Rot& o) const {
        Rot r;
        for (i32 i = 0; i < 3; ++i) {
            for (i32 j = 0; j < 3; ++j) {
                r.m[i][j] = m[i][0] * o.m[0][j] + m[i][1] * o.m[1][j] + m[i][2] * o.m[2][j];
            }
        }
        return r;
    }
};

bool parse_rot(std::string_view s, Rot* out) {
    i32 v = 0;
    if (std::from_chars(s.data(), s.data() + s.size(), v).ec != std::errc{} || v < 0 || v > 127) {
        return false;
    }
    const i32 r0 = v & 3, r1 = (v >> 2) & 3;
    if (r0 > 2 || r1 > 2 || r0 == r1) {
        return false;
    }
    const i32 r2 = 3 - r0 - r1;
    Rot r;
    r.m[0][0] = r.m[0][1] = r.m[0][2] = 0;
    r.m[1][0] = r.m[1][1] = r.m[1][2] = 0;
    r.m[2][0] = r.m[2][1] = r.m[2][2] = 0;
    r.m[0][r0] = (v & 16) ? -1 : 1;
    r.m[1][r1] = (v & 32) ? -1 : 1;
    r.m[2][r2] = (v & 64) ? -1 : 1;
    *out = r;
    return true;
}

bool parse_vec(std::string_view s, IVec3* out) {
    i32 v[3] = {};
    const char* p = s.data();
    const char* end = s.data() + s.size();
    for (i32 i = 0; i < 3; ++i) {
        while (p < end && *p == ' ') {
            ++p;
        }
        const auto r = std::from_chars(p, end, v[i]);
        if (r.ec != std::errc{}) {
            return false;
        }
        p = r.ptr;
    }
    *out = {v[0], v[1], v[2]};
    return true;
}

struct VoxModel {
    IVec3 size;
    std::vector<u8> xyzi; // 4 bytes per voxel
};

struct Node {
    u32 kind = 0; // nTRN, nGRP, nSHP
    Dict attr;
    // nTRN
    i32 child = -1;
    i32 layer = -1;
    Dict frame0;
    // nGRP children, nSHP model ids
    std::vector<i32> list;
};

class VoxReader {
  public:
    explicit VoxReader(std::string_view data) : m_r(data) {}
    ByteReader& r() { return m_r; }

    bool string(std::string* out) {
        const i32 n = m_r.get<i32>();
        if (!m_r.ok() || n < 0 || static_cast<usize>(n) > m_r.remaining()) {
            return false;
        }
        out->resize(static_cast<usize>(n));
        return m_r.bytes(out->data(), out->size());
    }
    bool dict(Dict* out) {
        const i32 n = m_r.get<i32>();
        if (!m_r.ok() || n < 0 || n > 4096) {
            return false;
        }
        for (i32 i = 0; i < n; ++i) {
            std::string k, v;
            if (!string(&k) || !string(&v)) {
                return false;
            }
            (*out)[k] = v;
        }
        return true;
    }

  private:
    ByteReader m_r;
};

void put_string(ByteWriter& w, std::string_view s) {
    w.put<i32>(static_cast<i32>(s.size()));
    w.bytes(s.data(), s.size());
}
void put_dict(ByteWriter& w, const std::vector<std::pair<std::string, std::string>>& d) {
    w.put<i32>(static_cast<i32>(d.size()));
    for (const auto& [k, v] : d) {
        put_string(w, k);
        put_string(w, v);
    }
}
void put_chunk(ByteWriter& out, u32 id, const ByteWriter& content) {
    out.put<u32>(id);
    out.put<i32>(static_cast<i32>(content.size()));
    out.put<i32>(0);
    out.bytes(const_cast<ByteWriter&>(content).buffer().data(), content.size());
}

std::string float_str(f32 v) {
    return std::format("{}", v);
}

} // namespace

bool vox_import(std::string_view data, std::string_view name, Model* out, std::string* error) {
    VoxReader vr(data);
    ByteReader& r = vr.r();
    const u32 magic = r.get<u32>();
    const i32 version = r.get<i32>();
    if (!r.ok() || magic != tag("VOX ")) {
        *error = "not a MagicaVoxel .vox file (no 'VOX ' header)";
        return false;
    }
    (void)version;
    const u32 main_id = r.get<u32>();
    const i32 main_content = r.get<i32>();
    const i32 main_children = r.get<i32>();
    if (!r.ok() || main_id != tag("MAIN") || main_content < 0 || main_children < 0) {
        *error = "corrupt .vox: no MAIN chunk";
        return false;
    }
    std::vector<VoxModel> models;
    std::map<i32, Node> nodes;
    std::map<i32, bool> layer_hidden;
    bool has_rgba = false;
    u8 rgba[256][4] = {};
    struct Mat {
        Material type = Material::Diffuse;
        bool has_rough = false, has_emit = false;
        f32 rough = 0, emit = 0;
    };
    std::map<i32, Mat> mats;
    std::vector<u8> skip;
    while (r.remaining() > 0) {
        const u32 id = r.get<u32>();
        const i32 content = r.get<i32>();
        const i32 children = r.get<i32>();
        if (!r.ok() || content < 0 || children < 0 || static_cast<usize>(content) > r.remaining()) {
            *error = "corrupt .vox: truncated chunk header";
            return false;
        }
        std::string body(static_cast<usize>(content), '\0');
        r.bytes(body.data(), body.size());
        VoxReader cr(body);
        ByteReader& c = cr.r();
        bool ok = true;
        if (id == tag("SIZE")) {
            VoxModel m;
            m.size = {c.get<i32>(), c.get<i32>(), c.get<i32>()};
            ok = c.ok() && m.size.x > 0 && m.size.y > 0 && m.size.z > 0 && m.size.x <= kMaxVoxSize &&
                 m.size.y <= kMaxVoxSize && m.size.z <= kMaxVoxSize;
            models.push_back(std::move(m));
        } else if (id == tag("XYZI")) {
            const i32 n = c.get<i32>();
            ok = c.ok() && !models.empty() && models.back().xyzi.empty() && n >= 0 &&
                 static_cast<usize>(n) * 4 <= c.remaining();
            if (ok) {
                models.back().xyzi.resize(static_cast<usize>(n) * 4);
                ok = c.bytes(models.back().xyzi.data(), models.back().xyzi.size());
            }
        } else if (id == tag("RGBA")) {
            ok = c.bytes(rgba, sizeof(rgba));
            has_rgba = ok;
        } else if (id == tag("nTRN") || id == tag("nGRP") || id == tag("nSHP")) {
            const i32 node_id = c.get<i32>();
            Node n;
            n.kind = id;
            ok = c.ok() && cr.dict(&n.attr);
            if (ok && id == tag("nTRN")) {
                n.child = c.get<i32>();
                c.get<i32>(); // reserved
                n.layer = c.get<i32>();
                const i32 frames = c.get<i32>();
                ok = c.ok() && frames >= 0 && frames < 100000;
                for (i32 f = 0; ok && f < frames; ++f) {
                    Dict d;
                    ok = cr.dict(&d);
                    if (f == 0) {
                        n.frame0 = std::move(d);
                    }
                }
            } else if (ok) {
                const i32 count = c.get<i32>();
                ok = c.ok() && count >= 0 && count < 1'000'000;
                for (i32 k = 0; ok && k < count; ++k) {
                    n.list.push_back(c.get<i32>());
                    if (id == tag("nSHP")) {
                        Dict d;
                        ok = cr.dict(&d);
                    }
                    ok = ok && c.ok();
                }
            }
            if (ok && !nodes.emplace(node_id, std::move(n)).second) {
                *error = std::format("corrupt .vox: scene node {} defined twice", node_id);
                return false;
            }
        } else if (id == tag("LAYR")) {
            const i32 layer = c.get<i32>();
            Dict d;
            ok = c.ok() && cr.dict(&d);
            layer_hidden[layer] = d.count("_hidden") && d["_hidden"] == "1";
        } else if (id == tag("MATL")) {
            const i32 mid = c.get<i32>();
            Dict d;
            ok = c.ok() && cr.dict(&d);
            Mat m;
            const std::string type = d.count("_type") ? d["_type"] : "_diffuse";
            m.type = type == "_metal"   ? Material::Metal
                     : type == "_glass" ? Material::Glass
                     : type == "_emit"  ? Material::Emissive
                                        : Material::Diffuse;
            if (d.count("_rough")) {
                m.has_rough = true;
                m.rough = std::clamp(std::strtof(d["_rough"].c_str(), nullptr), 0.0f, 1.0f);
            }
            if (d.count("_emit")) {
                m.has_emit = true;
                m.emit = std::clamp(std::strtof(d["_emit"].c_str(), nullptr), 0.0f, 100.0f);
            }
            mats[mid] = m;
        }
        // Unknown chunks (PACK, rOBJ, rCAM, NOTE, IMAP...) are skipped.
        if (!ok) {
            *error = std::format("corrupt .vox: bad '{}' chunk",
                                 std::string_view(reinterpret_cast<const char*>(&id), 4));
            return false;
        }
        if (static_cast<usize>(children) > r.remaining()) {
            *error = "corrupt .vox: truncated children";
            return false;
        }
    }
    if (models.empty()) {
        *error = ".vox file has no models";
        return false;
    }
    if (!has_rgba) {
        *error = ".vox file without a palette (RGBA chunk) is not supported: save it from MagicaVoxel 0.99+";
        return false;
    }

    Model m = Model::make_default(name);
    m.parts.clear();
    m.next_part_id = 1;
    m.palette.resize(1);
    for (i32 i = 1; i <= 255; ++i) {
        PaletteEntry e;
        e.r = rgba[i - 1][0];
        e.g = rgba[i - 1][1];
        e.b = rgba[i - 1][2];
        e.a = rgba[i - 1][3];
        if (const auto it = mats.find(i); it != mats.end()) {
            e.material = it->second.type;
            if (it->second.has_rough) {
                e.roughness = it->second.rough;
            }
            if (it->second.has_emit) {
                e.emission = it->second.emit;
            }
        }
        m.palette.push_back(e);
    }

    // Shape instances with their accumulated transforms.
    struct Instance {
        i32 model;
        Rot rot;
        IVec3 t;
        std::string name;
        bool hidden;
    };
    std::vector<Instance> instances;
    if (nodes.empty()) {
        for (i32 i = 0; i < static_cast<i32>(models.size()); ++i) {
            const IVec3 s = models[i].size;
            instances.push_back(
                {i, Rot{}, {s.x / 2, s.y / 2, s.z / 2}, {}, false}); // voxel coords as they are
        }
    } else {
        struct Walk {
            std::map<i32, Node>& nodes;
            std::map<i32, bool>& layer_hidden;
            std::vector<Instance>& out;
            bool fail = false;
            void go(i32 id, const Rot& rot, IVec3 t, const std::string& name, bool hidden, i32 depth) {
                const auto it = nodes.find(id);
                if (it == nodes.end() || depth > kMaxDepth) {
                    fail = true;
                    return;
                }
                const Node& n = it->second;
                if (n.kind == tag("nTRN")) {
                    Rot r;
                    IVec3 tt{};
                    if (const auto f = n.frame0.find("_r");
                        f != n.frame0.end() && !parse_rot(f->second, &r)) {
                        fail = true;
                        return;
                    }
                    if (const auto f = n.frame0.find("_t");
                        f != n.frame0.end() && !parse_vec(f->second, &tt)) {
                        fail = true;
                        return;
                    }
                    const auto nm = n.attr.find("_name");
                    const auto hd = n.attr.find("_hidden");
                    const bool h = hidden || (hd != n.attr.end() && hd->second == "1") ||
                                   (layer_hidden.count(n.layer) && layer_hidden[n.layer]);
                    go(n.child, rot * r, rot.apply(tt) + t, nm != n.attr.end() ? nm->second : name, h,
                       depth + 1);
                } else if (n.kind == tag("nGRP")) {
                    for (const i32 c : n.list) {
                        go(c, rot, t, name, hidden, depth + 1);
                    }
                } else {
                    for (const i32 mid : n.list) {
                        out.push_back({mid, rot, t, name, hidden});
                    }
                }
            }
        } walk{nodes, layer_hidden, instances};
        walk.go(0, Rot{}, {0, 0, 0}, "", false, 0);
        if (walk.fail) {
            *error = "corrupt .vox: broken scene graph (missing node, bad _r/_t, or too deep)";
            return false;
        }
    }

    std::set<std::string> names;
    for (const Instance& in : instances) {
        if (in.model < 0 || in.model >= static_cast<i32>(models.size())) {
            *error = std::format("corrupt .vox: shape refers to model {} of {}", in.model, models.size());
            return false;
        }
        const VoxModel& vm = models[static_cast<usize>(in.model)];
        const IVec3 half{vm.size.x / 2, vm.size.y / 2, vm.size.z / 2};
        std::vector<IVec3> pos;
        std::vector<u16> val;
        IBox bounds = IBox::none();
        for (usize i = 0; i + 3 < vm.xyzi.size(); i += 4) {
            const IVec3 v{vm.xyzi[i], vm.xyzi[i + 1], vm.xyzi[i + 2]};
            const u8 c = vm.xyzi[i + 3];
            if (c == 0 || v.x >= vm.size.x || v.y >= vm.size.y || v.z >= vm.size.z) {
                continue; // index 0 is not a colour in .vox; voxels outside the size are invalid
            }
            const IVec3 p = from_vox(in.rot.apply(v - half) + in.t);
            if (p.x < -kModelCoordLimit || p.x >= kModelCoordLimit || p.y < -kModelCoordLimit ||
                p.y >= kModelCoordLimit || p.z < -kModelCoordLimit || p.z >= kModelCoordLimit) {
                *error = "the .vox scene places voxels outside the model coordinate range";
                return false;
            }
            pos.push_back(p);
            val.push_back(c);
            bounds.extend(p);
        }
        if (pos.empty()) {
            continue;
        }
        Part part;
        part.id = m.next_part_id++;
        std::string base = in.name.empty() ? std::format("part_{}", part.id) : in.name;
        if (base == "*") {
            base = "part";
        }
        std::string unique = base;
        for (u32 k = 2; !names.insert(unique).second; ++k) {
            unique = std::format("{}_{}", base, k);
        }
        part.name = unique;
        part.visible = !in.hidden;
        part.offset = bounds.min;
        for (usize i = 0; i < pos.size(); ++i) {
            part.volume.set(pos[i] - bounds.min, val[i]);
        }
        m.parts.push_back(std::move(part));
    }
    if (m.parts.empty()) {
        Part body;
        body.id = m.next_part_id++;
        body.name = "body";
        m.parts.push_back(std::move(body));
    }
    *out = std::move(m);
    return true;
}

bool vox_export(const Model& m, std::string* out, std::string* error) {
    // Colour mapping: identity if every used index fits 1..255, else the used colours in index order.
    std::vector<u64> used(m.palette.size(), 0);
    for (const Part& p : m.parts) {
        p.shown().visit_box(p.shown().bounds(), [&](IVec3, u16 v) {
            if (v != 0 && v < used.size()) {
                used[v] = 1;
            }
        });
    }
    std::vector<u16> map(m.palette.size(), 0);
    bool identity = true;
    for (usize i = 256; i < used.size(); ++i) {
        identity = identity && used[i] == 0;
    }
    u32 next = 1;
    for (usize i = 1; i < used.size(); ++i) {
        if (identity) {
            map[i] = static_cast<u16>(i);
        } else if (used[i]) {
            if (next > 255) {
                *error = "the model uses more than 255 colours: .vox cannot store them";
                return false;
            }
            map[i] = static_cast<u16>(next++);
        }
    }

    ByteWriter children;
    struct Shape {
        std::string name;
        bool hidden;
        IVec3 t;
    };
    std::vector<Shape> shapes;
    for (const Part& p : m.parts) {
        const IBox b = p.shown().bounds();
        if (b.empty()) {
            continue;
        }
        const IBox w{b.min + p.offset, b.max + p.offset};
        const IVec3 s_ours = w.size();
        if (s_ours.x > kMaxVoxSize || s_ours.y > kMaxVoxSize || s_ours.z > kMaxVoxSize) {
            *error =
                std::format("part '{}' is {}x{}x{} voxels: .vox models are limited to 256 along each axis",
                            p.name, s_ours.x, s_ours.y, s_ours.z);
            return false;
        }
        const IVec3 vox_min{w.min.x, -w.max.z, w.min.y};
        const IVec3 size{s_ours.x, s_ours.z, s_ours.y};
        ByteWriter sz;
        sz.put<i32>(size.x);
        sz.put<i32>(size.y);
        sz.put<i32>(size.z);
        put_chunk(children, tag("SIZE"), sz);
        ByteWriter xyzi;
        std::vector<u8> vox;
        p.shown().visit_box(b, [&](IVec3 q, u16 v) {
            if (v == 0) {
                return;
            }
            const IVec3 rel = to_vox(q + p.offset) - vox_min;
            vox.push_back(static_cast<u8>(rel.x));
            vox.push_back(static_cast<u8>(rel.y));
            vox.push_back(static_cast<u8>(rel.z));
            vox.push_back(static_cast<u8>(map[v]));
        });
        xyzi.put<i32>(static_cast<i32>(vox.size() / 4));
        xyzi.bytes(vox.data(), vox.size());
        put_chunk(children, tag("XYZI"), xyzi);
        shapes.push_back({p.name, !p.visible, vox_min + IVec3{size.x / 2, size.y / 2, size.z / 2}});
    }

    // Scene: root transform 0 -> group 1 -> (transform 2k+2 -> shape 2k+3) per part.
    {
        ByteWriter n;
        n.put<i32>(0);
        put_dict(n, {});
        n.put<i32>(1);
        n.put<i32>(-1);
        n.put<i32>(-1);
        n.put<i32>(1);
        put_dict(n, {});
        put_chunk(children, tag("nTRN"), n);
        ByteWriter g;
        g.put<i32>(1);
        put_dict(g, {});
        g.put<i32>(static_cast<i32>(shapes.size()));
        for (usize k = 0; k < shapes.size(); ++k) {
            g.put<i32>(static_cast<i32>(2 + 2 * k));
        }
        put_chunk(children, tag("nGRP"), g);
    }
    for (usize k = 0; k < shapes.size(); ++k) {
        const Shape& s = shapes[k];
        ByteWriter t;
        t.put<i32>(static_cast<i32>(2 + 2 * k));
        std::vector<std::pair<std::string, std::string>> attr{{"_name", s.name}};
        if (s.hidden) {
            attr.push_back({"_hidden", "1"});
        }
        put_dict(t, attr);
        t.put<i32>(static_cast<i32>(3 + 2 * k));
        t.put<i32>(-1);
        t.put<i32>(0);
        t.put<i32>(1);
        put_dict(t, {{"_t", std::format("{} {} {}", s.t.x, s.t.y, s.t.z)}});
        put_chunk(children, tag("nTRN"), t);
        ByteWriter sh;
        sh.put<i32>(static_cast<i32>(3 + 2 * k));
        put_dict(sh, {});
        sh.put<i32>(1);
        sh.put<i32>(static_cast<i32>(k));
        put_dict(sh, {});
        put_chunk(children, tag("nSHP"), sh);
    }
    {
        ByteWriter l;
        l.put<i32>(0);
        put_dict(l, {});
        l.put<i32>(-1);
        put_chunk(children, tag("LAYR"), l);
    }
    ByteWriter pal;
    std::vector<u32> from(256, 0); // vox index -> palette index
    for (usize i = 1; i < map.size(); ++i) {
        if (map[i] != 0) {
            from[map[i]] = static_cast<u32>(i);
        }
    }
    for (u32 vi = 1; vi <= 256; ++vi) {
        const u32 pi = vi <= 255 ? from[vi] : 0;
        const PaletteEntry e = pi != 0 ? m.palette[pi] : PaletteEntry{0, 0, 0, 255};
        pal.put<u8>(e.r);
        pal.put<u8>(e.g);
        pal.put<u8>(e.b);
        pal.put<u8>(e.a);
    }
    put_chunk(children, tag("RGBA"), pal);
    for (u32 vi = 1; vi <= 255; ++vi) {
        const u32 pi = from[vi];
        if (pi == 0) {
            continue;
        }
        const PaletteEntry& e = m.palette[pi];
        if (e.material == Material::Diffuse && e.roughness == 0.8f && e.emission == 0.0f) {
            continue;
        }
        const char* type = e.material == Material::Metal      ? "_metal"
                           : e.material == Material::Glass    ? "_glass"
                           : e.material == Material::Emissive ? "_emit"
                                                              : "_diffuse";
        ByteWriter mt;
        mt.put<i32>(static_cast<i32>(vi));
        put_dict(mt, {{"_type", type}, {"_rough", float_str(e.roughness)}, {"_emit", float_str(e.emission)}});
        put_chunk(children, tag("MATL"), mt);
    }

    ByteWriter file;
    file.put<u32>(tag("VOX "));
    file.put<i32>(200);
    file.put<u32>(tag("MAIN"));
    file.put<i32>(0);
    file.put<i32>(static_cast<i32>(children.size()));
    file.bytes(children.buffer().data(), children.size());
    *out = file.take();
    return true;
}

bool vox_import_file(std::string_view path, Model* out, std::string* error) {
    std::string data;
    if (!platform::file_read_all(path, &data, kMaxVoxFile, error)) {
        return false;
    }
    std::string name = platform::path_filename_stem(path);
    if (!vox_import(data, name, out, error)) {
        *error = std::format("{}: {}", path, *error);
        return false;
    }
    return true;
}

bool vox_export_file(const Model& m, std::string_view path, usize* bytes, std::string* error) {
    std::string data;
    if (!vox_export(m, &data, error)) {
        return false;
    }
    *bytes = data.size();
    return platform::file_write_atomic(path, data, error);
}

} // namespace vf::model

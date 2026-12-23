#include "blocks/box_model.h"

#include "blocks/toml_read.h"
#include "platform/platform.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <set>

namespace vf::blocks {
namespace {

using model::Vec3;

std::string number(f32 v) {
    return std::format("{:g}", std::round(v * 10000.0f) / 10000.0f);
}
std::string vec(const Vec3& v) {
    return std::format("[{}, {}, {}]", number(v[0]), number(v[1]), number(v[2]));
}
std::string quote(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}
std::string value(const std::string& v) {
    const bool bare = v == "true" || v == "false" ||
                      (!v.empty() && v.size() < 9 &&
                       std::all_of(v.begin(), v.end(), [](char c) { return c >= '0' && c <= '9'; }) &&
                       (v.size() == 1 || v[0] != '0'));
    return bare ? v : quote(v);
}

bool bare_key(std::string_view s) {
    return !s.empty() && s.size() <= 64 && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
               c == '-';
    });
}

bool numbers(TomlReader& r, const toml::node& n, usize count, f32* out) {
    const toml::array* a = n.as_array();
    if (!a || a->size() != count) {
        return r.fail(n, std::format("expected {} numbers", count));
    }
    for (usize i = 0; i < count; ++i) {
        const auto v = a->get(i)->value<f64>();
        if (!v || !std::isfinite(*v)) {
            return r.fail(*a, std::format("expected {} numbers", count));
        }
        out[i] = static_cast<f32>(*v);
    }
    return true;
}

bool read_face(TomlReader& r, const toml::node& n, BoxFace* f) {
    const toml::table* t = n.as_table();
    if (!t) {
        return r.fail(n, "a face is { texture = \"#slot\", uv = [left, top, right, bottom], rotation = 0 }");
    }
    r.keys(*t, {"texture", "uv", "rotation"});
    std::string texture = "#" + f->texture;
    r.str(*t, "texture", &texture);
    if (!texture.starts_with('#')) {
        return r.fail(*t, "'texture' names a slot of the model: \"#main\"");
    }
    f->texture = texture.substr(1);
    if (const toml::node* uv = t->get("uv")) {
        if (!numbers(r, *uv, 4, f->uv)) {
            return false;
        }
        f->has_uv = true;
    }
    r.integer(*t, "rotation", 0, 270, &f->rotation);
    f->on = true;
    return r.ok();
}

bool read_rotation(TomlReader& r, const toml::node& n, BoxElement* e) {
    const toml::table* t = n.as_table();
    if (!t) {
        return r.fail(n, "'rotation' is { axis = \"y\", angle = 45, origin = [8, 8, 8] }");
    }
    r.keys(*t, {"axis", "angle", "angles", "origin"});
    if (const toml::node* o = t->get("origin"); o && !numbers(r, *o, 3, e->origin.data())) {
        return false;
    }
    if (const toml::node* a = t->get("angles")) {
        return !t->get("axis") ? numbers(r, *a, 3, e->angles.data())
                               : r.fail(*a, "give either axis and angle, or angles");
    }
    std::string axis;
    r.str(*t, "axis", &axis);
    const toml::node* angle = t->get("angle");
    const auto v = angle ? angle->value<f64>() : std::nullopt;
    if (!r.ok() || axis.size() != 1 || axis[0] < 'x' || axis[0] > 'z' || !v || !std::isfinite(*v)) {
        return r.ok() ? r.fail(n, "a rotation needs axis = \"x\", \"y\" or \"z\" and an angle") : false;
    }
    e->angles[static_cast<usize>(axis[0] - 'x')] = static_cast<f32>(*v);
    return true;
}

bool read_when(TomlReader& r, const toml::node& n, std::vector<Condition>* out) {
    const toml::table* t = n.as_table();
    if (!t) {
        return r.fail(n, "'when' must be { property = value or [values] }");
    }
    for (const auto& [key, node] : *t) {
        Condition c;
        c.property = key.str();
        if (!r.values(node, &c.values)) {
            return false;
        }
        out->push_back(std::move(c));
    }
    return true;
}

bool read_box(TomlReader& r, const toml::table& t, BoxElement* e) {
    r.keys(t, {"name", "from", "to", "rotation", "faces", "cull", "when", "wind", "solid"});
    r.str(t, "name", &e->name);
    for (const auto& [key, dst] : {std::pair{"from", &e->from}, std::pair{"to", &e->to}}) {
        const toml::node* n = t.get(key);
        if (!n) {
            return r.fail(t, std::format("an element needs '{}' = [x, y, z] in 1/16 of a block", key));
        }
        if (!numbers(r, *n, 3, dst->data())) {
            return false;
        }
    }
    if (const toml::node* n = t.get("rotation"); n && !read_rotation(r, *n, e)) {
        return false;
    }
    if (const toml::node* n = t.get("faces")) {
        const toml::table* faces = n->as_table();
        if (!faces || !r.keys(*faces, {"all", "north", "east", "south", "west", "up", "down"})) {
            return r.ok() ? r.fail(*n, "'faces' is { all = { texture = \"#main\" }, up = { ... } }") : false;
        }
        BoxFace all;
        const toml::node* a = faces->get("all");
        all.on = a != nullptr;
        if (a && !read_face(r, *a, &all)) {
            return false;
        }
        for (u8 d = 0; d < 6; ++d) {
            e->faces[d] = all;
            if (const toml::node* f = faces->get(kDirName[d]); f && !read_face(r, *f, &e->faces[d])) {
                return false;
            }
        }
    }
    if (const toml::node* n = t.get("cull")) {
        const toml::table* cull = n->as_table();
        if (!cull || !r.keys(*cull, {"north", "east", "south", "west", "up", "down"})) {
            return r.ok() ? r.fail(*n, "'cull' is { down = true }") : false;
        }
        for (u8 d = 0; d < 6; ++d) {
            r.boolean(*cull, kDirName[d], &e->faces[d].cull);
        }
    }
    if (const toml::node* n = t.get("when"); n && !read_when(r, *n, &e->when)) {
        return false;
    }
    if (const toml::node* n = t.get("wind")) {
        const auto v = n->value<f64>();
        if (!v) {
            return r.fail(*n, "'wind' is a number 0..1");
        }
        e->wind = static_cast<f32>(*v);
    }
    r.boolean(t, "solid", &e->solid);
    return r.ok();
}

std::string face_toml(const BoxFace& f) {
    std::string out = "{ texture = " + quote("#" + f.texture);
    if (f.has_uv) {
        out += std::format(", uv = [{}, {}, {}, {}]", number(f.uv[0]), number(f.uv[1]), number(f.uv[2]),
                           number(f.uv[3]));
    }
    if (f.rotation != 0) {
        out += std::format(", rotation = {}", f.rotation);
    }
    return out + " }";
}

} // namespace

const BoxTexture* BoxModel::texture(std::string_view slot) const {
    const auto it =
        std::find_if(textures.begin(), textures.end(), [&](const auto& t) { return t.slot == slot; });
    return it == textures.end() ? nullptr : &*it;
}
BoxTexture* BoxModel::texture(std::string_view slot) {
    return const_cast<BoxTexture*>(static_cast<const BoxModel*>(this)->texture(slot));
}

std::string relative_path(std::string_view from_dir, std::string_view path) {
    const auto split = [](std::string_view s) {
        std::vector<std::string> out(1);
        for (const char c : s) {
            if (c == '/' || c == '\\') {
                if (!out.back().empty()) {
                    out.emplace_back();
                }
            } else {
                out.back() += c;
            }
        }
        if (out.back().empty()) {
            out.pop_back();
        }
        return out;
    };
    const std::vector<std::string> a = split(from_dir), b = split(path);
    usize same = 0;
    while (same < a.size() && same + 1 < b.size() && a[same] == b[same]) {
        ++same;
    }
    std::string out;
    for (usize i = same; same > 0 && i < a.size(); ++i) { // another drive: the whole path
        out += "../";
    }
    for (usize i = same; i < b.size(); ++i) {
        out += b[i] + (i + 1 < b.size() ? "/" : "");
    }
    return out;
}

bool validate(const BoxModel& m, std::string* error) {
    const auto fail = [&](std::string what) {
        *error = std::move(what);
        return false;
    };
    if (m.elements.size() > kMaxBoxElements || m.textures.size() > kMaxBoxTextures) {
        return fail(std::format("a model holds at most {} elements and {} textures", kMaxBoxElements,
                                kMaxBoxTextures));
    }
    if (std::min(m.texture_size[0], m.texture_size[1]) < 1 ||
        std::max(m.texture_size[0], m.texture_size[1]) > kMaxTextureSide) {
        return fail(std::format("texture_size must be 1..{} pixels", kMaxTextureSide));
    }
    std::set<std::string_view> slots;
    for (const BoxTexture& t : m.textures) {
        if (!bare_key(t.slot) || !slots.insert(t.slot).second) {
            return fail(
                std::format("texture '{}': the name must be unique, of letters, digits, _ and -", t.slot));
        }
        if (t.image && std::max(t.image->width, t.image->height) > kMaxTextureSide) {
            return fail(std::format("texture '{}' is {} x {} pixels, at most {} are possible", t.slot,
                                    t.image->width, t.image->height, kMaxTextureSide));
        }
    }
    for (usize i = 0; i < m.elements.size(); ++i) {
        const BoxElement& e = m.elements[i];
        const auto bad = [&](std::string_view what) {
            return fail(std::format("element {} '{}': {}", i, e.name, what));
        };
        u32 flat = 0;
        for (usize a = 0; a < 3; ++a) {
            if (!(e.from[a] >= kBoxMin && e.to[a] <= kBoxMax && e.from[a] <= e.to[a])) {
                return bad(std::format("needs from <= to within {}..{}", kBoxMin, kBoxMax));
            }
            if (!(std::abs(e.angles[a]) <= 360) || !(std::abs(e.origin[a]) <= 64)) {
                return bad("the rotation needs angles within 360 degrees and an origin near the block");
            }
            flat += e.from[a] == e.to[a];
        }
        if (!m.turns.empty() && e.angles[2] != 0) {
            return bad("a model with 'turns' has no boxes turned about Z");
        }
        if (flat > 1) {
            return bad("only one side may be zero (a plane, as leaves have)");
        }
        if (!(e.wind >= 0 && e.wind <= 1)) {
            return bad("'wind' must be 0..1");
        }
        for (const BoxFace& f : e.faces) {
            if (f.rotation % 90 != 0 || f.rotation < 0 || f.rotation > 270) {
                return bad("a face turns by 0, 90, 180 or 270 degrees");
            }
            if (!bare_key(f.texture)) {
                return bad(std::format("'{}' is not a texture name", f.texture));
            }
            for (const f32 v : f.uv) {
                if (!(v >= 0 && v <= 16)) {
                    return bad("uv is in 1/16 of the picture, 0..16");
                }
            }
        }
        for (const Condition& c : e.when) {
            if (!bare_key(c.property) || c.values.empty()) {
                return bad("'when' is { property = value or [values] }");
            }
        }
    }
    return true;
}

bool parse_box_model(std::string_view text, std::string_view path, BoxModel* out,
                     std::vector<std::string>* warnings, std::string* error,
                     const model::ImageFiles* images) {
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        *error = std::format("{}:{}: TOML syntax error: {}", path, parsed.error().source().begin.line,
                             parsed.error().description());
        return false;
    }
    const toml::table& t = parsed.table();
    TomlReader r(path, error);
    r.keys(t, {"texture_size", "material_rotates", "collision_height", "turns", "textures", "element"});
    BoxModel m;
    const usize slash = path.find_last_of("/\\") + 1; // npos + 1 = 0
    const std::string dir(path.substr(0, slash));
    m.name = path.substr(slash, path.find('.', slash) - slash);
    r.boolean(t, "material_rotates", &m.material_rotates);
    r.integer(t, "collision_height", 0, 32, &m.collision_height);
    r.str(t, "turns", &m.turns);
    if (const toml::node* n = t.get("texture_size")) {
        f32 size[2];
        if (!numbers(r, *n, 2, size)) {
            return false;
        }
        m.texture_size[0] = static_cast<i32>(std::clamp(size[0], 0.0f, 1e6f));
        m.texture_size[1] = static_cast<i32>(std::clamp(size[1], 0.0f, 1e6f));
    }
    if (const toml::node* n = t.get("textures")) {
        const toml::table* textures = n->as_table();
        if (!textures) {
            return r.fail(*n, "'textures' is { main = \"../textures/oak.png\" }");
        }
        for (const auto& [key, node] : *textures) {
            BoxTexture x;
            x.slot = key.str();
            std::string file;
            r.str(*textures, key.str(), &file);
            if (!r.ok() || file.empty()) {
                return r.ok() ? r.fail(node, "expected the path of a PNG file") : false;
            }
            if (images) {
                if (const auto it = images->find(file.substr(file.find_last_of('/') + 1));
                    it != images->end()) {
                    x.path = file;
                    x.image = it->second;
                    m.textures.push_back(std::move(x));
                    continue;
                }
            }
            x.path = platform::path_absolute(dir + file);
            if (!platform::file_exists(x.path)) {
                x.path = platform::path_absolute(platform::file_exists(file) ? file : dir + file);
            }
            auto image = std::make_shared<model::Image>();
            std::string why;
            if (model::load_image(x.path, image.get(), &why)) {
                x.image = std::move(image);
            } else {
                warnings->push_back(std::format("texture '{}': {}", x.slot, why));
            }
            m.textures.push_back(std::move(x));
        }
    }
    if (const toml::node* n = t.get("element")) {
        const toml::array* a = n->as_array();
        for (usize i = 0; !a || i < a->size(); ++i) {
            const toml::table* e = a ? a->get(i)->as_table() : nullptr;
            if (!e) {
                return r.fail(*n, "elements are [[element]] tables");
            }
            m.elements.emplace_back();
            if (!read_box(r, *e, &m.elements.back())) {
                return false;
            }
        }
    }
    if (!r.ok()) {
        return false;
    }
    if (!validate(m, error)) {
        *error = std::format("{}: {}", path, *error);
        return false;
    }
    *out = std::move(m);
    return true;
}

std::string box_model_to_toml(const BoxModel& m, std::string_view path) {
    const usize slash = path.find_last_of("/\\");
    const std::string_view dir = slash == std::string_view::npos ? std::string_view() : path.substr(0, slash);
    std::string out =
        std::format("# Block model (docs/architecture/08-persistence-content.md). Units: 1/16 of a block.\n"
                    "texture_size = [{}, {}]\n",
                    m.texture_size[0], m.texture_size[1]);
    if (m.material_rotates) {
        out += "material_rotates = true\n";
    }
    if (m.collision_height > 0) {
        out += std::format("collision_height = {}\n", m.collision_height);
    }
    if (!m.turns.empty()) {
        out += std::format("turns = \"{}\"\n", m.turns);
    }
    // Keys are read back sorted: written sorted too, a file does not change by itself.
    std::map<std::string_view, std::string> textures;
    for (const BoxTexture& t : m.textures) {
        if (!t.path.empty()) {
            textures[t.slot] = relative_path(dir, t.path);
        }
    }
    out += textures.empty() ? "" : "\n[textures]\n";
    for (const auto& [slot, file] : textures) {
        out += std::format("{} = {}\n", slot, quote(file));
    }
    for (const BoxElement& e : m.elements) {
        out += std::format("\n[[element]]\nname = {}\nfrom = {}\nto = {}\n", quote(e.name), vec(e.from),
                           vec(e.to));
        const i32 turned = (e.angles[0] != 0) + (e.angles[1] != 0) + (e.angles[2] != 0);
        if (turned == 1) {
            const usize a = e.angles[0] != 0 ? 0 : e.angles[1] != 0 ? 1 : 2;
            out += std::format("rotation = {{ axis = \"{}\", angle = {}, origin = {} }}\n", "xyz"[a],
                               number(e.angles[a]), vec(e.origin));
        } else if (turned > 1) {
            out += std::format("rotation = {{ angles = {}, origin = {} }}\n", vec(e.angles), vec(e.origin));
        }
        BoxFace first = e.faces[0];
        first.cull = false;
        const bool all = first.on && std::all_of(std::begin(e.faces), std::end(e.faces), [&](BoxFace f) {
                             f.cull = false;
                             return f == first;
                         });
        std::string faces, cull;
        for (u8 d = 0; d < 6; ++d) {
            if (e.faces[d].on && !all) {
                faces +=
                    std::format("{}{} = {}", faces.empty() ? "" : ", ", kDirName[d], face_toml(e.faces[d]));
            }
            if (e.faces[d].cull) {
                cull += std::format("{}{} = true", cull.empty() ? "" : ", ", kDirName[d]);
            }
        }
        out += all ? std::format("faces = {{ all = {} }}\n", face_toml(first))
                   : std::format("faces = {{ {} }}\n", faces);
        if (!cull.empty()) {
            out += std::format("cull = {{ {} }}\n", cull);
        }
        if (!e.when.empty()) {
            std::string when;
            std::vector<Condition> sorted = e.when;
            std::stable_sort(sorted.begin(), sorted.end(),
                             [](const Condition& a, const Condition& b) { return a.property < b.property; });
            for (const Condition& c : sorted) {
                std::string values;
                for (const std::string& v : c.values) {
                    values += (values.empty() ? "" : ", ") + value(v);
                }
                when += std::format("{}{} = {}", when.empty() ? "" : ", ", c.property,
                                    c.values.size() == 1 ? values : "[" + values + "]");
            }
            out += std::format("when = {{ {} }}\n", when);
        }
        if (e.wind > 0) {
            out += std::format("wind = {}\n", number(e.wind));
        }
        if (e.solid) {
            out += "solid = true\n";
        }
    }
    return out;
}

// ---- geometry ----

FaceFrame face_frame(const BoxElement& e, u8 face) {
    const Vec3 &a = e.from, &b = e.to;
    const f32 w = b[0] - a[0], h = b[1] - a[1], d = b[2] - a[2];
    switch (face) {
    case North:
        return {{b[0], b[1], a[2]}, {-w, 0, 0}, {0, -h, 0}};
    case South:
        return {{a[0], b[1], b[2]}, {w, 0, 0}, {0, -h, 0}};
    case West:
        return {{a[0], b[1], a[2]}, {0, 0, d}, {0, -h, 0}};
    case East:
        return {{b[0], b[1], b[2]}, {0, 0, -d}, {0, -h, 0}};
    case Up:
        return {{a[0], b[1], a[2]}, {w, 0, 0}, {0, 0, d}};
    default:
        return {{a[0], a[1], b[2]}, {w, 0, 0}, {0, 0, -d}};
    }
}

void auto_uv(const BoxElement& e, u8 face, f32 (&uv)[4]) {
    const FaceFrame f = face_frame(e, face);
    const auto along = [&](const Vec3& dir, f32* lo, f32* hi) { // the place in the block, 0..16
        for (usize a = 0; a < 3; ++a) {
            if (dir[a] != 0) {
                *lo = dir[a] > 0 ? f.corner[a] : 16 - f.corner[a];
                *hi = *lo + std::abs(dir[a]);
            }
        }
        const f32 shift = std::floor(*lo / 16) * 16; // the upper block of a door starts again
        *lo -= shift;
        *hi -= shift;
        if (*hi > 16) { // crosses the border of blocks: keep the size if it fits
            *lo = std::max(0.0f, *lo - (*hi - 16));
            *hi = 16;
        }
    };
    uv[0] = uv[1] = uv[2] = uv[3] = 0;
    along(f.right, &uv[0], &uv[2]);
    along(f.down, &uv[1], &uv[3]);
}

void face_uv(const BoxElement& e, u8 face, f32 (&uv)[4]) {
    if (e.faces[face].has_uv) {
        std::copy(std::begin(e.faces[face].uv), std::end(e.faces[face].uv), uv);
    } else {
        auto_uv(e, face, uv);
    }
}

model::Affine element_matrix(const BoxElement& e) {
    model::Affine to, back;
    for (usize a = 0; a < 3; ++a) {
        to.m[a][3] = e.origin[a];
        back.m[a][3] = -e.origin[a];
    }
    return to * model::rotation_matrix(e.angles) * back;
}

BoxElement turned_to(const BoxElement& e, std::string_view side) {
    const i32 quarters = side == "west" ? 1 : side == "south" ? 2 : side == "east" ? 3 : 0;
    BoxElement t = e;
    for (i32 q = 0; q < quarters; ++q) { // around the middle of the block: x' = z, z' = 16 - x
        const Vec3 o = t.origin;
        const Vec3 way{o[2] - o[0], 0, 16 - o[0] - o[2]};
        for (usize a = 0; a < 3; ++a) {
            t.from[a] += way[a];
            t.to[a] += way[a];
            t.origin[a] += way[a];
        }
        t.angles[1] += 90; // the last turn: validate() has none about Z
    }
    return t;
}

FaceGrid face_grid(const BoxElement& e, u8 face, i32 tw, i32 th) {
    f32 uv[4];
    face_uv(e, face, uv);
    const i32 turn = e.faces[face].rotation / 90;
    const auto cells = [](f32 a, f32 b, i32 side) {
        return std::max(1, static_cast<i32>(std::lround(std::abs(b - a) * static_cast<f32>(side) / 16.0f)));
    };
    const i32 pw = cells(uv[0], uv[2], tw), ph = cells(uv[1], uv[3], th);
    FaceGrid g;
    g.width = turn & 1 ? ph : pw;
    g.height = turn & 1 ? pw : ph;
    g.cells.reserve(static_cast<usize>(g.width) * static_cast<usize>(g.height));
    for (i32 j = 0; j < g.height; ++j) {
        for (i32 i = 0; i < g.width; ++i) {
            const f32 s = (static_cast<f32>(i) + 0.5f) / static_cast<f32>(g.width);
            const f32 t = (static_cast<f32>(j) + 0.5f) / static_cast<f32>(g.height);
            const f32 ps = turn == 0 ? s : turn == 1 ? t : turn == 2 ? 1 - s : 1 - t;
            const f32 pt = turn == 0 ? t : turn == 1 ? 1 - s : turn == 2 ? 1 - t : s;
            const i32 x =
                static_cast<i32>(std::floor((uv[0] + (uv[2] - uv[0]) * ps) * static_cast<f32>(tw) / 16.0f));
            const i32 y =
                static_cast<i32>(std::floor((uv[1] + (uv[3] - uv[1]) * pt) * static_cast<f32>(th) / 16.0f));
            g.cells.push_back(x < 0 || y < 0 || x >= tw || y >= th ? -1 : y * tw + x);
        }
    }
    return g;
}

bool shown_in(const BoxElement& e, std::span<const std::pair<std::string, std::string>> state) {
    return std::all_of(e.when.begin(), e.when.end(), [&](const Condition& c) {
        const auto it =
            std::find_if(state.begin(), state.end(), [&](const auto& s) { return s.first == c.property; });
        return it == state.end() || std::find(c.values.begin(), c.values.end(), it->second) != c.values.end();
    });
}

// ---- pixels ----

bool parse_pixel_tool(std::string_view s, PixelTool* out) {
    constexpr std::string_view kNames[] = {"pencil", "line", "rect", "fill", "replace"};
    const auto it = std::find(std::begin(kNames), std::end(kNames), s);
    *out = static_cast<PixelTool>(it - std::begin(kNames));
    return it != std::end(kNames);
}

model::Image make_texture(i32 width, i32 height, u32 rgba) {
    model::Image img;
    img.width = width;
    img.height = height;
    img.pixels.assign(static_cast<usize>(width) * static_cast<usize>(height), rgba);
    return img;
}

u32 paint(model::Image& img, PixelTool tool, std::span<const Pixel> points, u32 rgba) {
    u32 changed = 0;
    const auto inside = [&](i32 x, i32 y) { return x >= 0 && y >= 0 && x < img.width && y < img.height; };
    const auto put = [&](i32 x, i32 y) {
        if (inside(x, y)) {
            u32& p = img.pixels[static_cast<usize>(y * img.width + x)];
            changed += p != rgba;
            p = rgba;
        }
    };
    if (tool == PixelTool::Rect && points.size() >= 2) {
        const Pixel a = points[0], b = points[1];
        for (i32 y = std::max(0, std::min(a.y, b.y)); y <= std::min(img.height - 1, std::max(a.y, b.y));
             ++y) {
            for (i32 x = std::max(0, std::min(a.x, b.x)); x <= std::min(img.width - 1, std::max(a.x, b.x));
                 ++x) {
                put(x, y);
            }
        }
        return changed;
    }
    for (usize i = 0; i < points.size(); ++i) {
        const Pixel p = points[i];
        if (tool == PixelTool::Line && i > 0) {
            Pixel q = points[i - 1]; // Bresenham
            const i32 dx = std::abs(p.x - q.x), dy = -std::abs(p.y - q.y);
            const i32 sx = q.x < p.x ? 1 : -1, sy = q.y < p.y ? 1 : -1;
            for (i32 err = dx + dy; q.x != p.x || q.y != p.y;) {
                put(q.x, q.y);
                const i32 e2 = 2 * err;
                if (e2 >= dy) {
                    err += dy;
                    q.x += sx;
                }
                if (e2 <= dx) {
                    err += dx;
                    q.y += sy;
                }
            }
        }
        if (tool != PixelTool::Fill && tool != PixelTool::Replace) {
            put(p.x, p.y);
            continue;
        }
        if (!inside(p.x, p.y) || img.at(p.x, p.y) == rgba) {
            continue;
        }
        const u32 old = img.at(p.x, p.y);
        if (tool == PixelTool::Replace) {
            for (u32& v : img.pixels) {
                changed += v == old;
                v = v == old ? rgba : v;
            }
            continue;
        }
        std::vector<Pixel> todo{p};
        put(p.x, p.y);
        while (!todo.empty()) {
            const Pixel c = todo.back();
            todo.pop_back();
            for (const Pixel n :
                 {Pixel{c.x - 1, c.y}, Pixel{c.x + 1, c.y}, Pixel{c.x, c.y - 1}, Pixel{c.x, c.y + 1}}) {
                if (inside(n.x, n.y) && img.at(n.x, n.y) == old) {
                    put(n.x, n.y);
                    todo.push_back(n);
                }
            }
        }
    }
    return changed;
}

} // namespace vf::blocks

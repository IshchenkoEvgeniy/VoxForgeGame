#include "blocks/family.h"

#include "blocks/toml_read.h"
#include "model/file.h"
#include "model/image.h"
#include "model/ops.h"
#include "platform/platform.h"
#include "world/voxel_registry.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace vf::blocks {
namespace {

constexpr const char* kPatterns[] = {"solid", "planks", "log", "stone", "bricks"};
constexpr usize kMaxFamilyPalette = 4096;

u32 hash3(i32 x, i32 y, i32 z) {
    u32 h = static_cast<u32>(x) * 0x8DA6B343u ^ static_cast<u32>(y) * 0xD8163841u ^
            static_cast<u32>(z) * 0xCB1AB31Fu;
    h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
    h = (h ^ (h >> 12)) * 0x297A2D39u;
    return h ^ (h >> 15);
}

struct Rgba {
    u8 r = 160, g = 160, b = 160, a = 255;
};

Rgba shade(Rgba c, i32 percent) {
    const auto f = [&](u8 v) { return static_cast<u8>(std::clamp(v * percent / 100, 0, 255)); };
    return {f(c.r), f(c.g), f(c.b), c.a};
}

// The voxel of a generated material cube. Every pattern repeats after 16 voxels.
Rgba pattern_color(std::string_view pattern, IVec3 p, Rgba base, Rgba second) {
    const u32 h = hash3(p.x, p.y, p.z);
    if (pattern == "planks") {
        const i32 row = p.y / 4;
        const i32 joint = (row * 5 + 3) & 15;
        const bool seam = p.y % 4 == 0 || (p.y % 4 == 3 && p.z % 4 == 0 && p.x > 0 && p.x < 15 && p.z > 0) ||
                          (p.x == joint && p.y % 4 != 0);
        if (seam) {
            return second;
        }
        const u32 grain = hash3((p.x + row * 7) / 5, p.y, p.z / 4);
        return shade(base, 94 + static_cast<i32>(grain % 3) * 6);
    }
    if (pattern == "log") {
        const i32 ring = std::max(std::abs(2 * p.x - 15), std::abs(2 * p.z - 15)) / 2; // 0..7
        if (ring == 7) {
            return shade(second, hash3(p.x, p.y / 3, p.z) % 3 == 0 ? 82 : 100);
        }
        return shade(base, ring % 2 == 0 ? 100 : 86);
    }
    if (pattern == "stone") {
        const u32 blob = hash3(p.x / 3, p.y / 3, p.z / 3);
        return shade(base, 90 + static_cast<i32>(blob % 3) * 6 + static_cast<i32>(h % 3) * 3);
    }
    if (pattern == "bricks") {
        const i32 row = p.y / 4;
        const i32 along = (p.x + p.z + (row % 2) * 4) & 7;
        if (p.y % 4 == 3 || along == 7) {
            return second;
        }
        return shade(base, 92 + static_cast<i32>(hash3((p.x + p.z + (row % 2) * 4) / 8, row, 0) % 4) * 5);
    }
    return base;
}

class PaletteBuilder {
  public:
    explicit PaletteBuilder(std::vector<model::PaletteEntry>* out) : m_out(out) { out->assign(1, {}); }
    u16 add(const model::PaletteEntry& e) {
        for (usize i = 1; i < m_out->size(); ++i) {
            const model::PaletteEntry& o = (*m_out)[i];
            if (o.r == e.r && o.g == e.g && o.b == e.b && o.a == e.a && o.material == e.material &&
                o.roughness == e.roughness && o.emission == e.emission) {
                return static_cast<u16>(i);
            }
        }
        if (m_out->size() >= kMaxFamilyPalette) {
            return 0;
        }
        m_out->push_back(e);
        m_out->back().name.clear();
        return static_cast<u16>(m_out->size() - 1);
    }

  private:
    std::vector<model::PaletteEntry>* m_out;
};

bool build_cube(const Family& f, const SlotMaterial& m, PaletteBuilder& palette, std::vector<u16>* cube,
                std::string* error) {
    cube->assign(kCellVoxels, 0);
    if (!m.model.empty()) {
        const std::string dir = platform::path_parent(f.path);
        const std::string path =
            platform::file_exists(m.model) || dir.empty() ? m.model : dir + "/" + m.model;
        model::Model src;
        u32 active = 0;
        if (!model::load_model(path, &src, &active, error)) {
            return false;
        }
        const IBox cell{{0, 0, 0}, {kCell - 1, kCell - 1, kCell - 1}};
        if (!(src.bounds() == cell)) {
            *error = std::format("{}: a material is a cube of voxels 0..15 on every axis", path);
            return false;
        }
        std::vector<u16> vox;
        model::read_region(src, nullptr, cell, &vox);
        std::vector<u16> map(src.palette.size(), 0);
        for (usize i = 0; i < vox.size(); ++i) {
            if (vox[i] == 0) {
                *error = std::format("{}: the material cube has holes", path);
                return false;
            }
            if (map[vox[i]] == 0) {
                map[vox[i]] = palette.add(src.palette[vox[i]]);
            }
            (*cube)[i] = map[vox[i]]; // both are x, z, y
        }
    } else {
        Rgba base, second;
        if (!model::parse_hex_color(m.color, &base.r, &base.g, &base.b, &base.a)) {
            *error = std::format("material '{}': 'color' must be #rrggbb, not \"{}\"", m.slot, m.color);
            return false;
        }
        second = shade(base, m.pattern == "log" ? 55 : m.pattern == "bricks" ? 150 : 72);
        if (!m.color2.empty() &&
            !model::parse_hex_color(m.color2, &second.r, &second.g, &second.b, &second.a)) {
            *error = std::format("material '{}': 'color2' must be #rrggbb, not \"{}\"", m.slot, m.color2);
            return false;
        }
        for (i32 y = 0; y < kCell; ++y) {
            for (i32 z = 0; z < kCell; ++z) {
                for (i32 x = 0; x < kCell; ++x) {
                    const Rgba c = pattern_color(m.pattern, {x, y, z}, base, second);
                    model::PaletteEntry e;
                    e.r = c.r;
                    e.g = c.g;
                    e.b = c.b;
                    e.a = c.a;
                    if (c.a < 255) {
                        e.material = model::Material::Glass;
                    }
                    (*cube)[cell_index({x, y, z})] = palette.add(e);
                }
            }
        }
    }
    if (std::find(cube->begin(), cube->end(), u16{0}) != cube->end()) {
        *error = std::format("the materials have more than {} colours", kMaxFamilyPalette);
        return false;
    }
    return true;
}

void raster(const Shape& s, const StateGeometry& src, const Orientation& turn,
            const std::vector<const std::vector<u16>*>& cubes, std::vector<u16>* out) {
    out->assign(kCellVoxels, 0);
    // The pattern of a turned material: where the voxel was in the drawing.
    std::vector<u16> origin;
    if (s.material_rotates) {
        origin.resize(kCellVoxels);
        for (i32 i = 0; i < static_cast<i32>(kCellVoxels); ++i) {
            const IVec3 p{i & 15, i >> 8, (i >> 4) & 15};
            Orientation o = turn;
            o.upper = false; // the cube repeats: both blocks of a tall drawing look alike
            origin[cell_index(o.apply(p))] = static_cast<u16>(i);
        }
    }
    for (const Box& b : src.boxes) {
        const std::vector<u16>& cube = *cubes[b.element];
        for (i32 y = b.from.y; y < b.to.y; ++y) {
            for (i32 z = b.from.z; z < b.to.z; ++z) {
                for (i32 x = b.from.x; x < b.to.x; ++x) {
                    const usize i = cell_index({x, y, z});
                    (*out)[i] = cube[s.material_rotates ? origin[i] : i];
                }
            }
        }
    }
}

void measure(StateGeometry* g) {
    u32 covered[6] = {};
    for (i32 i = 0; i < static_cast<i32>(kCellVoxels); ++i) {
        if (g->voxels[static_cast<usize>(i)] == 0) {
            continue;
        }
        const i32 x = i & 15, z = (i >> 4) & 15, y = i >> 8;
        g->height = std::max(g->height, static_cast<u8>(y + 1));
        covered[North] += z == 0;
        covered[South] += z == 15;
        covered[West] += x == 0;
        covered[East] += x == 15;
        covered[Down] += y == 0;
        covered[Up] += y == 15;
    }
    for (u32 d = 0; d < 6; ++d) {
        g->full_faces |= static_cast<u8>((covered[d] == 256) << d);
    }
}

bool read_params(TomlReader& r, const toml::table& t, std::vector<Param>* out) {
    const toml::node* n = t.get("params");
    if (!n) {
        return true;
    }
    const toml::table* p = n->as_table();
    if (!p) {
        return r.fail(*n, "'params' must be a table of integers");
    }
    for (const auto& [key, node] : *p) {
        Param param;
        param.name = key.str();
        r.integer(*p, key.str(), -1024, 1024, &param.value);
        out->push_back(std::move(param));
    }
    return r.ok();
}

std::string quoted(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}

bool bare_value(std::string_view v) { // written without quotes: booleans and integers
    return v == "true" ||
           v == "false" || (!v.empty() && v.size() < 10 && std::all_of(v.begin(), v.end(), [](char c) {
               return c >= '0' && c <= '9';
           }) && (v == "0" || v[0] != '0'));
}
std::string value_toml(std::string_view v) {
    return bare_value(v) ? std::string(v) : quoted(v);
}

template <class T, class F> std::string list_toml(const T& items, F&& f) {
    std::string out = "[";
    for (const auto& i : items) {
        out += out.size() > 1 ? ", " : "";
        out += f(i);
    }
    return out + "]";
}
std::string strings_toml(const std::vector<std::string>& v) {
    return list_toml(v, [](const std::string& s) { return quoted(s); });
}
std::string values_toml(const std::vector<std::string>& v) {
    return list_toml(v, [](const std::string& s) { return value_toml(s); });
}
std::string params_toml(const std::vector<Param>& params) {
    std::string out = "{ ";
    for (const Param& p : params) {
        out += std::format("{}{} = {}", out.size() > 2 ? ", " : "", p.name, p.value);
    }
    return out + " }";
}

} // namespace

void bind_rules(BlockType* t) {
    const auto prop = [&](std::string_view name) {
        return name.empty() ? -1 : find_property(t->shape.properties, name);
    };
    t->facing = prop("facing");
    t->half = prop("half");
    t->corner = prop("shape");
    t->axis = prop("axis");
    t->interact = prop(t->shape.interact);
    t->tall = prop(t->shape.tall);
    for (const std::string& tag : t->shape.tags) {
        t->tags.push_back(tag_hash(tag));
    }
    for (const Rule& r : t->shape.rules) {
        BlockType::BoundRule b{};
        b.kind = r.kind;
        b.full_face = r.full_face;
        b.property = prop(r.property);
        b.up = prop("up");
        b.rule = &r;
        for (u32 d = 0; d < 4; ++d) {
            b.sides[d] = prop(kDirName[d]);
        }
        for (const std::string& tag : r.tags) {
            b.tags.push_back(tag_hash(tag));
        }
        t->rules.push_back(std::move(b));
    }
}

u64 tag_hash(std::string_view s) {
    u64 h = 0xcbf29ce484222325ull;
    for (const char c : s) {
        h = (h ^ static_cast<u8>(c)) * 0x100000001b3ull;
    }
    return h;
}

bool is_pattern(std::string_view name) {
    return std::find(std::begin(kPatterns), std::end(kPatterns), name) != std::end(kPatterns);
}

bool valid_family_name(std::string_view name) {
    return world::is_voxel_identifier(name) && name.size() <= 64;
}

std::string member_name(const Family& f, const Member& m) {
    return m.name.empty() ? f.name + "_" + m.shape : m.name;
}

bool BlockType::set(u32* state, i32 prop, std::string_view value) const {
    if (prop < 0) {
        return false;
    }
    const Property& p = shape.properties[static_cast<usize>(prop)];
    const auto it = std::find(p.values.begin(), p.values.end(), value);
    if (it == p.values.end()) {
        return false;
    }
    *state =
        with_value(shape.properties, *state, static_cast<u32>(prop), static_cast<u32>(it - p.values.begin()));
    return true;
}

u8 BlockType::dir(u32 state) const {
    if (facing < 0) {
        return North;
    }
    const std::string& v = value(state, facing);
    for (u8 d = 0; d < 4; ++d) {
        if (v == kDirName[d]) {
            return d;
        }
    }
    return North;
}

std::string BlockType::state_name(u32 state) const {
    return shape.properties.empty() ? name : std::format("{}[{}]", name, state_text(shape.properties, state));
}

bool BlockType::parse_state(std::string_view text, u32* state, std::string* error) const {
    *state = default_state(shape.properties);
    while (!text.empty()) {
        const usize comma = std::min(text.find(','), text.size());
        const std::string_view pair = text.substr(0, comma);
        text.remove_prefix(std::min(comma + 1, text.size()));
        const usize eq = pair.find('=');
        const std::string_view key = pair.substr(0, eq);
        if (eq == std::string_view::npos ||
            !set(state, find_property(shape.properties, key), pair.substr(eq + 1))) {
            std::string known;
            for (const Property& p : shape.properties) {
                known += (known.empty() ? "" : ", ") + p.name + " = " + values_toml(p.values);
            }
            *error = std::format("block '{}' has no state '{}' ({})", name, pair,
                                 known.empty() ? "it has no properties" : known);
            return false;
        }
    }
    return true;
}

const BlockType* BlockSet::find(std::string_view name) const {
    for (const auto& t : types) {
        if (t->name == name) {
            return t.get();
        }
    }
    return nullptr;
}

bool parse_family(std::string_view text, std::string_view path, Family* out, std::string* error) {
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        *error = std::format("{}:{}: TOML syntax error: {}", path, parsed.error().source().begin.line,
                             parsed.error().description());
        return false;
    }
    const toml::table& t = parsed.table();
    TomlReader r(path, error);
    r.keys(t, {"format", "name", "params", "material", "block"});
    Family f;
    f.path = path;
    i32 format = 0;
    r.integer(t, "format", 1, static_cast<i32>(kFamilyFormatVersion), &format);
    r.str(t, "name", &f.name);
    if (!r.ok() || !read_params(r, t, &f.params)) {
        return false;
    }
    if (format == 0 || !valid_family_name(f.name)) {
        return r.fail(t, "a family needs 'format = 1' and a 'name' of a-z, 0-9 and _");
    }
    const toml::table* material = t["material"].as_table();
    if (!material || material->empty()) {
        return r.fail(t, "a family needs a material: [material.main]");
    }
    for (const auto& [key, node] : *material) {
        const toml::table* m = node.as_table();
        if (!m) {
            return r.fail(node, "a material slot is a table: [material.main]");
        }
        r.keys(*m, {"pattern", "color", "color2", "model"});
        SlotMaterial slot;
        slot.slot = key.str();
        r.str(*m, "pattern", &slot.pattern);
        r.str(*m, "color", &slot.color);
        r.str(*m, "color2", &slot.color2);
        r.str(*m, "model", &slot.model);
        if (r.ok() && !is_pattern(slot.pattern)) {
            return r.fail(
                node, std::format("unknown pattern '{}' (solid, planks, log, stone, bricks)", slot.pattern));
        }
        f.material.push_back(std::move(slot));
    }
    if (const toml::node* n = t.get("block")) {
        const toml::array* a = n->as_array();
        if (!a) {
            return r.fail(*n, "members are written as [[block]] tables");
        }
        for (const toml::node& e : *a) {
            const toml::table* b = e.as_table();
            if (!b) {
                return r.fail(e, "members are written as [[block]] tables");
            }
            r.keys(*b, {"shape", "name", "params", "values", "tags", "rule"});
            Member m;
            r.str(*b, "shape", &m.shape);
            r.str(*b, "name", &m.name);
            if (m.shape.empty()) {
                return r.fail(e, "a member needs a 'shape'");
            }
            if (!m.name.empty() && !world::is_voxel_identifier(m.name)) {
                return r.fail(e, "'name' must be written with a-z, 0-9 and _");
            }
            if (!read_params(r, *b, &m.params)) {
                return false;
            }
            if (const toml::node* v = b->get("values")) {
                const toml::table* vt = v->as_table();
                if (!vt) {
                    return r.fail(*v, "'values' must be { property = [values] }");
                }
                for (const auto& [key, node] : *vt) {
                    Property p;
                    p.name = key.str();
                    if (!r.values(node, &p.values)) {
                        return false;
                    }
                    m.values.push_back(std::move(p));
                }
            }
            m.own_tags = b->contains("tags");
            r.strings(*b, "tags", &m.tags);
            if (const toml::node* rules = b->get("rule")) {
                m.own_rules = true;
                if (!read_rules(r, *rules, &m.rules)) {
                    return false;
                }
            }
            f.members.push_back(std::move(m));
        }
    }
    if (!r.ok()) {
        return false;
    }
    *out = std::move(f);
    return true;
}

std::string family_to_toml(const Family& source) {
    // Keys are written in the order they are read back: equal families give equal files.
    Family f = source;
    const auto by_name = [](const auto& a, const auto& b) { return a.name < b.name; };
    std::sort(f.params.begin(), f.params.end(), by_name);
    std::sort(f.material.begin(), f.material.end(),
              [](const SlotMaterial& a, const SlotMaterial& b) { return a.slot < b.slot; });
    for (Member& m : f.members) {
        std::sort(m.params.begin(), m.params.end(), by_name);
        std::sort(m.values.begin(), m.values.end(), by_name);
    }
    std::string out =
        std::format("# Block family (docs/architecture/11-voxel-editor.md)\nformat = {}\nname = {}\n",
                    kFamilyFormatVersion, quoted(f.name));
    if (!f.params.empty()) {
        out += std::format("params = {}\n", params_toml(f.params));
    }
    for (const SlotMaterial& m : f.material) {
        out += std::format("\n[material.{}]\n", world::is_voxel_identifier(m.slot) ? m.slot : quoted(m.slot));
        if (!m.model.empty()) {
            out += std::format("model = {}\n", quoted(m.model));
        } else {
            out += std::format("pattern = {}\ncolor = {}\n", quoted(m.pattern), quoted(m.color));
            if (!m.color2.empty()) {
                out += std::format("color2 = {}\n", quoted(m.color2));
            }
        }
    }
    for (const Member& m : f.members) {
        out += std::format("\n[[block]]\nshape = {}\n", quoted(m.shape));
        if (!m.name.empty()) {
            out += std::format("name = {}\n", quoted(m.name));
        }
        if (!m.params.empty()) {
            out += std::format("params = {}\n", params_toml(m.params));
        }
        if (!m.values.empty()) {
            std::string v;
            for (const Property& p : m.values) {
                v += (v.empty() ? "" : ", ") + p.name + " = " + values_toml(p.values);
            }
            out += std::format("values = {{ {} }}\n", v);
        }
        if (m.own_tags) {
            out += std::format("tags = {}\n", strings_toml(m.tags));
        }
        if (m.own_rules && m.rules.empty()) {
            out += "rule = []\n";
        }
        for (const Rule& r : m.own_rules ? m.rules : std::vector<Rule>{}) {
            out += std::format("[[block.rule]]\ntype = {}\n", quoted(rule_name(r.kind)));
            if (!r.tags.empty()) {
                out += std::format("tags = {}\n", strings_toml(r.tags));
            }
            if (r.full_face) {
                out += "full_face = true\n";
            }
            for (const auto& [key, v] : {std::pair{"property", &r.property}, std::pair{"facing", &r.facing},
                                         std::pair{"half", &r.half}, std::pair{"axis", &r.axis}}) {
                if (!v->empty()) {
                    out += std::format("{} = {}\n", key, quoted(*v));
                }
            }
        }
    }
    return out;
}

bool build_family(const Family& f, std::span<const Shape> shapes, BlockSet* out, std::string* error) {
    BlockSet set;
    PaletteBuilder palette(&set.palette);
    std::map<std::string, std::vector<u16>, std::less<>> cubes;
    for (const SlotMaterial& m : f.material) {
        if (!build_cube(f, m, palette, &cubes[m.slot], error)) {
            *error = std::format("family '{}': {}", f.name, *error);
            return false;
        }
    }
    if (!cubes.contains("main")) {
        *error = std::format("family '{}' has no material for the slot 'main'", f.name);
        return false;
    }
    for (const Member& m : f.members) {
        const auto fail = [&](const std::string& what) {
            *error = std::format("block '{}': {}", member_name(f, m), what);
            return false;
        };
        const auto src =
            std::find_if(shapes.begin(), shapes.end(), [&](const Shape& s) { return s.name == m.shape; });
        if (src == shapes.end()) {
            return fail(std::format("unknown shape '{}' (see shape.list)", m.shape));
        }
        auto t = std::make_unique<BlockType>();
        t->name = member_name(f, m);
        if (set.find(t->name)) {
            return fail("the family has two blocks of this name");
        }
        t->shape = *src;
        Shape& s = t->shape;
        const auto find_param = [&](std::string_view name) {
            return std::find_if(s.params.begin(), s.params.end(),
                                [&](const Param& p) { return p.name == name; });
        };
        for (const Param& p : f.params) { // of the whole family: only shapes that have them
            if (const auto it = find_param(p.name); it != s.params.end()) {
                it->value = p.value;
            }
        }
        for (const Param& p : m.params) {
            const auto it = find_param(p.name);
            if (it == s.params.end()) {
                return fail(std::format("shape '{}' has no parameter '{}'", s.name, p.name));
            }
            it->value = p.value;
        }
        for (const Property& limit : m.values) {
            const i32 i = find_property(s.properties, limit.name);
            if (i < 0 || limit.values.empty()) {
                return fail(std::format("shape '{}' has no property '{}'", s.name, limit.name));
            }
            Property& p = s.properties[static_cast<usize>(i)];
            const std::string def = p.values[p.default_index];
            for (const std::string& v : limit.values) {
                if (std::find(p.values.begin(), p.values.end(), v) == p.values.end()) {
                    return fail(std::format("property '{}' has no value '{}'", p.name, v));
                }
            }
            if (p.name == s.tall) {
                return fail(std::format("'{}' must keep both values", p.name));
            }
            std::erase_if(p.values, [&](const std::string& v) {
                return std::find(limit.values.begin(), limit.values.end(), v) == limit.values.end();
            });
            const auto d = std::find(p.values.begin(), p.values.end(), def);
            p.default_index = d == p.values.end() ? 0 : static_cast<u32>(d - p.values.begin());
        }
        if (m.own_tags) {
            s.tags = m.tags;
        }
        if (m.own_rules) {
            s.rules = m.rules;
        }
        if (find_property(s.properties, s.interact) >= 0 &&
            s.properties[static_cast<usize>(find_property(s.properties, s.interact))].values.size() < 2) {
            s.interact.clear();
        }
        std::vector<const std::vector<u16>*> element_cubes;
        for (const Element& e : s.elements) {
            auto it = cubes.find(e.slot);
            if (it == cubes.end()) {
                const std::string warning =
                    std::format("{}: no material for the slot '{}', 'main' is used", t->name, e.slot);
                if (std::find(set.warnings.begin(), set.warnings.end(), warning) == set.warnings.end()) {
                    set.warnings.push_back(warning);
                }
                it = cubes.find("main");
            }
            element_cubes.push_back(&it->second);
        }
        const u32 n = state_count(s.properties);
        t->states.resize(n);
        for (u32 state = 0; state < n; ++state) {
            Orientation turn;
            StateGeometry& g = t->states[state];
            if (!state_boxes(s, s.params, state, &g.boxes, &turn, error)) {
                return fail(*error);
            }
            raster(s, g, turn, element_cubes, &g.voxels);
            measure(&g);
        }
        bind_rules(t.get());
        set.types.push_back(std::move(t));
    }
    *out = std::move(set);
    return true;
}

namespace {

using States = std::vector<u32>;

// Splits a set of states into products of property values: the shortest `when` conditions.
void factor(const BlockType& t, const States& states, std::vector<std::vector<Condition>>* out) {
    const std::span<const Property> props = t.props();
    std::vector<std::vector<u32>> seen(props.size());
    u64 product = 1;
    for (u32 p = 0; p < props.size(); ++p) {
        for (u32 v = 0; v < props[p].values.size(); ++v) {
            if (std::any_of(states.begin(), states.end(),
                            [&](u32 s) { return state_value(props, s, p) == v; })) {
                seen[p].push_back(v);
            }
        }
        product *= seen[p].size();
    }
    if (product == states.size()) {
        std::vector<Condition> when;
        for (u32 p = 0; p < props.size(); ++p) {
            if (seen[p].size() < props[p].values.size()) {
                Condition c;
                c.property = props[p].name;
                for (const u32 v : seen[p]) {
                    c.values.push_back(props[p].values[v]);
                }
                when.push_back(std::move(c));
            }
        }
        out->push_back(std::move(when));
        return;
    }
    // Split by the property that gives the fewest groups; values with the same rest go together.
    std::map<States, States> best; // the rest of the state -> states
    for (u32 p = 0; p < props.size(); ++p) {
        if (seen[p].size() < 2) {
            continue;
        }
        std::map<States, States> groups;
        for (const u32 v : seen[p]) {
            States rest, members;
            for (const u32 s : states) {
                if (state_value(props, s, p) == v) {
                    rest.push_back(with_value(props, s, p, 0));
                    members.push_back(s);
                }
            }
            States& g = groups[rest];
            g.insert(g.end(), members.begin(), members.end());
        }
        if (groups.size() > 1 && (best.empty() || groups.size() < best.size())) {
            best = std::move(groups);
        }
    }
    for (auto& [rest, members] : best) {
        std::sort(members.begin(), members.end());
        factor(t, members, out);
    }
}

} // namespace

std::vector<BakedElement> bake_elements(const BlockType& t) {
    std::vector<std::pair<Box, States>> boxes; // of the same element in the same place
    for (u32 s = 0; s < t.count(); ++s) {
        for (const Box& b : t.states[s].boxes) {
            auto it = std::find_if(boxes.begin(), boxes.end(), [&](const auto& x) { return x.first == b; });
            if (it == boxes.end()) {
                boxes.push_back({b, {}});
                it = boxes.end() - 1;
            }
            if (it->second.empty() || it->second.back() != s) {
                it->second.push_back(s);
            }
        }
    }
    std::stable_sort(boxes.begin(), boxes.end(),
                     [](const auto& a, const auto& b) { return a.first.element < b.first.element; });
    std::vector<BakedElement> out;
    for (const auto& [box, states] : boxes) {
        std::vector<std::vector<Condition>> whens;
        factor(t, states, &whens);
        for (std::vector<Condition>& when : whens) {
            const Element& e = t.shape.elements[box.element];
            out.push_back({e.name, e.slot, box.from, box.to, std::move(when)});
        }
    }
    return out;
}

std::vector<BakedFile> bake_family(const Family& f, const BlockSet& set) {
    std::vector<BakedFile> files;
    const std::string header =
        std::format("{} from the block family '{}': do not edit\n", kBakedHeader, f.name);
    BakedFile types{"voxels/" + f.name + ".toml", header};
    // Pictures of the materials: a side of the cube the shapes are cut from, and its top if it differs.
    struct SlotPictures {
        std::string side, end;
    };
    std::map<std::string, std::string> pictures; // name -> PNG
    std::map<std::string, SlotPictures> by_slot;
    const auto picture = [&](const std::string& wanted) -> const SlotPictures& {
        const bool own = std::any_of(f.material.begin(), f.material.end(),
                                     [&](const SlotMaterial& m) { return m.slot == wanted; });
        const std::string slot = own ? wanted : "main";
        const auto [it, inserted] = by_slot.try_emplace(slot);
        if (inserted) {
            std::vector<u16> cube;
            std::vector<model::PaletteEntry> colors;
            PaletteBuilder builder(&colors);
            std::string error;
            const auto m = std::find_if(f.material.begin(), f.material.end(),
                                        [&](const SlotMaterial& x) { return x.slot == slot; });
            if (m == f.material.end() || !build_cube(f, *m, builder, &cube, &error)) {
                cube.assign(kCellVoxels, 0); // build_family has already refused such a family
            }
            const auto draw = [&](bool top) {
                model::Image img;
                img.width = img.height = kCell;
                for (i32 y = 0; y < kCell; ++y) {
                    for (i32 x = 0; x < kCell; ++x) {
                        const u16 v = cube[cell_index(top ? IVec3{x, 15, y} : IVec3{x, 15 - y, 15})];
                        const model::PaletteEntry c = v == 0 ? model::PaletteEntry{} : colors[v];
                        img.pixels.push_back(
                            v == 0 ? 0u : u32{c.r} | u32{c.g} << 8 | u32{c.b} << 16 | u32{c.a} << 24);
                    }
                }
                return model::encode_png(img);
            };
            const std::string side = draw(false), end = draw(true);
            it->second.side = it->second.end = f.name + "_" + slot;
            pictures[it->second.side] = side;
            if (end != side) {
                it->second.end += "_end";
                pictures[it->second.end] = end;
            }
        }
        return it->second;
    };
    for (const auto& t : set.types) {
        bool cube = true, opaque = true;
        for (const StateGeometry& g : t->states) {
            cube = cube && std::find(g.voxels.begin(), g.voxels.end(), u16{0}) == g.voxels.end();
            for (const u16 v : g.voxels) {
                opaque = opaque && (v == 0 || set.palette[v].a == 255);
            }
        }
        types.text += std::format("\n[{}]\nopaque = {}\nfull_cube = {}\n", t->name, cube && opaque, cube);
        const Shape& sh = t->shape;
        const std::string cube_slot = sh.elements.empty() ? "main" : sh.elements[0].slot;
        if (cube) { // a plain cube: its pictures belong to the type, it needs no model
            const SlotPictures& p = picture(cube_slot);
            types.text += p.end == p.side ? std::format("textures = {}\n", quoted(p.side))
                                          : std::format("textures = {{ side = {}, up = {}, down = {} }}\n",
                                                        quoted(p.side), quoted(p.end), quoted(p.end));
            if (!sh.axis.empty() && sh.material_rotates) {
                types.text += std::format("texture_axis = {}\n", quoted(sh.axis));
            }
        }
        if (sh.climbable) {
            types.text += "climbable = true\n";
        }
        if (!sh.tags.empty()) {
            types.text += std::format("tags = {}\n", strings_toml(sh.tags));
            std::vector<std::string> sides;
            for (u32 d = 0; d < 4; ++d) {
                if ((sh.tag_sides >> d & 1) != 0) {
                    sides.emplace_back(kDirName[d]);
                }
            }
            if (sides.size() != 4) {
                types.text += std::format("tag_sides = {}\n", strings_toml(sides));
            }
        }
        if (!sh.tall.empty()) {
            types.text += std::format("tall = {}\n", quoted(sh.tall));
        }
        if (!sh.interact.empty()) {
            types.text += std::format("interact = {}\n", quoted(sh.interact));
        }
        if (!sh.rules.empty()) {
            types.text += std::format(
                "rules = {}\n", list_toml(sh.rules, [](const Rule& r) {
                    std::string s = std::format("{{ type = {}", quoted(rule_name(r.kind)));
                    if (!r.tags.empty()) {
                        s += std::format(", tags = {}", strings_toml(r.tags));
                    }
                    s += r.full_face ? ", full_face = true" : "";
                    const std::pair<const char*, const std::string*> texts[] = {{"property", &r.property},
                                                                                {"facing", &r.facing},
                                                                                {"half", &r.half},
                                                                                {"axis", &r.axis}};
                    for (const auto& [key, text] : texts) {
                        if (!text->empty()) {
                            s += std::format(", {} = {}", key, quoted(*text));
                        }
                    }
                    return s + " }";
                }));
        }
        if (!t->props().empty()) {
            std::string props, defaults;
            for (const Property& p : t->props()) {
                const char* sep = props.empty() ? "" : ", ";
                props += std::format("{}{} = {}", sep, p.name, values_toml(p.values));
                defaults += std::format("{}{} = {}", sep, p.name, value_toml(p.values[p.default_index]));
            }
            types.text += std::format("properties = {{ {} }}\ndefault = {{ {} }}\n", props, defaults);
        }
        if (cube) {
            continue;
        }
        BakedFile m{"models/" + t->name + ".toml", header};
        m.text += "texture_size = [16, 16]\n";
        if (t->shape.material_rotates) {
            m.text += "material_rotates = true\n";
        }
        if (t->shape.collision_height > 0) {
            m.text += std::format("collision_height = {}\n", t->shape.collision_height);
        }
        const std::vector<BakedElement> elements = bake_elements(*t);
        std::map<std::string, SlotPictures> used;
        for (const BakedElement& e : elements) {
            used.emplace(e.slot, picture(e.slot));
        }
        m.text += "\n[textures]\n";
        for (const auto& [slot, p] : used) {
            m.text += std::format("{} = {}\n", slot, quoted("../textures/" + p.side + ".png"));
            if (p.end != p.side) {
                m.text += std::format("{}_end = {}\n", slot, quoted("../textures/" + p.end + ".png"));
            }
        }
        for (const BakedElement& e : elements) {
            const SlotPictures& p = used.at(e.slot);
            const std::string end = quoted("#" + e.slot + "_end");
            m.text += std::format(
                "\n[[element]]\nname = {}\nfrom = [{}, {}, {}]\nto = [{}, {}, {}]\n"
                "faces = {{ all = {{ texture = {} }}{} }}\n",
                quoted(e.name), e.from.x, e.from.y, e.from.z, e.to.x, e.to.y, e.to.z, quoted("#" + e.slot),
                p.end == p.side
                    ? ""
                    : std::format(", up = {{ texture = {} }}, down = {{ texture = {} }}", end, end));
            const i32 lo[3] = {e.from.x, e.from.y, e.from.z}, hi[3] = {e.to.x, e.to.y, e.to.z};
            constexpr Dir kFaces[3][2] = {{West, East}, {Down, Up}, {North, South}};
            std::string cull;
            for (u32 a = 0; a < 3; ++a) { // faces at the side of the block hide behind an opaque neighbour
                for (u32 side = 0; side < 2; ++side) {
                    if (side == 0 ? lo[a] == 0 : hi[a] == kCell) {
                        cull +=
                            std::format("{}{} = true", cull.empty() ? "" : ", ", kDirName[kFaces[a][side]]);
                    }
                }
            }
            if (!cull.empty()) {
                m.text += std::format("cull = {{ {} }}\n", cull);
            }
            if (!e.when.empty()) {
                std::string when;
                for (const Condition& c : e.when) {
                    when +=
                        std::format("{}{} = {}", when.empty() ? "" : ", ", c.property,
                                    c.values.size() == 1 ? value_toml(c.values[0]) : values_toml(c.values));
                }
                m.text += std::format("when = {{ {} }}\n", when);
            }
        }
        files.push_back(std::move(m));
    }
    files.insert(files.begin(), std::move(types));
    for (auto& [name, png] : pictures) {
        files.push_back({"textures/" + name + ".png", std::move(png)});
    }
    return files;
}

} // namespace vf::blocks

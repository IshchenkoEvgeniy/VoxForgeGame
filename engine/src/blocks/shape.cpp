#include "blocks/shape.h"

#include "blocks/toml_read.h"
#include "core/json.h"
#include "model/file.h"
#include "model/ops.h"
#include "model/recipe.h"
#include "platform/platform.h"
#include "world/voxel_registry.h"

#include <algorithm>
#include <map>

namespace vf::blocks {
namespace {

constexpr usize kMaxShapeFile = 1u << 20;
constexpr i32 kTall = 2 * kCell;

using Vars = std::map<std::string, f64, std::less<>>;

bool read_coord(TomlReader& r, const toml::node& n, Coord* out) {
    if (const auto v = n.value_exact<i64>()) {
        if (*v < -1024 || *v > 1024) {
            return r.fail(n, "a coordinate must be -1024..1024");
        }
        out->value = static_cast<i32>(*v);
        return true;
    }
    const auto s = n.value_exact<std::string>();
    if (!s || s->size() < 2 || (*s)[0] != '=') {
        return r.fail(n, "expected an integer or \"=expression\"");
    }
    out->expr = s->substr(1);
    return true;
}

bool eval(const Coord& c, const Vars& vars, i32* out, std::string* error) {
    if (c.expr.empty()) {
        *out = c.value;
        return true;
    }
    f64 v = 0;
    if (!model::recipe_eval(c.expr, vars, &v, error)) {
        return false;
    }
    if (v != static_cast<f64>(static_cast<i32>(std::clamp(v, -1024.0, 1024.0)))) {
        *error = std::format("\"={}\" gives {}: coordinates are whole voxels (1/16 of a block)", c.expr, v);
        return false;
    }
    *out = static_cast<i32>(v);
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

bool read_element(TomlReader& r, const toml::table& t, Element* e) {
    r.keys(t, {"name", "slot", "from", "to", "repeat", "when", "each_side"});
    e->line = t.source().begin.line;
    r.str(t, "name", &e->name);
    r.str(t, "slot", &e->slot);
    r.boolean(t, "each_side", &e->each_side);
    for (const auto& [key, dst] : {std::pair{"from", e->from}, std::pair{"to", e->to}}) {
        const toml::node* n = t.get(key);
        const toml::array* a = n ? n->as_array() : nullptr;
        if (!a || a->size() != 3) {
            return r.fail(n ? *n : static_cast<const toml::node&>(t),
                          std::format("an element needs '{}' = [x, y, z] in voxels", key));
        }
        for (usize i = 0; i < 3; ++i) {
            if (!read_coord(r, *a->get(i), &dst[i])) {
                return false;
            }
        }
    }
    if (const toml::node* n = t.get("repeat"); n && !read_coord(r, *n, &e->repeat)) {
        return false;
    }
    if (const toml::node* n = t.get("when"); n && !read_when(r, *n, &e->when)) {
        return false;
    }
    return r.ok();
}

// Greedy boxes of one slot of a drawn part: grown along X, then Z, then Y.
void mask_to_boxes(std::vector<u16>& vox, const IBox& box, u16 value, std::vector<IBox>* out) {
    const auto at = [&](i32 x, i32 y, i32 z) -> u16& { return vox[model::region_index(box, {x, y, z})]; };
    for (i32 y = box.min.y; y <= box.max.y; ++y) {
        for (i32 z = box.min.z; z <= box.max.z; ++z) {
            for (i32 x = box.min.x; x <= box.max.x; ++x) {
                if (at(x, y, z) != value) {
                    continue;
                }
                IBox b = IBox::point({x, y, z});
                const auto full = [&](const IBox& c) {
                    for (i32 cy = c.min.y; cy <= c.max.y; ++cy) {
                        for (i32 cz = c.min.z; cz <= c.max.z; ++cz) {
                            for (i32 cx = c.min.x; cx <= c.max.x; ++cx) {
                                if (at(cx, cy, cz) != value) {
                                    return false;
                                }
                            }
                        }
                    }
                    return true;
                };
                while (b.max.x < box.max.x && at(b.max.x + 1, y, z) == value) {
                    ++b.max.x;
                }
                while (b.max.z < box.max.z && full({{x, y, b.max.z + 1}, {b.max.x, y, b.max.z + 1}})) {
                    ++b.max.z;
                }
                while (b.max.y < box.max.y && full({{x, b.max.y + 1, z}, {b.max.x, b.max.y + 1, b.max.z}})) {
                    ++b.max.y;
                }
                for (i32 cy = b.min.y; cy <= b.max.y; ++cy) {
                    for (i32 cz = b.min.z; cz <= b.max.z; ++cz) {
                        for (i32 cx = b.min.x; cx <= b.max.x; ++cx) {
                            at(cx, cy, cz) = 0;
                        }
                    }
                }
                out->push_back(b);
            }
        }
    }
}

// [part.<name>] tables give the parts of a drawn model their conditions.
bool read_drawn(TomlReader& r, const toml::table& root, std::string_view path, Shape* s) {
    const toml::node& node = *root.get("model");
    std::string file;
    r.str(root, "model", &file);
    if (!r.ok()) {
        return false;
    }
    const std::string dir = platform::path_parent(path);
    model::Model m;
    u32 active = 0;
    std::string error;
    if (!model::load_model(dir.empty() ? file : dir + "/" + file, &m, &active, &error)) {
        return r.fail(node, error);
    }
    const toml::table* parts = root["part"].as_table();
    const IBox cell{{0, 0, 0}, {kCell - 1, (s->tall.empty() ? kCell : kTall) - 1, kCell - 1}};
    for (const model::Part& part : m.parts) {
        if (part.shown().count() == 0) {
            continue;
        }
        Element proto;
        proto.name = part.name;
        if (const toml::node* pn = parts ? parts->get(part.name) : nullptr) {
            const toml::table* t = pn->as_table();
            if (!t) {
                return r.fail(*pn, "expected a table: [part.<name>]");
            }
            r.keys(*t, {"when", "each_side"});
            r.boolean(*t, "each_side", &proto.each_side);
            if (const toml::node* w = t->get("when"); w && !read_when(r, *w, &proto.when)) {
                return false;
            }
        }
        const IBox bounds = part.shown().bounds();
        const IBox at{bounds.min + part.offset, bounds.max + part.offset};
        if (!(at.intersect(cell) == at)) {
            return r.fail(
                node, std::format("part '{}' of {} leaves the block: draw it inside 0..{} x 0..{} x 0..{}",
                                  part.name, file, cell.max.x, cell.max.y, cell.max.z));
        }
        std::vector<u16> vox;
        model::read_region(m, &part, at, &vox);
        std::vector<u16> colors(vox);
        std::sort(colors.begin(), colors.end());
        colors.erase(std::unique(colors.begin(), colors.end()), colors.end());
        for (const u16 c : colors) {
            if (c == 0) {
                continue;
            }
            std::vector<IBox> boxes;
            mask_to_boxes(vox, at, c, &boxes);
            for (const IBox& b : boxes) {
                Element e = proto;
                e.slot = c < m.palette.size() && !m.palette[c].name.empty() ? m.palette[c].name : "main";
                const i32 lo[3] = {b.min.x, b.min.y, b.min.z}, hi[3] = {b.max.x, b.max.y, b.max.z};
                for (i32 i = 0; i < 3; ++i) {
                    e.from[i].value = lo[i];
                    e.to[i].value = hi[i] + 1;
                }
                s->elements.push_back(std::move(e));
            }
        }
    }
    if (parts) {
        for (const auto& [key, n] : *parts) {
            if (!m.find_part(key.str())) {
                return r.fail(n, std::format("{} has no part '{}'", file, key.str()));
            }
        }
    }
    return true;
}

const Property* property(const Shape& s, std::string_view name) {
    const i32 i = find_property(s.properties, name);
    return i < 0 ? nullptr : &s.properties[static_cast<usize>(i)];
}

bool has_value(const Property& p, std::string_view v) {
    return std::find(p.values.begin(), p.values.end(), v) != p.values.end();
}

} // namespace

bool check_shape(TomlReader& r, const toml::table& root, const Shape& s) {
    const auto subset = [](const Property& p, std::initializer_list<std::string_view> allowed) {
        return std::all_of(p.values.begin(), p.values.end(), [&](const std::string& v) {
            return std::find(allowed.begin(), allowed.end(), v) != allowed.end();
        });
    };
    if (!s.rotate.empty()) {
        const Property* p = property(s, s.rotate);
        if (!p || !subset(*p, {"north", "east", "south", "west"})) {
            return r.fail(
                root, std::format("'rotate' names a property with values north, east, south, west, not '{}'",
                                  s.rotate));
        }
    }
    if (!s.axis.empty()) {
        const Property* p = property(s, s.axis);
        if (!p || !subset(*p, {"x", "y", "z"})) {
            return r.fail(root, std::format("'axis' names a property with values x, y, z, not '{}'", s.axis));
        }
    }
    if (!s.flip.empty()) {
        const Property* p = property(s, s.flip);
        if (!p || !has_value(*p, s.flip_value)) {
            return r.fail(root, std::format("'flip': there is no {}={}", s.flip, s.flip_value));
        }
    }
    if (!s.tall.empty()) {
        const Property* p = property(s, s.tall);
        if (!p || p->values.size() != 2 || !s.flip.empty() || !s.axis.empty()) {
            return r.fail(
                root, "'tall' names a property of two values, lower and upper (without 'flip' and 'axis')");
        }
    }
    if (!s.interact.empty()) {
        const Property* p = property(s, s.interact);
        if (!p || p->values.size() != 2) {
            return r.fail(root,
                          std::format("'interact' names a property of two values, not '{}'", s.interact));
        }
    }
    for (const Element& e : s.elements) {
        for (const Condition& c : e.when) {
            const Property* p = property(s, c.property);
            if (!p) {
                return r.fail(root, std::format("element '{}': 'when' names an unknown property '{}'", e.name,
                                                c.property));
            }
            for (const std::string& v : c.values) {
                if (!has_value(*p, v)) {
                    return r.fail(root, std::format("element '{}': property '{}' has no value '{}'", e.name,
                                                    c.property, v));
                }
            }
        }
    }
    for (const Rule& rule : s.rules) {
        const bool names = rule.kind == Rule::Kind::InLine || rule.kind == Rule::Kind::Pair;
        if (names && !property(s, rule.property)) {
            return r.fail(root,
                          std::format("rule {}: unknown property '{}'", rule_name(rule.kind), rule.property));
        }
        if (rule.kind == Rule::Kind::ConnectSides) {
            for (u32 d = 0; d < 4; ++d) {
                if (!property(s, kDirName[d])) {
                    return r.fail(root, "rule connect_sides needs the properties north, east, south, west");
                }
            }
        }
        if (rule.kind == Rule::Kind::StairCorner &&
            (!property(s, "facing") || !property(s, "half") || !property(s, "shape"))) {
            return r.fail(root, "rule stair_corner needs the properties facing, half, shape");
        }
    }
    return true;
}

namespace {} // namespace

const char* rule_name(Rule::Kind k) {
    constexpr const char* kNames[] = {"connect_sides", "stair_corner", "in_line", "pair", "orient"};
    return kNames[static_cast<usize>(k)];
}

std::string rules_json(std::span<const Rule> rules) {
    JsonWriter out;
    out.begin_array();
    for (const Rule& r : rules) {
        out.begin_object();
        out.key("type");
        out.string(rule_name(r.kind));
        if (r.kind == Rule::Kind::ConnectSides || r.kind == Rule::Kind::InLine) {
            out.key("tags");
            out.begin_array();
            for (const std::string& tag : r.tags) {
                out.string(tag);
            }
            out.end_array();
        }
        if (r.kind == Rule::Kind::ConnectSides) {
            out.key("full_face");
            out.boolean(r.full_face);
        }
        for (const auto& [key, v] : {std::pair{"property", &r.property}, std::pair{"facing", &r.facing},
                                     std::pair{"half", &r.half}, std::pair{"axis", &r.axis}}) {
            if (!v->empty()) {
                out.key(key);
                out.string(*v);
            }
        }
        out.end_object();
    }
    out.end_array();
    return out.take();
}

bool read_rules(TomlReader& r, const toml::node& node, std::vector<Rule>* out) {
    const toml::array* list = node.as_array();
    if (!list) {
        return r.fail(node, "rules are written as [[rule]] tables");
    }
    out->clear();
    for (const toml::node& n : *list) {
        const toml::table* t = n.as_table();
        if (!t) {
            return r.fail(n, "a rule must be a table");
        }
        r.keys(*t, {"type", "tags", "full_face", "property", "facing", "half", "axis"});
        Rule rule;
        std::string type;
        r.str(*t, "type", &type);
        bool known = false;
        for (u32 k = 0; k <= static_cast<u32>(Rule::Kind::Orient); ++k) {
            if (type == rule_name(static_cast<Rule::Kind>(k))) {
                rule.kind = static_cast<Rule::Kind>(k);
                known = true;
            }
        }
        if (!known) {
            return r.fail(
                n,
                std::format("unknown rule '{}' (connect_sides, stair_corner, in_line, pair, orient)", type));
        }
        r.strings(*t, "tags", &rule.tags);
        r.boolean(*t, "full_face", &rule.full_face);
        r.str(*t, "property", &rule.property);
        r.str(*t, "facing", &rule.facing);
        r.str(*t, "half", &rule.half);
        r.str(*t, "axis", &rule.axis);
        if (!rule.facing.empty() && rule.facing != "look" && rule.facing != "look_opposite" &&
            rule.facing != "face") {
            return r.fail(n, "'facing' must be look, look_opposite or face");
        }
        if ((!rule.half.empty() && rule.half != "hit") || (!rule.axis.empty() && rule.axis != "face")) {
            return r.fail(n, "'half' can only be \"hit\", 'axis' only \"face\"");
        }
        if (!r.ok()) {
            return false;
        }
        out->push_back(std::move(rule));
    }
    return true;
}

bool parse_shape(std::string_view text, std::string_view path, Shape* out, std::string* error) {
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        *error = std::format("{}:{}: TOML syntax error: {}", path, parsed.error().source().begin.line,
                             parsed.error().description());
        return false;
    }
    const toml::table& t = parsed.table();
    TomlReader r(path, error);
    r.keys(t, {"format",
               "name",
               "description",
               "params",
               "properties",
               "default",
               "rotate",
               "axis",
               "flip",
               "tall",
               "interact",
               "material_rotates",
               "collision_height",
               "climbable",
               "tags",
               "tag_sides",
               "rule",
               "element",
               "model",
               "part"});
    Shape s;
    i32 format = 0;
    r.integer(t, "format", 1, static_cast<i32>(kShapeFormatVersion), &format);
    if (r.ok() && format == 0) {
        return r.fail(t, "missing 'format = 1'");
    }
    r.str(t, "name", &s.name);
    r.str(t, "description", &s.description);
    r.str(t, "rotate", &s.rotate);
    r.str(t, "axis", &s.axis);
    r.str(t, "tall", &s.tall);
    r.str(t, "interact", &s.interact);
    r.boolean(t, "material_rotates", &s.material_rotates);
    r.integer(t, "collision_height", 0, kTall, &s.collision_height);
    r.boolean(t, "climbable", &s.climbable);
    r.strings(t, "tags", &s.tags);
    if (r.ok() && !world::is_voxel_identifier(s.name)) {
        return r.fail(t, "'name' must be written with a-z, 0-9 and _");
    }
    if (t.contains("tag_sides")) {
        std::vector<std::string> sides;
        r.strings(t, "tag_sides", &sides);
        s.tag_sides = 0;
        for (const std::string& side : sides) {
            const auto d = std::find(std::begin(kDirName), std::end(kDirName), side);
            if (d == std::end(kDirName)) {
                return r.fail(*t.get("tag_sides"), std::format("unknown side '{}'", side));
            }
            s.tag_sides |= static_cast<u8>(1u << (d - std::begin(kDirName)));
        }
    }
    if (const toml::node* n = t.get("flip")) {
        const toml::table* f = n->as_table();
        if (!f || f->size() != 1) {
            return r.fail(*n, "'flip' must be { property = value }, like { half = \"top\" }");
        }
        s.flip = f->begin()->first.str();
        if (!r.value_text(f->begin()->second, &s.flip_value)) {
            return false;
        }
    }
    if (const toml::node* n = t.get("params")) {
        const toml::table* p = n->as_table();
        if (!p) {
            return r.fail(*n, "'params' must be a table of integers");
        }
        for (const auto& [key, node] : *p) {
            Param param;
            param.name = key.str();
            r.integer(*p, key.str(), -1024, 1024, &param.value);
            s.params.push_back(std::move(param));
        }
    }
    if (const toml::node* n = t.get("properties")) {
        const toml::table* p = n->as_table();
        if (!p) {
            return r.fail(*n, "'properties' must be { name = [values] }");
        }
        for (const auto& [key, node] : *p) { // toml++ keeps keys sorted
            Property prop;
            prop.name = key.str();
            if (!r.values(node, &prop.values)) {
                return false;
            }
            std::vector<std::string> sorted = prop.values;
            std::sort(sorted.begin(), sorted.end());
            const bool names = world::is_voxel_identifier(prop.name) &&
                               std::all_of(sorted.begin(), sorted.end(), world::is_voxel_identifier);
            if (!names || std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end()) {
                return r.fail(node, std::format("property '{}': values must be different names (a-z, 0-9, _)",
                                                prop.name));
            }
            s.properties.push_back(std::move(prop));
        }
    }
    if (const toml::node* n = t.get("default")) {
        const toml::table* d = n->as_table();
        if (!d) {
            return r.fail(*n, "'default' must be { property = value }");
        }
        for (const auto& [key, node] : *d) {
            std::string v;
            const i32 i = find_property(s.properties, key.str());
            if (!r.value_text(node, &v)) {
                return false;
            }
            if (i < 0 || !has_value(s.properties[static_cast<usize>(i)], v)) {
                return r.fail(node, std::format("'default': there is no {}={}", key.str(), v));
            }
            Property& p = s.properties[static_cast<usize>(i)];
            p.default_index =
                static_cast<u32>(std::find(p.values.begin(), p.values.end(), v) - p.values.begin());
        }
    }
    if (const toml::node* n = t.get("rule"); n && !read_rules(r, *n, &s.rules)) {
        return false;
    }
    if (const toml::node* n = t.get("element")) {
        const toml::array* a = n->as_array();
        if (!a) {
            return r.fail(*n, "elements are written as [[element]] tables");
        }
        for (const toml::node& e : *a) {
            const toml::table* et = e.as_table();
            s.elements.emplace_back();
            if (!et) {
                return r.fail(e, "elements are written as [[element]] tables");
            }
            if (!read_element(r, *et, &s.elements.back())) {
                return false;
            }
        }
    }
    if (t.contains("model") && r.ok() && !read_drawn(r, t, path, &s)) {
        return false;
    }
    if (!r.ok() || !check_shape(r, t, s)) {
        return false;
    }
    if (s.elements.empty() || s.elements.size() > kMaxShapeElements) {
        return r.fail(
            t, std::format("a shape needs 1..{} elements, not {}", kMaxShapeElements, s.elements.size()));
    }
    if (state_count(s.properties) > kMaxBlockStates) {
        return r.fail(t, std::format("more than {} states", kMaxBlockStates));
    }
    // Every state must evaluate: errors show up when the file is loaded, not when a block is placed.
    std::vector<Box> boxes;
    Orientation turn;
    for (u32 state = 0; state < state_count(s.properties); ++state) {
        if (!state_boxes(s, s.params, state, &boxes, &turn, error)) {
            *error = std::format("{}: {}", path, *error);
            return false;
        }
    }
    *out = std::move(s);
    return true;
}

bool load_shape(std::string_view path, Shape* out, std::string* error) {
    std::string text;
    if (!platform::file_read_all(path, &text, kMaxShapeFile, error)) {
        *error = std::format("{}: {}", path, *error);
        return false;
    }
    if (!parse_shape(text, path, out, error)) {
        return false;
    }
    out->path = path;
    return true;
}

IVec3 Orientation::apply(IVec3 p) const {
    if (upper) {
        p.y -= kCell;
    }
    if (flip) {
        p.y = kCell - 1 - p.y;
    }
    if (axis == 0) {
        p = {p.y, kCell - 1 - p.x, p.z};
    } else if (axis == 2) {
        p = {p.x, kCell - 1 - p.z, p.y};
    }
    for (u32 i = 0; i < quarters; ++i) {
        p = {kCell - 1 - p.z, p.y, p.x}; // north (-Z) goes east (+X)
    }
    return p;
}

u32 state_count(std::span<const Property> props) {
    u64 n = 1;
    for (const Property& p : props) {
        n = std::min<u64>(n * p.values.size(), u64{1} << 31);
    }
    return static_cast<u32>(n);
}

u32 state_value(std::span<const Property> props, u32 state, u32 prop) {
    for (usize i = props.size(); i-- > prop + 1;) {
        state /= static_cast<u32>(props[i].values.size());
    }
    return state % static_cast<u32>(props[prop].values.size());
}

u32 with_value(std::span<const Property> props, u32 state, u32 prop, u32 value) {
    u32 stride = 1;
    for (usize i = props.size(); i-- > prop + 1;) {
        stride *= static_cast<u32>(props[i].values.size());
    }
    return state + (value - state_value(props, state, prop)) * stride; // modulo 2^32
}

u32 default_state(std::span<const Property> props) {
    u32 s = 0;
    for (const Property& p : props) {
        s = s * static_cast<u32>(p.values.size()) + p.default_index;
    }
    return s;
}

i32 find_property(std::span<const Property> props, std::string_view name) {
    for (usize i = 0; i < props.size(); ++i) {
        if (props[i].name == name) {
            return static_cast<i32>(i);
        }
    }
    return -1;
}

std::string state_text(std::span<const Property> props, u32 state) {
    std::string out;
    for (u32 i = 0; i < props.size(); ++i) {
        out += std::format("{}{}={}", i ? "," : "", props[i].name,
                           props[i].values[state_value(props, state, i)]);
    }
    return out;
}

bool state_boxes(const Shape& s, std::span<const Param> params, u32 state, std::vector<Box>* boxes,
                 Orientation* turn, std::string* error) {
    boxes->clear();
    const std::span<const Property> props = s.properties;
    const auto value = [&](std::string_view name) -> const std::string& {
        const u32 i = static_cast<u32>(find_property(props, name));
        return props[i].values[state_value(props, state, i)];
    };
    const auto dir_of = [](std::string_view v) {
        return static_cast<u8>(std::find(kDirName, kDirName + 4, v) - kDirName);
    };
    *turn = {};
    if (!s.rotate.empty()) {
        turn->quarters = dir_of(value(s.rotate));
    }
    if (!s.axis.empty()) {
        turn->axis = static_cast<u8>(value(s.axis)[0] - 'x');
    }
    turn->flip = !s.flip.empty() && value(s.flip) == s.flip_value;
    turn->upper =
        !s.tall.empty() && state_value(props, state, static_cast<u32>(find_property(props, s.tall))) == 1;

    Vars vars;
    for (const Param& p : params) {
        vars[p.name] = p.value;
    }
    for (u32 i = 0; i < props.size(); ++i) {
        const std::string& v = props[i].values[state_value(props, state, i)];
        if (v == "true" || v == "false") {
            vars[props[i].name] = v == "true" ? 1 : 0;
        } else if (std::all_of(v.begin(), v.end(), [](char c) { return c >= '0' && c <= '9'; }) &&
                   v.size() < 9) {
            vars[props[i].name] = std::stoi(v);
        }
    }
    const i32 limit[3] = {kCell, s.tall.empty() ? kCell : kTall, kCell};
    for (u32 ei = 0; ei < s.elements.size(); ++ei) {
        const Element& e = s.elements[ei];
        const auto fail = [&](const std::string& what) {
            *error = std::format("element '{}'{}: {}", e.name,
                                 props.empty() ? "" : " in state [" + state_text(props, state) + "]", what);
            return false;
        };
        for (u32 side = 0; side < (e.each_side ? 4u : 1u); ++side) {
            const bool shown = std::all_of(e.when.begin(), e.when.end(), [&](const Condition& c) {
                std::string_view name = c.property;
                const u8 d = dir_of(name);
                if (e.each_side && d < 4) {
                    name = kDirName[turned(d, side)];
                }
                return find_property(props, name) >= 0 &&
                       std::find(c.values.begin(), c.values.end(), value(name)) != c.values.end();
            });
            if (!shown) {
                continue;
            }
            std::string why;
            i32 repeat = 0;
            if (!eval(e.repeat, vars, &repeat, &why)) {
                return fail(why);
            }
            if (repeat < 0 || repeat > kTall) {
                return fail(std::format("'repeat' must be 0..{}", kTall));
            }
            for (i32 i = 0; i < repeat; ++i) {
                vars["i"] = i;
                i32 lo[3], hi[3];
                bool empty = false;
                for (i32 a = 0; a < 3; ++a) {
                    if (!eval(e.from[a], vars, &lo[a], &why) || !eval(e.to[a], vars, &hi[a], &why)) {
                        return fail(why);
                    }
                    if (lo[a] < 0 || hi[a] > limit[a] || lo[a] > hi[a]) {
                        return fail(
                            std::format("{} {}..{} is outside 0..{}", "xyz"[a], lo[a], hi[a], limit[a]));
                    }
                    empty = empty || lo[a] == hi[a];
                }
                if (!s.tall.empty()) { // the part of the drawing inside this block
                    const i32 base = turn->upper ? kCell : 0;
                    lo[1] = std::max(lo[1], base);
                    hi[1] = std::min(hi[1], base + kCell);
                    empty = empty || lo[1] >= hi[1];
                }
                if (empty) {
                    continue;
                }
                Orientation o = *turn;
                o.quarters = static_cast<u8>((o.quarters + side) & 3);
                const IVec3 a = o.apply({lo[0], lo[1], lo[2]});
                const IVec3 b = o.apply({hi[0] - 1, hi[1] - 1, hi[2] - 1});
                boxes->push_back({min3(a, b), max3(a, b) + IVec3{1, 1, 1}, ei});
                if (boxes->size() > 4 * kMaxShapeElements) {
                    return fail("too many boxes");
                }
            }
            vars.erase("i");
        }
    }
    return true;
}

} // namespace vf::blocks

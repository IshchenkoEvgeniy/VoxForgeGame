#include "world/voxel_content.h"

#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <toml++/toml.hpp>

namespace vf::world {
namespace {

constexpr usize kMaxContentFile = 16u << 20;

struct FlagKey {
    std::string_view key;
    u8 bit;
};
constexpr FlagKey kFlagKeys[] = {{"solid", kVoxelSolid},
                                 {"opaque", kVoxelOpaque},
                                 {"full_cube", kVoxelFullCube},
                                 {"fluid", kVoxelFluid},
                                 {"climbable", kVoxelClimbable}};

struct Pack {
    std::string name;
    std::vector<std::string> depends;
};

bool is_version(std::string_view s) { // 1, 1.2, 1.2.3
    bool digit = false;
    for (const char c : s) {
        if (c == '.' ? !digit : c < '0' || c > '9') {
            return false;
        }
        digit = c != '.';
    }
    return digit && s.size() <= 32;
}

// "nature >= 0.2" or "nature".
bool parse_dependency(std::string_view text, std::string* name, std::string* version) {
    const usize at = text.find(">=");
    const auto trimmed = [](std::string_view s) {
        const usize first = s.find_first_not_of(' '), last = s.find_last_not_of(' ');
        return first == std::string_view::npos ? std::string()
                                               : std::string(s.substr(first, last - first + 1));
    };
    *name = trimmed(text.substr(0, at));
    *version = at == std::string_view::npos ? std::string() : trimmed(text.substr(at + 2));
    return is_voxel_identifier(*name) && (at == std::string_view::npos || is_version(*version));
}

// A type as written in the file: only the keys that are present. Inheritance fills the rest.
struct RawType {
    std::string name;
    std::string_view path;
    u32 line = 0;
    usize pack = 0;
    std::string inherits;
    bool abstract = false; // a template: can be inherited from, has no states
    u8 flags_set = 0, flags = 0;
    std::optional<f32> hardness;
    std::optional<u32> light; // r | g << 8 | b << 16
    std::optional<u8> light_filter;
    std::optional<char> ascii;
    std::optional<std::array<std::vector<std::string>, 6>> textures; // "pack:name"
    std::optional<bool> texture_rotates;
    std::optional<std::string> texture_axis;
    std::optional<u32> color;
    std::optional<std::vector<std::string>> tags;
    std::optional<u8> tag_sides;
    std::optional<std::string> tall, interact;
    std::optional<std::vector<VoxelRule>> rules;
    std::optional<std::vector<VoxelProperty>> properties;
    std::optional<VoxelFlow> flow;
    std::optional<std::vector<VoxelChangeRule>> changes;
    std::optional<u8> flammable;
    std::map<std::string, std::string, std::less<>> defaults;
    enum class Mark : u8 { New, Active, Done } mark = Mark::New;
};

class Loader {
  public:
    explicit Loader(std::vector<std::string>* errors) : m_errors(errors) {}

    std::vector<Pack> packs;
    std::map<std::string, std::string, std::less<>> textures; // "pack:name" -> file
    std::map<std::string, RawType, std::less<>> types;        // ordered: errors come in a stable order

    void parse_manifest(const ContentFile& f) {
        Pack pack;
        m_path = f.path;
        const toml::parse_result parsed = toml::parse(f.text, f.path);
        if (!parsed) {
            syntax_error(parsed.error());
        } else {
            for (const auto& [key, node] : parsed.table()) {
                if (key == "name") {
                    pack.name = identifier(node, "name");
                } else if (key == "version") {
                    if (!is_version(node.value_or(std::string()))) {
                        fail(node, "'version' must be a string of numbers: \"1.2.0\"");
                    }
                } else if (key == "depends") {
                    const toml::array* arr = node.as_array();
                    if (!arr) {
                        fail(node, "'depends' must be an array of pack names");
                        continue;
                    }
                    for (const toml::node& e : *arr) {
                        std::string name, version;
                        if (!parse_dependency(e.value_or(std::string()), &name, &version)) {
                            fail(e, "'depends' takes names of packs: \"nature\" or \"nature >= 0.2\"");
                            continue;
                        }
                        pack.depends.push_back(std::move(name));
                    }
                } else {
                    fail(node, std::format("unknown key '{}' (allowed: name, version, depends)", key.str()));
                }
            }
            if (!parsed.table().contains("name")) {
                m_errors->push_back(std::format("{}: missing 'name'", f.path));
            }
        }
        for (const Pack& other : packs) {
            if (!pack.name.empty() && other.name == pack.name) {
                m_errors->push_back(std::format("{}: pack '{}' is loaded twice", f.path, pack.name));
            }
        }
        packs.push_back(std::move(pack));
    }

    void check_depends(std::span<const ContentPack> sources) {
        for (usize i = 0; i < packs.size(); ++i) {
            for (const std::string& d : packs[i].depends) {
                if (std::ranges::find(packs, d, &Pack::name) == packs.end()) {
                    m_errors->push_back(std::format("{}: pack '{}' depends on '{}', which is not loaded",
                                                    sources[i].manifest.path, packs[i].name, d));
                }
            }
        }
    }

    void parse_voxels(const ContentFile& f, usize pack) {
        m_path = f.path;
        m_pack = pack;
        const toml::parse_result parsed = toml::parse(f.text, f.path);
        if (!parsed) {
            syntax_error(parsed.error());
            return;
        }
        for (const auto& [key, node] : parsed.table()) {
            const toml::table* t = node.as_table();
            if (!t) {
                fail(node, std::format("'{}' must be a table: [{}]", key.str(), key.str()));
                continue;
            }
            if (!is_voxel_identifier(key.str())) {
                fail(node, std::format("bad type name '{}': use a-z, 0-9 and _", key.str()));
                continue;
            }
            RawType raw = parse_type(*t);
            raw.name = packs[pack].name + ":" + std::string(key.str());
            raw.path = f.path;
            raw.line = static_cast<u32>(node.source().begin.line);
            raw.pack = pack;
            if (raw.name == "core:air") {
                fail(node, "'core:air' is built into the engine");
                continue;
            }
            const auto [it, inserted] = types.try_emplace(raw.name, raw);
            if (!inserted) {
                fail(node, std::format("voxel type '{}' is already defined at {}:{}", raw.name,
                                       it->second.path, it->second.line));
            }
        }
    }

    // Fills keys missing in `t` from its parents. Iterative over the chain: depth is not limited by
    // the stack.
    void resolve(RawType& t) {
        std::vector<RawType*> chain;
        for (RawType* cur = &t; cur->mark != RawType::Mark::Done;) {
            if (cur->mark == RawType::Mark::Active) {
                type_error(*cur, std::format("'{}' inherits from itself", cur->name));
                break;
            }
            cur->mark = RawType::Mark::Active;
            chain.push_back(cur);
            RawType* parent = parent_of(*cur);
            if (!parent) {
                break;
            }
            cur = parent;
        }
        for (usize i = chain.size(); i-- > 0;) {
            RawType& child = *chain[i];
            const auto it = types.find(child.inherits);
            if (it != types.end() && it->second.mark == RawType::Mark::Done) {
                merge(it->second, child);
            }
            child.mark = RawType::Mark::Done;
        }
    }

    VoxelType finish(const RawType& raw) {
        VoxelType t;
        t.name = raw.name;
        if (raw.flow) { // its surface lies below the edge of the block
            t.flags = kVoxelFluid;
            if ((raw.flags & (kVoxelSolid | kVoxelFullCube | kVoxelClimbable)) != 0 ||
                (raw.flags_set & ~raw.flags & kVoxelFluid) != 0) {
                type_error(raw, "a type with 'flow' is a fluid: neither solid, full_cube nor climbable");
            }
        }
        t.flags = static_cast<u8>((t.flags & ~raw.flags_set) | raw.flags);
        t.hardness = raw.hardness.value_or(t.hardness);
        const u32 light = raw.light.value_or(0);
        for (u32 c = 0; c < 3; ++c) {
            t.light[c] = static_cast<u8>(light >> (8 * c));
        }
        t.light_filter = raw.light_filter.value_or((t.flags & kVoxelOpaque) ? u8{15} : u8{0});
        t.ascii = raw.ascii.value_or(t.ascii);
        if (raw.properties) {
            t.properties = *raw.properties;
        }
        if (raw.flow) {
            if (raw.properties) {
                type_error(raw, "a type with 'flow' has the property 'level' and no other");
            }
            t.flow = *raw.flow;
            VoxelProperty level{"level", {"source"}, 0};
            for (u32 i = 1; i <= t.flow.reach; ++i) {
                level.values.push_back(std::to_string(i));
            }
            level.values.emplace_back("falling");
            t.properties = {std::move(level)};
        }
        t.changes = raw.changes.value_or(std::vector<VoxelChangeRule>{});
        t.flammable = raw.flammable.value_or(u8{0});
        if (raw.textures) {
            std::copy(raw.textures->begin(), raw.textures->end(), t.look.textures);
        }
        t.behavior.tags = raw.tags.value_or(std::vector<std::string>{});
        t.behavior.tag_sides = raw.tag_sides.value_or(t.behavior.tag_sides);
        t.behavior.tall = raw.tall.value_or("");
        t.behavior.interact = raw.interact.value_or("");
        t.behavior.rules = raw.rules.value_or(std::vector<VoxelRule>{});
        t.look.rotates = raw.texture_rotates.value_or(false);
        t.look.axis = raw.texture_axis.value_or("");
        t.look.has_color = raw.color.has_value();
        for (u32 c = 0; c < 3; ++c) {
            t.look.color[c] = static_cast<u8>(raw.color.value_or(0) >> (16 - 8 * c));
        }
        if (!t.look.axis.empty() &&
            std::none_of(t.properties.begin(), t.properties.end(),
                         [&](const VoxelProperty& q) { return q.name == t.look.axis; })) {
            type_error(raw, std::format("'texture_axis' names an unknown property '{}'", t.look.axis));
        }
        for (const auto& [key, value] : raw.defaults) {
            const auto p = std::find_if(t.properties.begin(), t.properties.end(),
                                        [&](const VoxelProperty& q) { return q.name == key; });
            if (p == t.properties.end()) {
                type_error(raw, std::format("'default' names an unknown property '{}'", key));
                continue;
            }
            const auto v = std::find(p->values.begin(), p->values.end(), value);
            if (v == p->values.end()) {
                type_error(raw, std::format("'default': property '{}' has no value '{}'", key, value));
                continue;
            }
            p->default_index = static_cast<u32>(v - p->values.begin());
        }
        return t;
    }

  private:
    void fail(const toml::node& n, const std::string& msg) {
        m_errors->push_back(std::format("{}:{}: {}", m_path, n.source().begin.line, msg));
    }
    void type_error(const RawType& t, const std::string& msg) {
        m_errors->push_back(std::format("{}:{}: {}", t.path, t.line, msg));
    }
    void syntax_error(const toml::parse_error& e) {
        m_errors->push_back(
            std::format("{}:{}: TOML syntax error: {}", m_path, e.source().begin.line, e.description()));
    }

    std::string identifier(const toml::node& n, std::string_view key) {
        const auto s = n.value_exact<std::string>();
        if (!s || !is_voxel_identifier(*s)) {
            fail(n, std::format("'{}' must be a name of a-z, 0-9 and _", key));
            return {};
        }
        return *s;
    }

    // Property values may be written as strings, integers or booleans; they are kept as text.
    bool value_text(const toml::node& n, std::string* out) {
        if (const auto b = n.value_exact<bool>()) {
            *out = *b ? "true" : "false";
        } else if (const auto i = n.value_exact<i64>()) {
            *out = std::format("{}", *i);
        } else if (const auto s = n.value_exact<std::string>()) {
            *out = *s;
        }
        return is_voxel_identifier(*out);
    }

    std::optional<u8> level(const toml::node& n, std::string_view key) {
        const auto v = n.value_exact<i64>();
        if (!v || *v < 0 || *v > 15) {
            fail(n, std::format("'{}' expects an integer 0..15", key));
            return std::nullopt;
        }
        return static_cast<u8>(*v);
    }

    RawType parse_type(const toml::table& table) {
        RawType t;
        for (const auto& [k, node] : table) {
            const std::string_view key = k.str();
            const auto flag = std::find_if(std::begin(kFlagKeys), std::end(kFlagKeys),
                                           [&](const FlagKey& f) { return f.key == key; });
            if (flag != std::end(kFlagKeys)) {
                const auto v = node.value_exact<bool>();
                if (!v) {
                    fail(node, std::format("'{}' must be true or false", key));
                    continue;
                }
                t.flags_set |= flag->bit;
                t.flags |= *v ? flag->bit : u8{0};
            } else if (key == "inherits") {
                const auto v = node.value_exact<std::string>();
                if (!v || v->find(':') == std::string::npos) {
                    fail(node, "'inherits' must be a full type name, like \"core:stone_base\"");
                    continue;
                }
                t.inherits = *v;
            } else if (key == "abstract") {
                const auto v = node.value_exact<bool>();
                if (!v) {
                    fail(node, "'abstract' must be true or false");
                    continue;
                }
                t.abstract = *v;
            } else if (key == "hardness") {
                const auto v = node.is_number() ? node.value<f64>() : std::nullopt;
                if (!v || !std::isfinite(*v) || *v < 0 || *v > 1e6) {
                    fail(node, "'hardness' expects a number 0..1000000");
                    continue;
                }
                t.hardness = static_cast<f32>(*v);
            } else if (key == "light") {
                const toml::array* a = node.as_array();
                if (!a || a->size() != 3) {
                    fail(node, "'light' expects [r, g, b], each 0..15");
                    continue;
                }
                u32 packed = 0;
                for (u32 c = 0; c < 3; ++c) {
                    packed |= static_cast<u32>(level(*a->get(c), key).value_or(u8{0})) << (8 * c);
                }
                t.light = packed;
            } else if (key == "light_filter") {
                t.light_filter = level(node, key);
            } else if (key == "ascii") {
                const auto v = node.value_exact<std::string>();
                if (!v || v->size() != 1 || (*v)[0] <= ' ' || (*v)[0] > '~') {
                    fail(node, "'ascii' expects one printable ASCII character");
                    continue;
                }
                t.ascii = (*v)[0];
            } else if (key == "color") {
                const auto v = node.value_exact<std::string>();
                u32 rgb = 0;
                const bool ok = v && v->size() == 7 && (*v)[0] == '#' &&
                                std::from_chars(v->data() + 1, v->data() + 7, rgb, 16).ptr == v->data() + 7;
                if (!ok) {
                    fail(node, "'color' expects \"#rrggbb\"");
                    continue;
                }
                t.color = rgb;
            } else if (key == "textures") {
                parse_textures(node, &t);
            } else if (key == "texture_rotates") {
                t.texture_rotates = node.value_exact<bool>();
                if (!t.texture_rotates) {
                    fail(node, "'texture_rotates' must be true or false");
                }
            } else if (key == "texture_axis") {
                t.texture_axis = identifier(node, key);
            } else if (key == "tags") {
                t.tags.emplace();
                strings(node, key, &*t.tags);
            } else if (key == "tag_sides") {
                std::vector<std::string> sides;
                strings(node, key, &sides);
                constexpr std::string_view kSides[] = {"north", "east", "south", "west"};
                t.tag_sides = u8{0};
                for (const std::string& s : sides) {
                    const auto it = std::find(std::begin(kSides), std::end(kSides), s);
                    if (it == std::end(kSides)) {
                        fail(node, "'tag_sides' lists north, east, south, west");
                        break;
                    }
                    *t.tag_sides |= static_cast<u8>(1u << (it - std::begin(kSides)));
                }
            } else if (key == "tall") {
                t.tall = identifier(node, key);
            } else if (key == "interact") {
                t.interact = identifier(node, key);
            } else if (key == "rules") {
                parse_rules(node, &t);
            } else if (key == "flow") {
                parse_flow(node, &t);
            } else if (key == "changes") {
                parse_changes(node, &t);
            } else if (key == "flammable") {
                const auto v = node.value_exact<i64>();
                if (!v || *v < 0 || *v > 100) {
                    fail(node, "'flammable' expects a percentage 0..100");
                } else {
                    t.flammable = static_cast<u8>(*v);
                }
            } else if (key == "properties") {
                parse_properties(node, &t);
            } else if (key == "default") {
                const toml::table* d = node.as_table();
                if (!d) {
                    fail(node, "'default' expects { property = value }");
                    continue;
                }
                for (const auto& [name, vn] : *d) {
                    std::string text;
                    if (!value_text(vn, &text)) {
                        fail(vn, std::format("'default': bad value of '{}'", name.str()));
                        continue;
                    }
                    t.defaults.emplace(std::string(name.str()), text);
                }
            } else {
                fail(node, std::format("unknown key '{}' (allowed: inherits, abstract, solid, opaque, "
                                       "full_cube, fluid, climbable, hardness, light, light_filter, ascii, "
                                       "properties, default, color, textures, texture_rotates, texture_axis, "
                                       "tags, tag_sides, tall, interact, rules, flow, changes, "
                                       "flammable)",
                                       key));
            }
        }
        return t;
    }

    void strings(const toml::node& node, std::string_view key, std::vector<std::string>* out) {
        const toml::array* a = node.as_array();
        for (usize i = 0; a && i < a->size(); ++i) {
            if (const auto s = a->get(i)->value_exact<std::string>()) {
                out->push_back(*s);
            } else {
                a = nullptr;
            }
        }
        if (!a) {
            fail(node, std::format("'{}' expects a list of strings", key));
        }
    }

    // flow = { reach = 7, every = 5, renews = true }
    void parse_flow(const toml::node& node, RawType* t) {
        const toml::table* table = node.as_table();
        VoxelFlow flow;
        flow.reach = 7;
        if (!table) {
            fail(node, "'flow' expects a table: { reach = 7, every = 5, renews = true }");
            return;
        }
        for (const auto& [k, v] : *table) {
            const auto n = v.value_exact<i64>();
            if (k == "reach" && n && *n >= 1 && *n <= 14) {
                flow.reach = static_cast<u32>(*n);
            } else if (k == "every" && n && *n >= 1 && *n <= 1000) {
                flow.every = static_cast<u32>(*n);
            } else if (k == "renews" && v.is_boolean()) {
                flow.renews = v.value_or(false);
            } else {
                fail(v, std::format("bad key '{}' of 'flow' (reach 1..14 blocks, every 1..1000 ticks, renews "
                                    "true or false)",
                                    k.str()));
            }
        }
        t->flow = flow;
    }

    // "a" or ["a", "b"]
    void names(const toml::node& node, std::string_view key, std::vector<std::string>* out) {
        if (const auto s = node.value_exact<std::string>()) {
            out->push_back(*s);
        } else {
            strings(node, key, out);
        }
    }

    // changes = [{ every = 60, next = "age", light = 9, on = "soil" }]
    void parse_changes(const toml::node& node, RawType* t) {
        const toml::array* a = node.as_array();
        t->changes.emplace();
        if (!a || a->empty() || a->size() > 16) {
            fail(node, "'changes' expects 1..16 tables: [{ every = 60, next = \"age\", light = 9 }]");
            return;
        }
        for (const toml::node& item : *a) {
            const toml::table* table = item.as_table();
            if (!table || !table->contains("every")) {
                fail(item, "'changes': every entry is a table with 'every', the seconds it takes on average");
                continue;
            }
            VoxelChangeRule c;
            c.where = std::format("{}:{}", m_path, item.source().begin.line);
            u32 actions = 0;
            for (const auto& [k, v] : *table) {
                const auto number = v.value<f64>();
                const auto whole = v.value_exact<i64>();
                const auto text = v.value_exact<std::string>();
                const bool small = whole && *whole >= 0 && *whole <= 15;
                if (k == "every" && number && *number >= 0.1 && *number <= 1e6) {
                    c.every = static_cast<f32>(*number);
                } else if (k == "next" && text) {
                    c.next = *text;
                    ++actions;
                } else if (k == "to" && text) {
                    c.to = *text;
                    ++actions;
                } else if (k == "structure" && text) {
                    c.structure = *text;
                    ++actions;
                } else if (k == "ignite" && text) {
                    c.ignite = *text;
                    ++actions;
                } else if (k == "burn" && v.is_boolean() && v.value_or(false)) {
                    c.burn = true;
                    ++actions;
                } else if (k == "spread") {
                    names(v, k.str(), &c.spread);
                    ++actions;
                } else if (k == "on") {
                    names(v, k.str(), &c.on);
                } else if (k == "near") {
                    names(v, k.str(), &c.near);
                } else if (k == "far") {
                    names(v, k.str(), &c.far);
                } else if (k == "without") {
                    names(v, k.str(), &c.without);
                } else if (k == "within" && whole && *whole >= 1 && *whole <= 8) {
                    c.within = static_cast<i32>(*whole);
                } else if (k == "light" && small) {
                    c.light = static_cast<i32>(*whole);
                } else if (k == "dark" && small) {
                    c.dark = static_cast<i32>(*whole);
                } else if (k == "covered" && v.is_boolean()) {
                    c.covered = v.value_or(false) ? 1 : 0;
                } else if (k == "when" && v.is_table()) {
                    for (const auto& [name, vn] : *v.as_table()) {
                        std::string value;
                        if (!value_text(vn, &value)) {
                            fail(vn, std::format("'when': bad value of '{}'", name.str()));
                        }
                        c.when.emplace_back(std::string(name.str()), std::move(value));
                    }
                } else {
                    fail(v, std::format(
                                "bad key '{}' of 'changes' (every 0.1..1000000 seconds; one of next, to, "
                                "structure, spread, ignite, burn = true; conditions when, on, near, far, "
                                "within 1..8, without, light 0..15, dark 0..15, covered)",
                                k.str()));
                }
            }
            if (actions > 1 || (actions == 0 && c.without.empty())) {
                fail(item, "'changes': exactly one of next, to, structure, spread, ignite, burn");
            } else if (!c.without.empty() &&
                       ((actions == 1 && c.to.empty()) || !c.on.empty() || !c.near.empty() ||
                        !c.far.empty() || c.light >= 0 || c.dark >= 0 || c.covered >= 0)) {
                fail(item, "'changes': 'without' goes only with every, within, when and to");
            }
            t->changes->push_back(std::move(c));
        }
    }

    // rules = [{ type = "connect_sides", tags = ["fence"], full_face = true }]
    void parse_rules(const toml::node& node, RawType* t) {
        const toml::array* a = node.as_array();
        if (!a) {
            fail(node, "'rules' expects a list of tables: [{ type = \"pair\", property = \"half\" }]");
            return;
        }
        t->rules.emplace();
        for (const toml::node& n : *a) {
            const toml::table* table = n.as_table();
            if (!table) {
                fail(n, "a rule must be a table");
                continue;
            }
            VoxelRule r;
            for (const auto& [k, v] : *table) {
                std::string* text = k == "type"       ? &r.type
                                    : k == "property" ? &r.property
                                    : k == "facing"   ? &r.facing
                                    : k == "half"     ? &r.half
                                    : k == "axis"     ? &r.axis
                                                      : nullptr;
                if (text) {
                    *text = identifier(v, k.str());
                } else if (k == "tags") {
                    strings(v, "tags", &r.tags);
                } else if (k == "full_face" && v.is_boolean()) {
                    r.full_face = v.value_or(false);
                } else {
                    fail(v,
                         std::format(
                             "bad key '{}' of a rule (type, tags, full_face, property, facing, half, axis)",
                             k.str()));
                }
            }
            t->rules->push_back(std::move(r));
        }
    }

    // One picture or a list of variants.
    bool pictures(const toml::node& node, std::vector<std::string>* out) {
        out->clear();
        const auto add = [&](const toml::node& n) {
            const auto s = n.value_exact<std::string>();
            const usize colon = s ? s->find(':') : std::string::npos;
            const std::string ns = colon == std::string::npos ? packs[m_pack].name : s->substr(0, colon);
            const std::string name = !s ? "" : colon == std::string::npos ? *s : s->substr(colon + 1);
            const std::vector<std::string>& depends = packs[m_pack].depends;
            if (!is_voxel_identifier(name) || !is_voxel_identifier(ns)) {
                fail(n,
                     "a texture is the name of a PNG in textures/ without its extension, or \"pack:name\"");
            } else if (ns != packs[m_pack].name &&
                       std::find(depends.begin(), depends.end(), ns) == depends.end()) {
                fail(n, std::format("texture '{}': pack '{}' does not list '{}' in 'depends'", *s,
                                    packs[m_pack].name, ns));
            } else if (const auto it = textures.find(ns + ":" + name); it == textures.end()) {
                fail(n, std::format("texture '{}': no file textures/{}.png in pack '{}'", *s, name, ns));
            } else {
                out->push_back(it->second);
            }
        };
        if (const toml::array* a = node.as_array()) {
            if (a->empty() || a->size() > 16) {
                fail(node, "a list of texture variants has 1..16 names");
            }
            for (const toml::node& n : *a) {
                add(n);
            }
        } else {
            add(node);
        }
        return !out->empty();
    }

    void parse_textures(const toml::node& node, RawType* t) {
        std::array<std::vector<std::string>, 6> faces;
        std::vector<std::string> list;
        const toml::table* table = node.as_table();
        if (!table) {
            if (pictures(node, &list)) {
                faces.fill(list);
                t->textures = std::move(faces);
            }
            return;
        }
        struct Key {
            std::string_view name;
            u8 faces; // bits by mesh::Face
        };
        constexpr Key kKeys[] = {{"all", 63}, {"side", 0b110011}, {"east", 1},   {"west", 2},
                                 {"up", 4},   {"down", 8},        {"south", 16}, {"north", 32}};
        for (const auto& [k, n] : *table) {
            if (std::none_of(std::begin(kKeys), std::end(kKeys),
                             [&](const Key& x) { return x.name == k.str(); })) {
                fail(n, std::format(
                            "'textures': unknown side '{}' (all, side, up, down, north, east, south, west)",
                            k.str()));
            }
        }
        for (const Key& x : kKeys) { // from the general to the particular
            const toml::node* n = table->get(x.name);
            if (n && pictures(*n, &list)) {
                for (u32 f = 0; f < 6; ++f) {
                    if ((x.faces >> f & 1) != 0) {
                        faces[f] = list;
                    }
                }
            }
        }
        t->textures = std::move(faces);
    }

    void parse_properties(const toml::node& node, RawType* t) {
        const toml::table* table = node.as_table();
        if (!table) {
            fail(node, "'properties' expects { name = [values] }");
            return;
        }
        t->properties.emplace();
        for (const auto& [name, vn] : *table) {
            const toml::array* arr = vn.as_array();
            if (!is_voxel_identifier(name.str()) || !arr || arr->empty()) {
                fail(vn, std::format("property '{}' expects a non-empty array of values", name.str()));
                continue;
            }
            VoxelProperty p;
            p.name = name.str();
            for (const toml::node& e : *arr) {
                std::string text;
                if (!value_text(e, &text)) {
                    fail(e,
                         std::format("property '{}': values are names, integers >= 0 or booleans", p.name));
                } else if (std::find(p.values.begin(), p.values.end(), text) != p.values.end()) {
                    fail(e, std::format("property '{}': value '{}' is repeated", p.name, text));
                } else {
                    p.values.push_back(std::move(text));
                }
            }
            if (!p.values.empty()) {
                t->properties->push_back(std::move(p));
            }
        }
    }

    RawType* parent_of(const RawType& t) {
        if (t.inherits.empty()) {
            return nullptr;
        }
        const std::string ns = t.inherits.substr(0, t.inherits.find(':'));
        const Pack& pack = packs[t.pack];
        if (ns != pack.name &&
            std::find(pack.depends.begin(), pack.depends.end(), ns) == pack.depends.end()) {
            type_error(t,
                       std::format("'{}' inherits from '{}', but pack '{}' does not list '{}' in 'depends'",
                                   t.name, t.inherits, pack.name, ns));
            return nullptr;
        }
        const auto it = types.find(t.inherits);
        if (it == types.end()) {
            type_error(t, std::format("'{}' inherits from unknown type '{}'", t.name, t.inherits));
            return nullptr;
        }
        return &it->second;
    }

    static void merge(const RawType& parent, RawType& child) {
        child.flags |= static_cast<u8>(parent.flags & ~child.flags_set);
        child.flags_set |= parent.flags_set;
        const auto inherit = [](auto& mine, const auto& theirs) {
            if (!mine) {
                mine = theirs;
            }
        };
        inherit(child.hardness, parent.hardness);
        inherit(child.light, parent.light);
        inherit(child.light_filter, parent.light_filter);
        inherit(child.ascii, parent.ascii);
        inherit(child.textures, parent.textures);
        inherit(child.texture_rotates, parent.texture_rotates);
        inherit(child.texture_axis, parent.texture_axis);
        inherit(child.color, parent.color);
        inherit(child.tags, parent.tags);
        inherit(child.tag_sides, parent.tag_sides);
        inherit(child.tall, parent.tall);
        inherit(child.interact, parent.interact);
        inherit(child.rules, parent.rules);
        inherit(child.flow, parent.flow);
        inherit(child.changes, parent.changes);
        inherit(child.flammable, parent.flammable);
        if (!child.properties) { // own properties replace the parent's together with its defaults
            child.properties = parent.properties;
            child.defaults.insert(parent.defaults.begin(), parent.defaults.end());
        }
    }

    std::vector<std::string>* m_errors;
    std::string_view m_path;
    usize m_pack = 0; // of the file being read
};

} // namespace

bool read_content_folder(const std::string& folder, std::vector<ContentFile>* out, std::string* error) {
    std::vector<std::string> names = platform::dir_list(folder);
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) {
        if (!name.ends_with(".toml")) {
            continue;
        }
        ContentFile f;
        f.path = folder + name;
        if (!platform::file_read_all(f.path, &f.text, kMaxContentFile, error)) {
            *error = std::format("{}: {}", f.path, *error);
            return false;
        }
        out->push_back(std::move(f));
    }
    return true;
}

bool read_pack_manifest(std::string_view dir, ContentPack* out, std::string* error) {
    const std::string base(dir);
    ContentPack pack;
    pack.dir = base;
    pack.manifest.path = base + "/pack.toml";
    if (!platform::file_read_all(pack.manifest.path, &pack.manifest.text, kMaxContentFile, error)) {
        *error = std::format("{}: {}", pack.manifest.path, *error);
        return false;
    }
    if (const toml::parse_result m = toml::parse(pack.manifest.text); m) {
        pack.name = m.table()["name"].value_or(std::string());
        pack.version = m.table()["version"].value_or(std::string());
    }
    *out = std::move(pack);
    return true;
}

bool read_content_pack(std::string_view dir, ContentPack* out, std::string* error) {
    const std::string base(dir);
    ContentPack pack;
    if (!read_pack_manifest(dir, &pack, error)) {
        return false;
    }
    const std::pair<const char*, std::vector<ContentFile>*> folders[] = {{"/voxels/", &pack.voxels},
                                                                         {"/models/", &pack.models},
                                                                         {"/worldgen/", &pack.worldgen},
                                                                         {"/structures/", &pack.structures},
                                                                         {"/resources/", &pack.resources}};
    for (const auto& [folder, files] : folders) {
        if (!read_content_folder(base + folder, files, error)) {
            return false;
        }
    }
    for (const std::string& name : platform::dir_list(base + "/textures")) {
        if (name.ends_with(".png")) {
            pack.textures.push_back(name.substr(0, name.size() - 4));
        }
    }
    std::sort(pack.textures.begin(), pack.textures.end());
    *out = std::move(pack);
    return true;
}

int compare_versions(std::string_view a, std::string_view b) {
    while (!a.empty() || !b.empty()) {
        u64 n[2] = {};
        for (std::string_view* s : {&a, &b}) {
            const usize dot = std::min(s->find('.'), s->size());
            (void)std::from_chars(s->data(), s->data() + dot, n[s == &b]);
            s->remove_prefix(std::min(dot + 1, s->size()));
        }
        if (n[0] != n[1]) {
            return n[0] < n[1] ? -1 : 1;
        }
    }
    return 0;
}

bool order_content_packs(std::vector<ContentPack>* packs, std::vector<std::string>* errors) {
    const usize before = errors->size();
    std::vector<ContentPack>& all = *packs;
    std::ranges::stable_sort(all, {}, &ContentPack::name);
    std::vector<std::vector<usize>> needs(all.size());
    for (usize i = 0; i < all.size(); ++i) {
        const toml::parse_result parsed = toml::parse(all[i].manifest.text);
        const toml::array* list = parsed ? parsed.table()["depends"].as_array() : nullptr;
        for (usize k = 0; list && k < list->size(); ++k) {
            std::string name, version;
            if (!parse_dependency((*list)[k].value_or(std::string()), &name, &version)) {
                continue; // load_voxel_types reports it
            }
            const auto fail = [&](const std::string& why) {
                errors->push_back(std::format("{}:{}: pack '{}' depends on '{}', {}", all[i].manifest.path,
                                              (*list)[k].source().begin.line, all[i].name, name, why));
            };
            const auto it = std::ranges::find(all, name, &ContentPack::name);
            if (it == all.end()) {
                fail("which is not loaded");
            } else if (!version.empty() && compare_versions(it->version, version) < 0) {
                fail(std::format("version {} or newer, but it is {}", version,
                                 it->version.empty() ? "without a version" : it->version));
            } else {
                needs[i].push_back(static_cast<usize>(it - all.begin()));
            }
        }
    }
    std::vector<ContentPack> out;
    std::vector<bool> placed(all.size());
    while (errors->size() == before && out.size() < all.size()) {
        usize next = 0;
        while (next < all.size() &&
               (placed[next] || !std::ranges::all_of(needs[next], [&](usize n) { return placed[n]; }))) {
            ++next;
        }
        if (next == all.size()) {
            std::string names;
            for (usize i = 0; i < all.size(); ++i) {
                names += placed[i] ? "" : (names.empty() ? "" : ", ") + all[i].name;
            }
            errors->push_back(std::format("content packs depend on each other in a circle: {}", names));
            break;
        }
        placed[next] = true;
        out.push_back(all[next]);
    }
    if (errors->size() != before) {
        return false;
    }
    all = std::move(out);
    return true;
}

bool load_voxel_types(std::span<const ContentPack> packs, VoxelRegistry* out,
                      std::vector<std::string>* errors, const VoxelRegistry* before,
                      std::vector<VoxelType> lost, std::vector<VoxelRegistry::Moved>* moved) {
    const usize errors_before = errors->size();
    Loader loader(errors);
    for (const ContentPack& p : packs) {
        loader.parse_manifest(p.manifest);
    }
    loader.check_depends(packs);
    for (usize i = 0; i < packs.size(); ++i) {
        for (const std::string& name : packs[i].textures) {
            loader.textures.emplace(loader.packs[i].name + ":" + name,
                                    packs[i].dir + "/textures/" + name + ".png");
        }
    }
    for (usize i = 0; i < packs.size(); ++i) {
        for (const ContentFile& f : packs[i].voxels) {
            loader.parse_voxels(f, i);
        }
    }
    std::vector<VoxelType> types;
    for (auto& [name, raw] : loader.types) {
        loader.resolve(raw);
        VoxelType t = loader.finish(raw); // templates too: their defaults are checked as well
        if (!raw.abstract) {
            types.push_back(std::move(t));
        }
    }
    if (errors->size() != errors_before) {
        return false;
    }
    for (VoxelType& t : lost) {
        if (!loader.types.contains(t.name)) {
            types.push_back(std::move(t));
        }
    }
    std::string error;
    if (!out->rebuild(std::move(types), before, moved, &error)) {
        errors->push_back(error);
        return false;
    }
    return true;
}

} // namespace vf::world

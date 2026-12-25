#include "world/blueprint.h"

#include <algorithm>
#include <format>
#include <optional>
#include <toml++/toml.hpp>

namespace vf::world {
namespace {

// Symbols of the key: printable, nothing that a TOML string or the eye trips over.
constexpr std::string_view kSymbols = "#ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"
                                      "=+-*/%&@$!?~^_|:;,<>()[]{}";
constexpr usize kMaxMarks = 256;

// The next name clockwise: "north", "ne", "une"; empty: no side.
std::string next_side(std::string_view s) {
    constexpr std::string_view kLong[] = {"north", "east", "south", "west"};
    constexpr std::string_view kShort[] = {"n", "ne", "e", "se", "s", "sw", "w", "nw"};
    for (usize i = 0; i < 4; ++i) {
        if (s == kLong[i]) {
            return std::string(kLong[(i + 1) % 4]);
        }
    }
    const std::string_view head =
        s.size() > 1 && (s[0] == 'u' || s[0] == 'd') ? s.substr(0, 1) : std::string_view();
    for (usize i = 0; i < 8; ++i) {
        if (s.substr(head.size()) == kShort[i]) {
            return std::string(head) + std::string(kShort[(i + 2) % 8]);
        }
    }
    return {};
}

VoxelState quarter(const VoxelType& t, VoxelState state) {
    // By hand like VoxelRegistry::state_name: the last property goes fastest.
    u32 rest = state - t.first_state;
    std::vector<u32> values(t.properties.size());
    for (usize i = t.properties.size(); i-- > 0;) {
        const u32 n = static_cast<u32>(t.properties[i].values.size());
        values[i] = rest % n;
        rest /= n;
    }
    std::vector<u32> now = values;
    for (usize i = 0; i < t.properties.size(); ++i) {
        const VoxelProperty& p = t.properties[i];
        usize to = i;
        if (const std::string name = next_side(p.name); !name.empty()) { // a fence: north = true
            const auto it = std::ranges::find(t.properties, name, &VoxelProperty::name);
            if (it != t.properties.end() && it->values == p.values) {
                to = static_cast<usize>(it - t.properties.begin());
            }
        }
        const std::string& v = p.values[values[i]];
        std::string next = next_side(v);
        if (p.name == "axis") {
            next = v == "x" ? "z" : v == "z" ? "x" : "";
        }
        const auto it = std::ranges::find(p.values, next);
        now[to] = it == p.values.end() ? values[i] : static_cast<u32>(it - p.values.begin());
    }
    u32 out = 0;
    for (usize i = 0; i < now.size(); ++i) {
        out = out * static_cast<u32>(t.properties[i].values.size()) + now[i];
    }
    return static_cast<VoxelState>(t.first_state + out);
}

} // namespace

StateTurns::StateTurns(const VoxelRegistry& registry) {
    const u32 n = registry.state_count();
    m_solid.resize(n);
    for (auto& to : m_to) {
        to.resize(n);
    }
    for (u32 i = 0; i < n; ++i) {
        const auto s = static_cast<VoxelState>(i);
        const VoxelType& t = registry.type_of(s);
        const bool known = registry.is_state(i) && s >= t.first_state && i < t.first_state + t.state_count;
        m_to[0][i] = known ? quarter(t, s) : s;
        m_solid[i] = (registry.flags(s) & kVoxelSolid) != 0;
    }
    for (u32 i = 0; i < n; ++i) {
        m_to[1][i] = m_to[0][m_to[0][i]];
        m_to[2][i] = m_to[0][m_to[1][i]];
    }
}

IBox Blueprint::Joint::opening() const {
    const i32 left = (wide - 1) / 2;
    switch (facing) {
    case Side::North:
    case Side::South:
        return {{pos.x - left, pos.y, pos.z}, {pos.x - left + wide - 1, pos.y + high - 1, pos.z}};
    case Side::East:
    case Side::West:
        return {{pos.x, pos.y, pos.z - left}, {pos.x, pos.y + high - 1, pos.z - left + wide - 1}};
    default: {
        const i32 back = (high - 1) / 2;
        return {{pos.x - left, pos.y, pos.z - back},
                {pos.x - left + wide - 1, pos.y, pos.z - back + high - 1}};
    }
    }
}

IVec3 Blueprint::turned_pos(IVec3 p, u32 turns) const {
    switch (turns & 3) {
    case 1:
        return {size.z - 1 - p.z, p.y, p.x};
    case 2:
        return {size.x - 1 - p.x, p.y, size.z - 1 - p.z};
    case 3:
        return {p.z, p.y, size.x - 1 - p.x};
    default:
        return p;
    }
}

IVec3 Blueprint::source_pos(IVec3 p, u32 turns) const {
    switch (turns & 3) {
    case 1:
        return {p.z, p.y, size.z - 1 - p.x};
    case 2:
        return {size.x - 1 - p.x, p.y, size.z - 1 - p.z};
    case 3:
        return {size.x - 1 - p.z, p.y, p.x};
    default:
        return p;
    }
}

bool parse_blueprint(std::string_view text, std::string_view path, std::string_view name,
                     const VoxelRegistry& registry, Blueprint* out, std::vector<std::string>* errors) {
    const usize before = errors->size();
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        errors->push_back(std::format("{}:{}: TOML syntax error: {}", path,
                                      parsed.error().source().begin.line, parsed.error().description()));
        return false;
    }
    const toml::table& root = parsed.table();
    const auto fail = [&](const toml::node& n, std::string_view what) {
        errors->push_back(std::format("{}:{}: {}", path, n.source().begin.line, what));
    };
    const auto only = [&](const toml::table& t, std::initializer_list<std::string_view> known) {
        for (const auto& [k, v] : t) {
            if (std::ranges::find(known, k.str()) == known.end()) {
                fail(v, std::format("unknown key '{}'", k.str()));
            }
        }
    };
    const auto whole = [&](const toml::table& t, std::string_view key, i32 lo, i32 hi, i32 def) {
        const toml::node* n = t.get(key);
        const auto v = n ? n->value_exact<i64>() : std::optional<i64>(def);
        if (!v || *v < lo || *v > hi) {
            fail(*n, std::format("'{}' expects an integer {}..{}", key, lo, hi));
            return def;
        }
        return static_cast<i32>(*v);
    };
    const auto vec = [&](const toml::table& t, std::string_view key, IVec3 lo, IVec3 hi, IVec3* to) {
        const toml::array* a = t[key].as_array();
        i64 v[3] = {};
        bool ok = a && a->size() == 3;
        for (usize i = 0; ok && i < 3; ++i) {
            const auto x = (*a)[i].value_exact<i64>();
            const i32 low[3] = {lo.x, lo.y, lo.z}, high[3] = {hi.x, hi.y, hi.z};
            ok = x && *x >= low[i] && *x <= high[i];
            v[i] = x.value_or(0);
        }
        if (!ok) {
            const toml::node* n = t.get(key);
            fail(n ? *n : t, std::format("'{}' expects [x, y, z] from [{}, {}, {}] to [{}, {}, {}]", key,
                                         lo.x, lo.y, lo.z, hi.x, hi.y, hi.z));
            return false;
        }
        *to = {static_cast<i32>(v[0]), static_cast<i32>(v[1]), static_cast<i32>(v[2])};
        return true;
    };
    const auto side = [&](const toml::table& t, Side def) {
        const toml::node* n = t.get("facing");
        const std::string v = n ? n->value_or(std::string()) : kSideNames[static_cast<u32>(def)];
        const auto it = std::ranges::find(kSideNames, std::string_view(v),
                                          [](const char* s) { return std::string_view(s); });
        if (it == std::end(kSideNames)) {
            fail(*n, "'facing' must be north, east, south, west, up or down");
            return def;
        }
        return static_cast<Side>(it - std::begin(kSideNames));
    };

    only(root, {"format", "version", "size", "ground", "symbols", "layers", "key", "marker", "joint"});
    if (root["format"].value_or(std::string()) != "vfblueprint" || root["version"].value_or(0) != 1) {
        errors->push_back(std::format("{}: needs format = \"vfblueprint\" and version = 1", path));
        return false;
    }
    Blueprint b;
    b.name = name;
    constexpr i32 kMost = Blueprint::kMaxSide;
    if (!vec(root, "size", {1, 1, 1}, {kMost, kMost, kMost}, &b.size)) {
        return false;
    }
    const IVec3 last = b.size - IVec3{1, 1, 1};
    b.ground = whole(root, "ground", 0, kMost, 0);
    const i32 wide = whole(root, "symbols", 1, 2, 1); // characters per voxel

    std::map<std::string, u32, std::less<>> key;
    key[std::string(static_cast<usize>(wide), ' ')] = Blueprint::kKeep;
    key[wide == 1 ? "." : ". "] = kAir;
    if (const toml::node* n = root.get("key")) {
        const toml::table* t = n->as_table();
        if (!t) {
            fail(*n, "'key' must be a table: symbol = state");
            return false;
        }
        for (const auto& [symbol, node] : *t) {
            const std::string state = node.value_or(std::string());
            VoxelState s = kAir;
            std::string why;
            if (symbol.str().size() != static_cast<usize>(wide)) {
                fail(node, std::format("'{}' must have {} character(s)", symbol.str(), wide));
            } else if (!registry.find_state(state, &s, &why)) {
                fail(node, why);
            } else if (!key.emplace(std::string(symbol.str()), s).second) {
                fail(node, std::format("'{}' is taken: a space keeps the world, a dot is air", symbol.str()));
            }
        }
    }
    b.cells.assign(static_cast<usize>(b.size.x) * static_cast<usize>(b.size.y) * static_cast<usize>(b.size.z),
                   Blueprint::kKeep);
    const toml::array* layers = root["layers"].as_array();
    if (!layers || layers->size() != static_cast<usize>(b.size.y)) {
        errors->push_back(
            std::format("{}: 'layers' must be a list of {} strings, from the bottom up", path, b.size.y));
        return false;
    }
    for (i32 y = 0; y < b.size.y; ++y) {
        const toml::node& n = (*layers)[static_cast<usize>(y)];
        const std::string layer = n.value_or(std::string());
        std::string_view rest = layer;
        i32 z = 0;
        while (!rest.empty()) {
            const usize end = rest.find('\n');
            std::string_view row = rest.substr(0, end);
            rest = end == rest.npos ? std::string_view() : rest.substr(end + 1);
            row = row.ends_with('\r') ? row.substr(0, row.size() - 1) : row;
            if (z >= b.size.z || row.size() > static_cast<usize>(b.size.x) * static_cast<usize>(wide)) {
                fail(n, std::format("layer {} is larger than [{}, {}]", y, b.size.x, b.size.z));
                break;
            }
            for (i32 x = 0; static_cast<usize>(x * wide) < row.size(); ++x) {
                std::string symbol(row.substr(static_cast<usize>(x * wide), static_cast<usize>(wide)));
                symbol.resize(static_cast<usize>(wide), ' ');
                const auto it = key.find(symbol);
                if (it == key.end()) {
                    fail(n, std::format("layer {}, row {}: '{}' is not in the key", y, z, symbol));
                    return false;
                }
                b.cells[b.index({x, y, z})] = it->second;
            }
            ++z;
        }
    }

    const auto tables = [&](const char* name_of, auto&& each) {
        const toml::node* n = root.get(name_of);
        const toml::array* a = n ? n->as_array() : nullptr;
        if (n && (!a || a->size() > kMaxMarks)) {
            fail(*n, std::format("must be up to {} tables [[{}]]", kMaxMarks, name_of));
            return;
        }
        for (usize i = 0; a && i < a->size(); ++i) {
            if (const toml::table* t = (*a)[i].as_table()) {
                each(*t);
            } else {
                fail(*n, std::format("must be tables [[{}]]", name_of));
            }
        }
    };
    tables("marker", [&](const toml::table& t) {
        only(t, {"name", "pos", "facing"});
        Blueprint::Marker m;
        m.name = t["name"].value_or(std::string());
        m.facing = side(t, Side::North);
        if (m.name.empty() || m.name.size() > 64) {
            fail(t, "a marker needs a name");
        } else if (vec(t, "pos", {0, 0, 0}, last, &m.pos)) {
            b.markers.push_back(std::move(m));
        }
    });
    tables("joint", [&](const toml::table& t) {
        only(t, {"kind", "pos", "facing", "size"});
        Blueprint::Joint j;
        j.kind = t["kind"].value_or(std::string("room"));
        j.facing = side(t, Side::North);
        if (const toml::node* n = t.get("size")) {
            const toml::array* a = n->as_array();
            j.wide = a && a->size() == 2 ? static_cast<i32>((*a)[0].value_or(i64{0})) : 0;
            j.high = a && a->size() == 2 ? static_cast<i32>((*a)[1].value_or(i64{0})) : 0;
            if (j.wide < 1 || j.wide > 16 || j.high < 1 || j.high > 16) {
                fail(*n, "'size' expects [wide, high], 1..16");
                return;
            }
        }
        if (!vec(t, "pos", {0, 0, 0}, last, &j.pos)) {
            return;
        }
        const IVec3 beyond = j.pos + step_of(j.facing);
        if (IBox{{0, 0, 0}, last}.contains(beyond)) {
            fail(t, "a joint must lie on the face that it looks out of");
            return;
        }
        if (const IBox o = j.opening(); IBox{{0, 0, 0}, last}.intersect(o) != o) {
            fail(t, "the opening of a joint must lie inside the blueprint");
            return;
        }
        b.joints.push_back(std::move(j));
    });
    if (errors->size() != before) {
        return false;
    }
    *out = std::move(b);
    return true;
}

std::string blueprint_text(const Blueprint& b, const VoxelRegistry& registry) {
    std::map<u32, std::string> symbols;
    std::vector<u32> states = b.cells;
    std::ranges::sort(states);
    states.erase(std::unique(states.begin(), states.end()), states.end());
    std::erase_if(states, [](u32 s) { return s == kAir || s == Blueprint::kKeep; });
    const bool two = states.size() > kSymbols.size();
    symbols[Blueprint::kKeep] = two ? "  " : " ";
    symbols[kAir] = two ? ". " : ".";
    std::string key;
    for (usize i = 0; i < states.size(); ++i) {
        std::string s(1, kSymbols[i % kSymbols.size()]);
        if (two) {
            s = std::string(1, kSymbols[i / kSymbols.size() % kSymbols.size()]) + s;
        }
        key += std::format("\"{}\" = \"{}\"\n", s, registry.state_name(states[i]));
        symbols[states[i]] = std::move(s);
    }
    std::string out = std::format("# Layers from the bottom up, rows from north to south, west to the left.\n"
                                  "# A space keeps what is there, a dot is air.\n"
                                  "format = \"vfblueprint\"\nversion = 1\nsize = [{}, {}, {}]\n",
                                  b.size.x, b.size.y, b.size.z);
    if (b.ground != 0) {
        out += std::format("ground = {}\n", b.ground);
    }
    if (two) {
        out += "symbols = 2\n";
    }
    out += "layers = [\n";
    for (i32 y = 0; y < b.size.y; ++y) {
        out += "\"\"\"\n";
        for (i32 z = 0; z < b.size.z; ++z) {
            for (i32 x = 0; x < b.size.x; ++x) {
                out += symbols[b.at({x, y, z})];
            }
            out += '\n';
        }
        out += "\"\"\",\n";
    }
    out += "]\n\n[key]\n" + key;
    for (const Blueprint::Marker& m : b.markers) {
        out += std::format("\n[[marker]]\nname = \"{}\"\npos = [{}, {}, {}]\nfacing = \"{}\"\n", m.name,
                           m.pos.x, m.pos.y, m.pos.z, kSideNames[static_cast<u32>(m.facing)]);
    }
    for (const Blueprint::Joint& j : b.joints) {
        out += std::format(
            "\n[[joint]]\nkind = \"{}\"\npos = [{}, {}, {}]\nfacing = \"{}\"\nsize = [{}, {}]\n", j.kind,
            j.pos.x, j.pos.y, j.pos.z, kSideNames[static_cast<u32>(j.facing)], j.wide, j.high);
    }
    return out;
}

bool load_blueprints(std::span<const ContentPack> packs, const VoxelRegistry& registry, BlueprintSet* out,
                     std::vector<std::string>* errors) {
    const usize before = errors->size();
    BlueprintSet all;
    for (const ContentPack& p : packs) {
        for (const ContentFile& f : p.blueprints) {
            const usize slash = f.path.find_last_of("/\\") + 1;
            const std::string file = f.path.substr(slash, f.path.size() - slash - 5); // ".toml"
            if (!is_voxel_identifier(file)) {
                errors->push_back(std::format("{}: the file must be called a-z, 0-9 and _", f.path));
                continue;
            }
            Blueprint b;
            if (parse_blueprint(f.text, f.path, p.name + ":" + file, registry, &b, errors)) {
                auto made = std::make_shared<const Blueprint>(std::move(b));
                all.emplace(made->name, made);
            }
        }
    }
    if (errors->size() != before) {
        return false;
    }
    *out = std::move(all);
    return true;
}

} // namespace vf::world

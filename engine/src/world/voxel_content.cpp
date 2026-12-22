#include "world/voxel_content.h"

#include "platform/platform.h"

#include <algorithm>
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
    std::optional<std::vector<VoxelProperty>> properties;
    std::map<std::string, std::string, std::less<>> defaults;
    enum class Mark : u8 { New, Active, Done } mark = Mark::New;
};

class Loader {
  public:
    explicit Loader(std::vector<std::string>* errors) : m_errors(errors) {}

    std::vector<Pack> packs;
    std::map<std::string, RawType, std::less<>> types; // ordered: errors come in a stable order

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
                    if (!node.is_string()) {
                        fail(node, "'version' must be a string");
                    }
                } else if (key == "depends") {
                    const toml::array* arr = node.as_array();
                    if (!arr) {
                        fail(node, "'depends' must be an array of pack names");
                        continue;
                    }
                    for (const toml::node& e : *arr) {
                        pack.depends.push_back(identifier(e, "depends"));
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
                if (!d.empty() &&
                    std::none_of(packs.begin(), packs.end(), [&](const Pack& p) { return p.name == d; })) {
                    m_errors->push_back(std::format("{}: pack '{}' depends on '{}', which is not loaded",
                                                    sources[i].manifest.path, packs[i].name, d));
                }
            }
        }
    }

    void parse_voxels(const ContentFile& f, usize pack) {
        m_path = f.path;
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
                                       "properties, default)",
                                       key));
            }
        }
        return t;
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
        if (!child.properties) { // own properties replace the parent's together with its defaults
            child.properties = parent.properties;
            child.defaults.insert(parent.defaults.begin(), parent.defaults.end());
        }
    }

    std::vector<std::string>* m_errors;
    std::string_view m_path;
};

} // namespace

bool read_content_pack(std::string_view dir, ContentPack* out, std::string* error) {
    const std::string base(dir);
    ContentPack pack;
    pack.manifest.path = base + "/pack.toml";
    if (!platform::file_read_all(pack.manifest.path, &pack.manifest.text, kMaxContentFile, error)) {
        *error = std::format("{}: {}", pack.manifest.path, *error);
        return false;
    }
    const std::pair<const char*, std::vector<ContentFile>*> folders[] = {{"/voxels/", &pack.voxels},
                                                                         {"/worldgen/", &pack.worldgen}};
    for (const auto& [folder, files] : folders) {
        std::vector<std::string> names = platform::dir_list(base + folder);
        std::sort(names.begin(), names.end());
        for (const std::string& name : names) {
            if (!name.ends_with(".toml")) {
                continue;
            }
            ContentFile f;
            f.path = base + folder + name;
            if (!platform::file_read_all(f.path, &f.text, kMaxContentFile, error)) {
                *error = std::format("{}: {}", f.path, *error);
                return false;
            }
            files->push_back(std::move(f));
        }
    }
    *out = std::move(pack);
    return true;
}

bool load_voxel_types(std::span<const ContentPack> packs, VoxelRegistry* out,
                      std::vector<std::string>* errors) {
    const usize errors_before = errors->size();
    Loader loader(errors);
    for (const ContentPack& p : packs) {
        loader.parse_manifest(p.manifest);
    }
    loader.check_depends(packs);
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
    std::string error;
    if (!out->build(std::move(types), &error)) {
        errors->push_back(error);
        return false;
    }
    return true;
}

} // namespace vf::world

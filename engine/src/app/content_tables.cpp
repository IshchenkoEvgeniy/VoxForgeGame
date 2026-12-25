#include "app/content_tables.h"

#include "app/engine.h"
#include "app/toml_json.h"
#include "core/log.h"
#include "core/strings.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

constexpr std::string_view kEngineFolders[] = {
    "voxels",   "models", "textures", "worldgen",  "structures", "entities", "resources",
    "families", "ui",     "sounds",   "particles", "blueprints", "weather"};

constexpr std::string_view kBiomes = "biomes"; // named by terrains, without a pack

struct Row {
    std::string name, where; // "pack:name", "file:line"
    std::vector<u8> value;
};

bool plain_name(std::string_view s) {
    return !s.empty() && s.size() <= 64 && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}

bool decode(const reflect::TypeInfo& type, const toml::node& node, u8* dst, std::string* why) {
    JsonWriter json;
    write_json(json, node);
    const std::string& text = json.str();
    yyjson_doc* doc = yyjson_read(text.data(), text.size(), 0);
    const bool ok = doc && reflect::decode_json_merge(type, yyjson_doc_get_root(doc), dst, why);
    yyjson_doc_free(doc);
    if (!ok && why->empty()) {
        *why = "has values a row cannot hold";
    }
    return ok;
}

bool known(const VfEngine& e, const std::vector<std::pair<const ContentTable*, std::vector<Row>>>& all,
           std::string_view registry, std::string_view name) {
    if (registry == "voxel_types") {
        return e.voxels.registry.find_type(name) != nullptr;
    }
    if (registry == "entity_models") {
        return e.entities.models.find(strings::intern(name)) != nullptr;
    }
    if (registry == "sounds") {
        return e.sounds.defs.contains(name);
    }
    if (registry == "particles") {
        return e.particles.defs.contains(name);
    }
    if (registry == kBiomes) {
        return std::ranges::any_of(e.voxels.terrains, [&](const worldgen::Terrain& t) {
            return std::ranges::any_of(t.biomes, [&](const auto& b) { return b.name == name; });
        });
    }
    for (const auto& [table, rows] : all) {
        if (table->kind == registry) {
            return std::any_of(rows.begin(), rows.end(), [&](const Row& r) { return r.name == name; });
        }
    }
    return false;
}

} // namespace

void ContentTables::begin_registration() {
    for (ContentTable& t : m_tables) {
        t.declared = false;
    }
}

void ContentTables::end_registration() {
    std::erase_if(m_tables, [](const ContentTable& t) { return !t.declared; });
}

VfResult ContentTables::define(std::string_view kind, const VfTypeDesc& desc, std::string* error) {
    if (!plain_name(kind) || std::ranges::find(kEngineFolders, kind) != std::end(kEngineFolders)) {
        *error =
            std::format("'{}' is no name for a kind of content: it is a folder of a pack, lower case, and "
                        "not one the engine reads itself",
                        kind);
        return VF_ERR_INVALID_ARG;
    }
    reflect::TypeInfo type;
    if (const VfResult r = reflect::type_from_desc(desc, &type, error); r != VF_OK) {
        return r;
    }
    if (type.size == 0 || type.align > alignof(u64) || type.size % type.align != 0) {
        *error = std::format("'{}': a row needs fields and an alignment of at most 8 bytes", kind);
        return VF_ERR_INVALID_ARG;
    }
    for (const reflect::FieldInfo& f : type.fields) {
        if (!f.registry.empty() && f.type != VF_FIELD_STRING_ID) {
            *error = std::format("'{}': field '{}' refers to '{}', so it must be a string", kind, f.name,
                                 f.registry);
            return VF_ERR_INVALID_ARG;
        }
    }
    auto it = std::ranges::find(m_tables, kind, &ContentTable::kind);
    if (it != m_tables.end() && it->declared) {
        *error = std::format("content '{}' is declared twice", kind);
        return VF_ERR_ALREADY_EXISTS;
    }
    if (it == m_tables.end()) {
        if (m_tables.size() >= kMaxKinds) {
            *error = std::format("more than {} kinds of content", kMaxKinds);
            return VF_ERR_INVALID_ARG;
        }
        it = m_tables.insert(m_tables.end(), ContentTable{});
        it->kind = kind;
    }
    it->type = std::move(type); // rows of another shape are gone until the files are read again
    it->data.clear();
    it->names.clear();
    it->declared = true;
    return VF_OK;
}

const ContentTable* ContentTables::find(std::string_view kind) const {
    const auto it = std::ranges::find(m_tables, kind, &ContentTable::kind);
    return it == m_tables.end() ? nullptr : &*it;
}

bool load_content_tables(VfEngine& e, std::string* error) {
    std::vector<std::pair<world::ContentPack, std::string>> packs; // and their names
    for (const std::string& dir : e.args.content) {
        world::ContentPack pack;
        if (!world::read_pack_manifest(dir, &pack, error)) {
            return false;
        }
        const toml::parse_result manifest = toml::parse(pack.manifest.text, pack.manifest.path);
        std::string name = manifest ? manifest.table()["name"].value_or(std::string()) : std::string();
        packs.emplace_back(std::move(pack), std::move(name)); // checked when the voxel types were loaded
    }
    std::vector<std::pair<const ContentTable*, std::vector<Row>>> all;
    for (const ContentTable& t : e.content.all()) {
        std::vector<Row>& rows = all.emplace_back(&t, std::vector<Row>{}).second;
        for (const auto& [pack, pack_name] : packs) {
            std::vector<world::ContentFile> files;
            if (!world::read_content_folder(pack.dir + "/" + t.kind + "/", &files, error)) {
                return false;
            }
            for (const world::ContentFile& f : files) {
                const toml::parse_result parsed = toml::parse(f.text, f.path);
                if (!parsed) {
                    *error = std::format("{}:{}: {}", f.path, parsed.error().source().begin.line,
                                         parsed.error().description());
                    return false;
                }
                for (const auto& [key, node] : parsed.table()) {
                    const std::string_view name = key.str();
                    const auto fail = [&](u32 line, std::string_view what) {
                        *error = std::format("{}:{}: '{}' {}", f.path, line, name, what);
                        return false;
                    };
                    const u32 at = key.source().begin.line;
                    const toml::table* table = node.as_table();
                    if (!table) {
                        return fail(at, "must be a table [name] with fields");
                    }
                    if (!plain_name(name)) {
                        return fail(at, "is no name: lower case letters, digits and _");
                    }
                    Row row{pack_name + ":" + std::string(name), std::format("{}:{}", f.path, at),
                            std::vector<u8>(t.type.size)};
                    for (const Row& other : rows) {
                        if (other.name == row.name) {
                            return fail(at, "is already there: " + other.where);
                        }
                    }
                    if (rows.size() >= ContentTables::kMaxRows) {
                        return fail(at, std::format("is one more than {}", ContentTables::kMaxRows));
                    }
                    reflect::init_defaults(t.type, row.value.data());
                    for (const auto& [field, value] : *table) { // one by one: the line of what is wrong
                        toml::table one;
                        one.insert(field, value);
                        const u32 line = field.source().begin.line;
                        std::string why;
                        if (!decode(t.type, one, row.value.data(), &why)) {
                            return fail(line, why);
                        }
                        const auto info =
                            std::ranges::find(t.type.fields, field.str(), &reflect::FieldInfo::name);
                        const bool named = !info->registry.empty() && info->registry != kBiomes;
                        for (u32 i = 0; named && i < info->array_len; ++i) {
                            u8* p = row.value.data() + info->offset + i * info->elem_size;
                            VfStringId id;
                            std::memcpy(&id, p, sizeof(id));
                            const std::string_view text = strings::get(id);
                            if (!text.empty() && text.find(':') == std::string_view::npos) { // of this pack
                                id = strings::intern(pack_name + ":" + std::string(text));
                                std::memcpy(p, &id, sizeof(id));
                            }
                        }
                    }
                    rows.push_back(std::move(row));
                }
            }
        }
        std::ranges::sort(rows, {}, &Row::name); // the same order whatever the files are called
    }
    for (const auto& [table, rows] : all) {
        for (const Row& r : rows) {
            for (const reflect::FieldInfo& f : table->type.fields) {
                for (u32 i = 0; !f.registry.empty() && i < f.array_len; ++i) {
                    VfStringId id;
                    std::memcpy(&id, r.value.data() + f.offset + i * f.elem_size, sizeof(id));
                    if (id != 0 && !known(e, all, f.registry, strings::get(id))) {
                        *error = std::format("{}: '{}': {} = \"{}\" is not among {}", r.where, r.name, f.name,
                                             strings::get(id), f.registry);
                        return false;
                    }
                }
            }
        }
    }
    for (usize i = 0; i < all.size(); ++i) {
        ContentTable& t = e.content.all()[i];
        const std::vector<Row>& rows = all[i].second;
        t.names.clear();
        t.data.assign((rows.size() * t.type.size + sizeof(u64) - 1) / sizeof(u64), 0);
        for (usize k = 0; k < rows.size(); ++k) {
            t.names.push_back(strings::intern(rows[k].name));
            std::memcpy(reinterpret_cast<u8*>(t.data.data()) + k * t.type.size, rows[k].value.data(),
                        t.type.size);
        }
        VF_INFO("content", "{}: {} rows", t.kind, rows.size());
    }
    return true;
}

} // namespace vf

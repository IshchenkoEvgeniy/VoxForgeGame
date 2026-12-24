// Values of the game's resources from content packs: numbers of a mechanic are data, not code
// (docs/architecture/08-persistence-content.md, "Числа игры").
#include "app/engine.h"
#include "app/toml_json.h"
#include "app/voxels.h"
#include "core/log.h"

#include <algorithm>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

struct Loaded {
    ResourceEntry* resource;
    std::vector<u8> value;
    std::vector<std::string> fields;
};

} // namespace

bool load_content_resources(VfEngine& e, std::string* error, std::vector<std::string>* names) {
    std::vector<Loaded> all; // nothing changes if one of them is wrong
    for (const std::string& dir : e.args.content) {
        world::ContentPack pack;
        if (!world::read_pack_manifest(dir, &pack, error) ||
            !world::read_content_folder(dir + "/resources/", &pack.resources, error)) {
            return false;
        }
        for (const world::ContentFile& f : pack.resources) {
            const toml::parse_result parsed = toml::parse(f.text, f.path);
            if (!parsed) {
                *error = std::format("{}:{}: {}", f.path, parsed.error().source().begin.line,
                                     parsed.error().description());
                return false;
            }
            for (const auto& [key, node] : parsed.table()) {
                const std::string_view name = key.str();
                const auto fail = [&, line = key.source().begin.line](std::string_view what) {
                    *error = std::format("{}:{}: '{}' {}", f.path, line, name, what);
                    return false;
                };
                if (!node.is_table()) {
                    return fail("must be a table [\"game:resource\"] with fields of the resource");
                }
                ResourceEntry* r = e.resources.find(name);
                if (!r && !e.game.loaded()) {
                    VF_INFO("content", "{}: '{}' is left out: no game is loaded", f.path, name);
                    continue;
                }
                if (!r || name.starts_with("core:")) {
                    return fail("is no resource of the game (see resource.list)");
                }
                auto it =
                    std::find_if(all.begin(), all.end(), [&](const Loaded& l) { return l.resource == r; });
                if (it == all.end()) {
                    const u8* now = static_cast<const u8*>(r->data);
                    it = all.insert(all.end(), {r, std::vector<u8>(now, now + r->type.size), {}});
                }
                for (const auto& [field, unused] : *node.as_table()) {
                    it->fields.emplace_back(field.str());
                }
                JsonWriter json;
                write_json(json, node);
                const std::string& text = json.str();
                yyjson_doc* doc = yyjson_read(text.data(), text.size(), 0);
                std::string why;
                const bool ok = doc && reflect::decode_json_merge(r->type, yyjson_doc_get_root(doc),
                                                                  it->value.data(), &why);
                yyjson_doc_free(doc);
                if (!ok) {
                    return fail(why.empty() ? "has values a resource cannot hold" : why);
                }
            }
        }
    }
    for (const Loaded& l : all) {
        std::copy(l.value.begin(), l.value.end(), static_cast<u8*>(l.resource->data));
        l.resource->configured.insert(l.fields.begin(), l.fields.end());
        if (names) {
            names->push_back(l.resource->type.name);
        }
    }
    return true;
}

} // namespace vf

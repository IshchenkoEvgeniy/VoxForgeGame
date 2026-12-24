#include "app/player_settings.h"

#include "app/engine.h"
#include "app/toml_json.h"
#include "core/log.h"
#include "platform/platform.h"
#include "platform/window.h"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <toml++/toml.hpp>
#include <vector>
#include <yyjson.h>

namespace vf {
namespace {

constexpr usize kMaxFile = usize{1} << 20;

std::string player_dir(const VfEngine& e) {
    return platform::user_config_dir() + "games/" + e.game.name() + "/player/";
}

void load_file(VfEngine& e, const std::string& path) {
    std::string text, error;
    if (!platform::file_read_all(path, &text, kMaxFile, &error)) {
        VF_WARN("settings", "{}: {}", path, error);
        return;
    }
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        VF_WARN("settings", "{}: {}", path, parsed.error().description());
        return;
    }
    for (const auto& [name, node] : parsed.table()) {
        ResourceEntry* r = e.resources.find(name.str());
        const toml::table* fields = node.as_table();
        if (!r || !fields || name.str().starts_with("core:")) {
            VF_WARN("settings", "{}: '{}' is no resource of the game", path, name.str());
            continue;
        }
        r->from_player = true;
        for (const auto& [field, value] : *fields) { // one by one: the rest outlives an old field
            toml::table one;
            value.visit([&, key = field.str()](const auto& x) { one.insert(key, x); });
            JsonWriter json;
            write_json(json, one);
            yyjson_doc* doc = yyjson_read(json.str().data(), json.str().size(), 0);
            std::vector<u8> next(static_cast<const u8*>(r->data),
                                 static_cast<const u8*>(r->data) + r->type.size);
            if (doc && reflect::decode_json_merge(r->type, yyjson_doc_get_root(doc), next.data(), &error)) {
                std::copy(next.begin(), next.end(), static_cast<u8*>(r->data));
                r->configured.emplace(field.str());
            } else {
                VF_WARN("settings", "{}: '{}' is left out: {}", path, field.str(), error);
            }
            yyjson_doc_free(doc);
        }
    }
}

} // namespace

void apply_picture_settings(VfEngine& e) {
    if (e.renderer) {
        e.renderer->set_vsync(e.picture.vsync);
        e.renderer->set_scale(e.picture.scale);
    }
    if (e.window && !e.editor) {
        platform::window_set_fullscreen(e.window, e.picture.fullscreen);
    }
}

bool keeps_player_files(const VfEngine& e) {
    return e.window && !e.editor && !e.args.editor && e.game.loaded() && !e.replay.on();
}

bool save_player_resource(VfEngine& e, std::string_view name, std::string* path, std::string* error) {
    ResourceEntry* r = e.resources.find(name);
    if (!r || name.starts_with("core:")) {
        *error = std::format("no resource '{}' of the game (see resource.list)", name);
        return false;
    }
    for (const reflect::FieldInfo& f : r->type.fields) {
        r->configured.insert(f.name); // the player's from now on: loading a world does not change them
    }
    if (!keeps_player_files(e)) {
        path->clear();
        return true;
    }
    JsonWriter json;
    reflect::encode_json(r->type, r->data, json);
    yyjson_doc* doc = yyjson_read(json.str().data(), json.str().size(), 0);
    std::string text = std::format("[\"{}\"]\n", name);
    size_t i, n;
    yyjson_val *key, *value;
    yyjson_obj_foreach(yyjson_doc_get_root(doc), i, n, key, value) {
        char* json_value =
            yyjson_val_write(value, 0, nullptr); // numbers, strings and lists look the same in TOML
        text += std::format("{} = {}\n", yyjson_get_str(key), json_value ? json_value : "0");
        std::free(json_value);
    }
    yyjson_doc_free(doc);
    std::string stem(name);
    std::ranges::replace(stem, ':', '.');
    *path = player_dir(e) + stem + ".toml";
    return platform::file_write_atomic(*path, text, error);
}

void load_player_resources(VfEngine& e) {
    if (!keeps_player_files(e)) {
        return;
    }
    const std::string dir = player_dir(e);
    std::vector<std::string> files = platform::dir_list(dir);
    std::ranges::sort(files);
    for (const std::string& f : files) {
        if (f.ends_with(".toml")) {
            load_file(e, dir + f);
        }
    }
    // A replay on another computer needs the same values.
    for (const ResourceEntry* entry : e.resources.all()) {
        const ResourceEntry& r = *entry;
        if (!r.from_player) {
            continue;
        }
        JsonWriter args;
        args.begin_object();
        args.key("name");
        args.string(r.type.name);
        args.key("value");
        reflect::encode_json(r.type, r.data, args);
        args.end_object();
        e.journal.record({e.ticks_run, e.tick}, "player", "resource.set", args.str());
        e.journal.record({e.ticks_run, e.tick}, "player", "resource.save",
                         std::format("{{\"name\":\"{}\"}}", r.type.name));
    }
}

} // namespace vf

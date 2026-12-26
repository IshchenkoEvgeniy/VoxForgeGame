#include "app/saves.h"

#include "app/engine.h"
#include "app/viewport.h"
#include "core/assert.h"
#include "core/log.h"
#include "core/strings.h"
#include "model/image.h"
#include "platform/platform.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <format>
#include <toml++/toml.hpp>

namespace vf {
namespace {

constexpr usize kMaxInfo = usize{1} << 16;
constexpr u32 kPictureWidth = 480, kPictureHeight = 270;
constexpr std::string_view kBackup = ".backup";

// Also keeps commands inside the folder of the saves.
bool good_id(std::string_view id) {
    return !id.empty() && id.size() <= 64 && std::ranges::all_of(id, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}

std::string quoted(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
    }
    return out + "\"";
}

void write_info(const std::string& dir, const SaveInfo& s) {
    const std::string text = std::format(
        "title = {}\nkind = {}\nnote = {}\ncreated = {}\nsaved = {}\nminutes = {}\n", quoted(s.title),
        quoted(s.kind), quoted(s.note), quoted(s.created), quoted(s.saved), s.minutes);
    std::string error;
    if (!platform::file_write_atomic(dir + "/info.toml", text, &error)) {
        VF_WARN("world", "{}", error);
    }
}

SaveInfo read_info(const std::string& root, const std::string& id) {
    SaveInfo s;
    s.id = s.title = id;
    const std::string dir = root + "/" + id;
    std::string text, error;
    if (platform::file_read_all(dir + "/info.toml", &text, kMaxInfo, &error)) {
        if (const toml::parse_result t = toml::parse(text); t) {
            s.title = t["title"].value_or(id);
            s.kind = t["kind"].value_or(std::string());
            s.note = t["note"].value_or(std::string());
            s.created = t["created"].value_or(std::string());
            s.saved = t["saved"].value_or(std::string());
            s.minutes = static_cast<u64>(std::max<i64>(t["minutes"].value_or(i64{0}), 0));
        }
    }
    world::SaveManifest m;
    s.playable = world::read_manifest(dir, &m, &error);
    s.backup = platform::file_exists(dir + std::string(kBackup) + "/" + std::string(world::kSaveManifest));
    s.picture = platform::file_exists(dir + "/picture.png");
    return s;
}

// The files a save consists of, and nothing else that somebody may have put there.
std::vector<std::string> files_of(const std::string& dir) {
    std::vector<std::string> files;
    for (const std::string& f : platform::dir_list(dir)) {
        if (f == world::kSaveManifest || f == "info.toml" || f == "picture.png" ||
            (f.starts_with("state.") && f.ends_with(".vfs"))) {
            files.push_back(f);
        }
    }
    for (const std::string& f : platform::dir_list(dir + "/regions")) {
        if (f.starts_with("r.") && f.ends_with(".vfr")) {
            files.push_back("regions/" + f);
        }
    }
    // The list of the others goes last when they are copied and first when they are deleted.
    std::ranges::stable_partition(files, [](const std::string& f) { return f != world::kSaveManifest; });
    return files;
}

bool remove_save(const std::string& dir, std::string* error) {
    std::vector<std::string> files = files_of(dir);
    for (usize i = files.size(); i-- > 0;) {
        if (!platform::file_delete(dir + "/" + files[i])) {
            *error = std::format("cannot delete {}/{}: {}", dir, files[i], platform::last_error_message());
            return false;
        }
    }
    platform::dir_remove_empty(dir + "/regions");
    if (platform::dir_exists(dir) && !platform::dir_remove_empty(dir)) {
        VF_WARN("world", "{} holds other files, the folder stays", dir);
    }
    return true;
}

// Files of a save are never changed, only replaced, so a second name for them is a copy that costs nothing.
void back_up(const std::string& dir) {
    const std::string to = dir + std::string(kBackup);
    std::string error;
    if (!remove_save(to, &error) || !platform::dir_create_all(to + "/regions")) {
        VF_WARN("world", "no backup of {}: {}", dir, error);
        return;
    }
    for (const std::string& f : files_of(dir)) {
        const std::string from = dir + "/" + f, copy = to + "/" + f;
        if (!platform::file_link(from, copy) && !platform::file_copy(from, copy, &error)) {
            VF_WARN("world", "no backup of {}: {}", dir, error);
            return; // without world.toml, which goes last, it is no save
        }
    }
}

// The id if `dir` is one of the worlds of the player.
std::string id_of(VfEngine& e, std::string_view dir) {
    const std::string root = platform::path_absolute(saves_dir(e));
    if (dir.size() <= root.size() + 1 || !dir.starts_with(root)) {
        return {};
    }
    const std::string id(dir.substr(root.size() + 1));
    return good_id(id) ? id : std::string();
}

VfResult known(VfEngine& e, std::string_view id, bool closed, std::string* dir, std::string* error) {
    if (!good_id(id) || !platform::dir_exists(saves_dir(e) + "/" + std::string(id))) {
        *error = std::format("no world '{}', see saves.list", id);
        return VF_ERR_NOT_FOUND;
    }
    if (closed && id == e.saves.opened) {
        *error = std::format("the world '{}' is being played", id);
        return VF_ERR_WRONG_PHASE;
    }
    *dir = saves_dir(e) + "/" + std::string(id);
    return VF_OK;
}

VfSaves* shown(VfEngine& e) {
    ResourceEntry* r = e.resources.get(e.saves.resource);
    return r ? static_cast<VfSaves*>(r->data) : nullptr;
}

void show_state(VfEngine& e) {
    if (VfSaves* s = shown(e)) {
        s->opened = strings::intern(e.saves.opened);
        s->error = strings::intern(e.saves.error);
        ++s->changes;
    }
}

} // namespace

void register_saves(VfEngine& e) {
    const auto str = [](std::string_view s) { return VfStr{s.data(), s.size()}; };
    const auto field = [&](std::string_view name, u32 type, usize offset, u32 count, std::string_view doc) {
        VfFieldDesc f{};
        f.name = str(name);
        f.type = type;
        f.offset = static_cast<u32>(offset);
        f.array_len = count;
        f.doc = str(doc);
        return f;
    };
    constexpr u32 kN = VF_SAVES_SHOWN;
    const VfFieldDesc fields[] = {
        field("id", VF_FIELD_STRING_ID, offsetof(VfSaves, id), kN, "for saves.*; the last played first"),
        field("title", VF_FIELD_STRING_ID, offsetof(VfSaves, title), kN, ""),
        field("note", VF_FIELD_STRING_ID, offsetof(VfSaves, note), kN, "what the game wrote about it"),
        field("saved", VF_FIELD_STRING_ID, offsetof(VfSaves, saved), kN, "local time"),
        field("picture", VF_FIELD_STRING_ID, offsetof(VfSaves, picture), kN, "for <img>; empty: none"),
        field("minutes", VF_FIELD_U32, offsetof(VfSaves, minutes), kN, "of play"),
        field("playable", VF_FIELD_U32, offsetof(VfSaves, playable), kN, "0: the files are damaged"),
        field("backup", VF_FIELD_U32, offsetof(VfSaves, backup), kN, "1: saves.restore can bring it back"),
        field("count", VF_FIELD_U32, offsetof(VfSaves, count), 1, "how many of the rows are used"),
        field("opened", VF_FIELD_STRING_ID, offsetof(VfSaves, opened), 1, "id of the world that is played"),
        field("error", VF_FIELD_STRING_ID, offsetof(VfSaves, error), 1, "of the last saves.*; empty: none"),
        field("changes", VF_FIELD_U32, offsetof(VfSaves, changes), 1, "")};
    VfTypeDesc desc{};
    desc.struct_size = sizeof(VfTypeDesc);
    desc.name = str(VF_RESOURCE_SAVES);
    desc.version = 1;
    desc.flags = VF_TYPE_FLAG_NO_SAVE;
    desc.size = sizeof(VfSaves);
    desc.align = alignof(VfSaves);
    desc.fields = fields;
    desc.field_count = static_cast<u32>(std::size(fields));
    desc.doc =
        str("The worlds of the player, for the screens of a menu (read-only, see saves.list). Not part "
            "of the world.");
    std::string error;
    VF_VERIFY(e.resources.add(desc, nullptr, &e.saves.resource, &error) == VF_OK,
              "core:saves registration failed");
}

const std::string& saves_dir(VfEngine& e) {
    if (e.saves.dir.empty()) {
        e.saves.dir =
            e.window && e.game.loaded() && !e.replay.on()
                ? platform::user_config_dir() + "games/" + e.game.name() + "/saves"
                : e.args.log_dir + "/saves"; // tests and agents leave the worlds of the player alone
        e.saves.dir = platform::path_absolute(e.saves.dir);
    }
    return e.saves.dir;
}

std::vector<SaveInfo> list_saves(VfEngine& e, std::string_view kind) {
    std::vector<SaveInfo> all;
    for (const std::string& id : platform::dir_list_folders(saves_dir(e))) {
        if (!good_id(id)) {
            continue; // backups among them
        }
        SaveInfo s = read_info(saves_dir(e), id);
        if (kind.empty() || s.kind == kind) {
            all.push_back(std::move(s));
        }
    }
    std::ranges::stable_sort(all, [](const SaveInfo& a, const SaveInfo& b) { return a.saved > b.saved; });
    return all;
}

void show_saves(VfEngine& e) {
    VfSaves* s = shown(e);
    if (!s) {
        return;
    }
    const u32 changes = s->changes;
    *s = {};
    s->changes = changes;
    for (const SaveInfo& i : list_saves(e, e.saves.kind)) {
        if (s->count == VF_SAVES_SHOWN) {
            break;
        }
        const u32 k = s->count++;
        s->id[k] = strings::intern(i.id);
        s->title[k] = strings::intern(i.title);
        s->note[k] = strings::intern(i.note);
        s->saved[k] = strings::intern(i.saved);
        // Another name for another picture: the interface keeps those it has read.
        s->picture[k] = i.picture ? strings::intern(std::format("save:{}@{}", i.id, i.saved)) : 0;
        s->minutes[k] = static_cast<u32>(i.minutes);
        s->playable[k] = i.playable ? 1 : 0;
        s->backup[k] = i.backup ? 1 : 0;
    }
    show_state(e);
}

VfResult new_save(VfEngine& e, std::string_view title, std::string_view kind, std::string_view note,
                  std::string* id, std::string* error) {
    poll_world_save(e, true);
    const std::string root = saves_dir(e);
    for (u32 n = 1; id->empty(); ++n) {
        const std::string name = std::format("world_{}", n);
        if (!platform::dir_exists(root + "/" + name) &&
            !platform::dir_exists(root + "/" + name + std::string(kBackup))) {
            *id = name;
        }
    }
    if (!e.replay.on()) { // it goes on as if the files were there
        const std::string dir = root + "/" + *id;
        SaveInfo s;
        s.title = title;
        s.kind = kind;
        s.note = note;
        s.created = s.saved = platform::local_time_text();
        if (!platform::dir_create_all(dir)) {
            *error = std::format("cannot create {}: {}", dir, platform::last_error_message());
            return VF_ERR_UNKNOWN;
        }
        write_info(dir, s);
        if (const VfResult r = start_world_save(e, dir, false, true, error); r != VF_OK) {
            return r;
        }
    }
    e.saves.opened = *id;
    return VF_OK;
}

VfResult open_save(VfEngine& e, std::string_view id, std::string* error) {
    std::string dir;
    if (const VfResult r = known(e, id, false, &dir, error); r != VF_OK) {
        return r;
    }
    LoadReport report;
    // A component or a channel that the game lost must not keep the player out of the world.
    if (const VfResult r = load_world(e, dir, true, &report, error); r != VF_OK) {
        return r;
    }
    if (!e.replay.on()) {
        back_up(dir);
    }
    return VF_OK;
}

VfResult rename_save(VfEngine& e, std::string_view id, std::string_view title, std::string* error) {
    std::string dir;
    if (const VfResult r = known(e, id, false, &dir, error); r != VF_OK) {
        return r;
    }
    SaveInfo s = read_info(saves_dir(e), std::string(id));
    s.title = title;
    write_info(dir, s);
    return VF_OK;
}

VfResult delete_save(VfEngine& e, std::string_view id, std::string* error) {
    std::string dir;
    if (const VfResult r = known(e, id, true, &dir, error); r != VF_OK) {
        return r;
    }
    return remove_save(dir, error) && remove_save(dir + std::string(kBackup), error) ? VF_OK : VF_ERR_UNKNOWN;
}

VfResult restore_save(VfEngine& e, std::string_view id, std::string* error) {
    std::string dir;
    if (const VfResult r = known(e, id, true, &dir, error); r != VF_OK) {
        return r;
    }
    const std::string backup = dir + std::string(kBackup), aside = dir + ".aside";
    if (!platform::file_exists(backup + "/" + std::string(world::kSaveManifest))) {
        *error = std::format("the world '{}' has no backup", id);
        return VF_ERR_NOT_FOUND;
    }
    if (!platform::dir_move(dir, aside)) {
        *error = std::format("cannot move {}: {}", dir, platform::last_error_message());
        return VF_ERR_UNKNOWN;
    }
    if (!platform::dir_move(backup, dir)) {
        *error = std::format("cannot move {}: {}", backup, platform::last_error_message());
        (void)platform::dir_move(aside, dir);
        return VF_ERR_UNKNOWN;
    }
    if (!platform::dir_move(aside, backup)) {
        VF_WARN("world", "{} stays there: {}", aside, platform::last_error_message());
    }
    return VF_OK;
}

void save_opened(VfEngine& e, std::string_view dir) {
    e.saves.opened = dir.empty() ? std::string() : id_of(e, dir);
    e.saves.picture.clear();
    show_state(e);
}

void save_begins(VfEngine& e, std::string_view dir) {
    e.saves.picture.clear();
    if (!e.renderer || !e.renderer->ready() || !e.view.world || id_of(e, dir).empty()) {
        return;
    }
    render::Scene scene = viewport_scene(e);
    scene.grid = false;
    std::vector<u8> rgba;
    std::string error;
    if (!e.renderer->render_offscreen(scene, kPictureWidth, kPictureHeight, &rgba, &error)) {
        VF_WARN("world", "no picture of the world: {}", error);
        return;
    }
    model::Image image;
    image.width = kPictureWidth;
    image.height = kPictureHeight;
    image.pixels.resize(usize{kPictureWidth} * kPictureHeight);
    for (usize i = 0; i < image.pixels.size(); ++i) {
        image.pixels[i] = model::pack_rgba(rgba[4 * i], rgba[4 * i + 1], rgba[4 * i + 2], 255);
    }
    e.saves.picture = model::encode_png(image);
}

void save_written(VfEngine& e, std::string_view dir, u64 tick) {
    const std::string id = id_of(e, dir);
    if (id.empty()) {
        return;
    }
    std::string error;
    if (!e.saves.picture.empty() &&
        !platform::file_write_atomic(std::string(dir) + "/picture.png", e.saves.picture, &error)) {
        VF_WARN("world", "{}", error);
    }
    e.saves.picture.clear();
    SaveInfo s = read_info(saves_dir(e), id);
    s.saved = platform::local_time_text();
    s.minutes = tick / (u64{e.args.tick_rate} * 60);
    write_info(std::string(dir), s);
    show_saves(e);
}

} // namespace vf

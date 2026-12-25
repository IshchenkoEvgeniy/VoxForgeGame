// Sounds: audio.* (docs/architecture/12-audio.md; ADR-077).
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"
#include "core/strings.h"
#include "platform/audio.h"

#include <cmath>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

using params::check_keys;

bool number(yyjson_val* p, const char* key, f32 min, f32 max, f32* to, std::string* error) {
    yyjson_val* v = params::get(p, key);
    if (!v) {
        return true;
    }
    const f64 x = yyjson_is_num(v) ? yyjson_get_num(v) : NAN;
    if (!(x >= static_cast<f64>(min) && x <= static_cast<f64>(max))) {
        *error = std::format("'{}' must be a number {}..{}", key, min, max);
        return false;
    }
    *to = static_cast<f32>(x);
    return true;
}

void put(JsonWriter& out, const char* key, f32 v) {
    out.key(key);
    out.f64(std::round(static_cast<f64>(v) * 1e4) / 1e4);
}

void write_played(JsonWriter& out, const PlayedSound& s) {
    out.begin_object();
    out.key("number");
    out.u64(s.number);
    out.key("tick");
    out.u64(s.tick);
    out.key("sound");
    out.string(s.sound);
    out.key("file");
    out.string(s.file);
    if (s.at != 0) {
        out.key("at");
        out.u64(s.at);
    }
    if (s.placed) {
        out.key("pos");
        out.begin_array();
        for (const f64 x : s.pos) {
            out.f64(std::round(x * 1e3) / 1e3);
        }
        out.end_array();
        if (s.distance >= 0) {
            put(out, "distance", s.distance);
        }
    }
    out.key("heard");
    out.boolean(s.volume > 0);
    put(out, "volume", s.volume);
    put(out, "pitch", s.pitch);
    if (s.placed) {
        put(out, "muffle", s.muffle);
    }
    out.end_object();
}

VfResult audio_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    out.begin_object();
    out.key("sounds");
    out.begin_array();
    for (const auto& [name, d] : e.sounds.defs) {
        out.begin_object();
        out.key("name");
        out.string(name);
        out.key("group");
        out.string(audio::kGroupNames[static_cast<usize>(d.group)]);
        out.key("loop");
        out.boolean(d.loop);
        put(out, "volume", d.volume);
        put(out, "pitch", d.pitch);
        put(out, "vary", d.vary);
        put(out, "range", d.range);
        out.key("files");
        out.begin_array();
        for (usize i = 0; i < d.files.size(); ++i) {
            out.begin_object();
            out.key("name");
            out.string(d.files[i]);
            put(out, "seconds", d.clips[i]->seconds());
            out.key("streamed"); // decoded while it plays
            out.boolean(!d.clips[i]->packed.empty());
            out.key("channels");
            out.u64(d.clips[i]->channels);
            out.end_object();
        }
        out.end_array();
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult audio_play(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    VfSound s{};
    s.volume = s.pitch = 1;
    std::string_view name;
    u64 at = 0;
    if (!check_keys(p, {"sound", "pos", "at", "volume", "pitch"}, error) ||
        !params::get_str(p, "sound", &name, error, true) ||
        !params::get_u64(p, "at", 0, 0, ~u64{0}, &at, error) ||
        !number(p, "volume", 0, 4, &s.volume, error) || !number(p, "pitch", 0.1f, 10, &s.pitch, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (yyjson_val* v = params::get(p, "pos")) {
        f64 xyz[3] = {};
        bool ok = yyjson_is_arr(v) && yyjson_arr_size(v) == 3;
        for (usize i = 0; ok && i < 3; ++i) {
            yyjson_val* n = yyjson_arr_get(v, i);
            ok = yyjson_is_num(n) && std::abs(yyjson_get_num(n)) < 1e9;
            xyz[i] = ok ? yyjson_get_num(n) : 0;
        }
        if (!ok) {
            *error = "'pos' must be [x, y, z]";
            return VF_ERR_INVALID_ARG;
        }
        s.pos = {xyz[0], xyz[1], xyz[2]};
    }
    if (!e.sounds.defs.contains(name)) { // unknown names are not kept
        *error = std::format("no sound '{}' (see audio.list)", name);
        return VF_ERR_NOT_FOUND;
    }
    s.at = at;
    s.sound = strings::intern(name);
    if (!play_sound(e, s, error, at == 0 && !params::get(p, "pos"))) {
        return VF_ERR_INVALID_ARG;
    }
    write_played(out, e.sounds.log.back());
    return VF_OK;
}

VfResult audio_log(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    u64 since = 0, limit = 0;
    std::string_view sound;
    if (!check_keys(p, {"sound", "since", "limit"}, error) ||
        !params::get_str(p, "sound", &sound, error, false) ||
        !params::get_u64(p, "since", 0, 0, ~u64{0}, &since, error) ||
        !params::get_u64(p, "limit", 50, 1, SoundRuntime::kLog, &limit, error)) {
        return VF_ERR_INVALID_ARG;
    }
    std::vector<const PlayedSound*> found;
    std::map<std::string_view, u64> counts;
    for (const PlayedSound& s : e.sounds.log) {
        if (s.number > since && (sound.empty() || s.sound == sound)) {
            found.push_back(&s);
            ++counts[s.sound];
        }
    }
    out.begin_object();
    out.key("played");
    out.u64(e.sounds.played);
    out.key("count");
    out.u64(found.size());
    out.key("by_sound");
    out.begin_object();
    for (const auto& [name, n] : counts) {
        out.key(name);
        out.u64(n);
    }
    out.end_object();
    out.key("sounds");
    out.begin_array();
    for (usize i = found.size() - std::min<usize>(found.size(), limit); i < found.size(); ++i) {
        write_played(out, *found[i]);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

void write_volumes(const VfEngine& e, JsonWriter& out) {
    put(out, "master", e.sounds.master);
    for (usize i = 0; i < std::size(e.sounds.volumes); ++i) {
        put(out, audio::kGroupNames[i], e.sounds.volumes[i]);
    }
}

VfResult audio_status(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    SoundRuntime& r = e.sounds;
    out.begin_object();
    out.key("device");
    if (r.out) {
        out.string(platform::audio_device(r.out));
        platform::audio_lock(r.out);
        const u32 voices = r.mixer.count();
        const f32 peak = r.mixer.take_peak();
        platform::audio_unlock(r.out);
        out.key("voices");
        out.u64(voices);
        put(out, "peak", peak);
    } else {
        out.null();
    }
    out.key("emitters");
    out.u64(r.emitting.size());
    audio::Room room;
    bool under_water = false;
    if (room_around(e, &room, &under_water)) {
        put(out, "echo", room.echo);
        put(out, "room", room.size);
        out.key("under_water");
        out.boolean(under_water);
    }
    out.key("played");
    out.u64(r.played);
    write_volumes(e, out);
    out.end_object();
    return VF_OK;
}

VfResult audio_settings(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    SoundRuntime& r = e.sounds;
    f32 master = r.master, v[4] = {r.volumes[0], r.volumes[1], r.volumes[2], r.volumes[3]};
    static_assert(std::size(v) == std::size(audio::kGroupNames));
    if (!check_keys(p, {"master", "effects", "ambient", "music", "ui"}, error) ||
        !number(p, "master", 0, 1, &master, error)) {
        return VF_ERR_INVALID_ARG;
    }
    for (usize i = 0; i < std::size(v); ++i) {
        if (!number(p, audio::kGroupNames[i], 0, 1, &v[i], error)) {
            return VF_ERR_INVALID_ARG;
        }
    }
    r.master = master;
    std::copy(std::begin(v), std::end(v), r.volumes);
    apply_sound_settings(e);
    out.begin_object();
    write_volumes(e, out);
    out.end_object();
    return VF_OK;
}

VfResult audio_stop(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    stop_sounds(e);
    out.begin_object();
    out.key("ok");
    out.boolean(true);
    out.end_object();
    return VF_OK;
}

} // namespace

void register_audio_commands(VfEngine& e) {
    constexpr const char* kNone = R"({"type":"object","properties":{},"additionalProperties":false})";
    const NativeCommandDesc list[] = {
        {"audio.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Sounds of the content packs (<pack>/sounds/*.toml): files, group, volume, pitch, vary (of the "
         "pitch, "
         "both ways), range (metres to silence; 0: heard everywhere), loop.",
         kNone, audio_list},
        {"audio.play", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Plays a sound once, as the event core:sound does: at pos, or along with the entity 'at' (pos "
         "counts "
         "from it). Without both: right at the ears, to listen to it. Returns what audio.log keeps. Loops "
         "belong to entities: core:emitter.",
         R"({"type":"object","properties":{"sound":{"type":"string"},"pos":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"at":{"type":"integer","minimum":0},"volume":{"type":"number","minimum":0,"maximum":4},"pitch":{"type":"number","minimum":0.1,"maximum":10}},"required":["sound"],"additionalProperties":false})",
         audio_play},
        {"audio.log", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Which sounds have played, the newest last (512 are kept; works headless, too): number, tick, file, "
         "pos, distance to the listener, volume there, heard. The listener is the entity that view.world "
         "follows, else the camera of the world. since: only after this number; by_sound counts all found.",
         R"({"type":"object","properties":{"sound":{"type":"string"},"since":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1,"maximum":512,"default":50}},"additionalProperties":false})",
         audio_log},
        {"audio.status", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "The sound card (null: headless, --no-sound or none), playing voices, the loudest value since the "
         "last "
         "call (peak, 0..1), volumes.",
         kNone, audio_status},
        {"audio.settings", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Volumes of the player, 0..1: master and the groups effects, ambient, music, ui. Without params "
         "returns "
         "the current ones.",
         R"({"type":"object","properties":{"master":{"type":"number","minimum":0,"maximum":1},"effects":{"type":"number","minimum":0,"maximum":1},"ambient":{"type":"number","minimum":0,"maximum":1},"music":{"type":"number","minimum":0,"maximum":1},"ui":{"type":"number","minimum":0,"maximum":1}},"additionalProperties":false})",
         audio_settings},
        {"audio.stop", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Everything that plays fades out. Loops of core:emitter begin again.", kNone, audio_stop},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf

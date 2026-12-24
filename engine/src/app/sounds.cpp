#include "app/sounds.h"

#include "app/engine.h"
#include "core/log.h"
#include "core/profiler.h"
#include "core/strings.h"
#include "platform/audio.h"
#include "platform/platform.h"
#include "world/voxel_content.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <toml++/toml.hpp>

namespace vf {
namespace {

constexpr usize kMaxWav = usize{64} << 20;
constexpr f32 kMaxRange = 256;

struct Locked { // the mixer belongs to this thread while it lives
    explicit Locked(platform::AudioOut* o) : out(o) {
        if (out) {
            platform::audio_lock(out);
        }
    }
    ~Locked() {
        if (out) {
            platform::audio_unlock(out);
        }
    }
    Locked(const Locked&) = delete;
    Locked& operator=(const Locked&) = delete;
    platform::AudioOut* out;
};

u64 scatter(u64 x) { // splitmix64
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

bool read_def(const world::ContentPack& pack, const toml::table& t, SoundDef* d, std::string* why) {
    const auto number = [&](const char* key, f32 min, f32 max, f32* to) {
        const toml::node* n = t.get(key);
        if (!n) {
            return true;
        }
        const f64 x = n->is_number() ? n->value_or(-1.0) : -1.0;
        if (!(x >= static_cast<f64>(min) && x <= static_cast<f64>(max))) {
            *why = std::format("needs '{}' as a number {}..{}", key, min, max);
            return false;
        }
        *to = static_cast<f32>(x);
        return true;
    };
    constexpr std::string_view kKeys[] = {"files", "group", "volume", "pitch", "vary", "range", "loop"};
    for (const auto& [key, unused] : t) {
        if (std::ranges::find(kKeys, key.str()) == std::end(kKeys)) {
            *why = std::format(
                "has an unknown key '{}' (known: files, group, volume, pitch, vary, range, loop)", key.str());
            return false;
        }
    }
    if (!number("volume", 0, 1, &d->volume) || !number("pitch", 0.1f, 10, &d->pitch) ||
        !number("vary", 0, 0.5f, &d->vary) || !number("range", 0, kMaxRange, &d->range)) {
        return false;
    }
    if (d->range > 0 && d->range <= 1) {
        *why = "needs a 'range' above 1 metre, or 0: heard everywhere";
        return false;
    }
    if (const toml::node* n = t.get("loop")) {
        if (!n->is_boolean()) {
            *why = "needs 'loop' as true or false";
            return false;
        }
        d->loop = n->value_or(false);
    }
    if (const toml::node* n = t.get("group")) {
        const std::string name = n->value_or(std::string());
        const auto* it = std::ranges::find(audio::kGroupNames, std::string_view(name),
                                           [](const char* s) { return std::string_view(s); });
        if (it == std::end(audio::kGroupNames)) {
            *why = "needs 'group' as \"effects\", \"ambient\", \"music\" or \"ui\"";
            return false;
        }
        d->group = static_cast<audio::Group>(it - std::begin(audio::kGroupNames));
    }
    const toml::array* files = t.get_as<toml::array>("files");
    if (!files || files->empty()) {
        *why = "needs 'files': names of .wav files next to it, without the extension";
        return false;
    }
    for (const toml::node& n : *files) {
        const std::string file = n.value_or(std::string());
        if (!world::is_voxel_identifier(file)) {
            *why = std::format("has a file '{}': a name may hold a-z, 0-9 and _, without .wav", file);
            return false;
        }
        const std::string path = std::format("{}/sounds/{}.wav", pack.dir, file);
        std::string bytes, error;
        auto clip = std::make_shared<audio::Clip>();
        if (!platform::file_read_all(path, &bytes, kMaxWav, &error) ||
            !platform::audio_decode_wav(bytes, audio::kRate, &clip->samples, &clip->channels, &error)) {
            *why = std::format("cannot read {}: {}", path, error);
            return false;
        }
        if (clip->samples.empty()) {
            *why = std::format("has an empty file {}", path);
            return false;
        }
        d->files.push_back(file);
        d->clips.push_back(std::move(clip));
    }
    return true;
}

const VfTransform* place_of(const VfEngine& e, VfEntity id) {
    return id != 0 && e.world.alive(id)
               ? static_cast<const VfTransform*>(e.world.get(id, *e.world.component(e.entities.transform)))
               : nullptr;
}

// The followed entity hears, also when the camera is behind it; without one the camera does.
audio::Listener ears(const VfEngine& e) {
    audio::Listener l;
    if (e.entities.transform == 0) {
        return l;
    }
    if (const VfTransform* t = place_of(e, e.view.follow)) {
        const auto* look =
            static_cast<const VfLook*>(e.world.get(e.view.follow, *e.world.component(e.entities.look)));
        const f32 yaw = (look ? look->yaw : t->rot.y) * 3.14159265f / 180.0f;
        l.present = true;
        l.pos[0] = t->pos.x;
        l.pos[1] = t->pos.y + static_cast<f64>(look ? look->eye : 0.0f);
        l.pos[2] = t->pos.z;
        l.right[0] = -std::cos(yaw);
        l.right[2] = std::sin(yaw);
    } else if (e.view.world) {
        const render::Vec3 eye = e.view.camera.eye(), ahead = e.view.camera.forward();
        const f32 flat = std::hypot(ahead.x, ahead.z);
        l.present = true;
        l.pos[0] = static_cast<f64>(eye.x);
        l.pos[1] = static_cast<f64>(eye.y);
        l.pos[2] = static_cast<f64>(eye.z);
        if (flat > 1e-4f) {
            l.right[0] = -ahead.z / flat;
            l.right[2] = ahead.x / flat;
        }
    }
    return l;
}

f32 distance_to(const audio::Listener& l, const f64 pos[3]) {
    return static_cast<f32>(std::hypot(pos[0] - l.pos[0], pos[1] - l.pos[1], pos[2] - l.pos[2]));
}

SoundDef* find_def(VfEngine& e, VfStringId id) {
    const auto it = e.sounds.defs.find(strings::get(id));
    return it == e.sounds.defs.end() ? nullptr : &it->second;
}

audio::Voice voice_of(const SoundDef& d, usize file, const f64 pos[3], f32 volume, f32 pitch) {
    audio::Voice v;
    v.clip = d.clips[file];
    std::copy(pos, pos + 3, v.pos);
    v.range = d.range;
    v.volume = std::clamp(volume, 0.0f, 4.0f) * d.volume;
    v.pitch = std::clamp(pitch * d.pitch, 0.05f, 20.0f);
    v.group = d.group;
    v.loop = d.loop;
    return v;
}

void update_emitters(VfEngine& e, const audio::Listener& l) {
    SoundRuntime& r = e.sounds;
    std::map<VfEntity, SoundRuntime::Emitting> now;
    e.world.query_each(e.entities.q_emitters, [&](const VfEntity* ids, u32 count, void* const* columns) {
        const auto* emitters = static_cast<const VfEmitter*>(columns[0]);
        const auto* places = static_cast<const VfTransform*>(columns[1]);
        for (u32 i = 0; i < count; ++i) {
            const SoundDef* d = find_def(e, emitters[i].sound);
            if (!d || !d->loop || !(emitters[i].volume > 0) || (d->range > 0 && !places)) {
                continue;
            }
            const f64 pos[3] = {places ? places[i].pos.x : 0, places ? places[i].pos.y : 0,
                                places ? places[i].pos.z : 0};
            if (d->range > 0 && !(l.present && distance_to(l, pos) < d->range)) {
                continue;
            }
            SoundRuntime::Emitting mine{0, emitters[i].sound};
            const auto was = r.emitting.find(ids[i]);
            const audio::Voice v = voice_of(*d, 0, pos, emitters[i].volume, emitters[i].pitch);
            if (was != r.emitting.end() && was->second.sound == mine.sound &&
                r.mixer.playing(was->second.voice)) {
                mine.voice = was->second.voice;
                r.mixer.change(mine.voice, v.pos, v.volume, v.pitch);
                r.emitting.erase(was);
            } else {
                mine.voice = r.mixer.play(v);
            }
            if (mine.voice != 0) {
                now.emplace(ids[i], mine);
            }
        }
    });
    for (const auto& [id, gone] : r.emitting) {
        r.mixer.stop(gone.voice);
    }
    r.emitting = std::move(now);
}

} // namespace

bool load_sounds(VfEngine& e, std::string* error) {
    std::map<std::string, SoundDef, std::less<>> defs;
    for (const std::string& dir : e.args.content) {
        world::ContentPack pack;
        std::vector<world::ContentFile> files;
        if (!world::read_pack_manifest(dir, &pack, error) ||
            !world::read_content_folder(dir + "/sounds/", &files, error)) {
            return false;
        }
        const toml::parse_result manifest = toml::parse(pack.manifest.text, pack.manifest.path);
        const std::string pack_name =
            manifest ? manifest.table()["name"].value_or(std::string()) : std::string();
        for (const world::ContentFile& f : files) {
            const toml::parse_result parsed = toml::parse(f.text, f.path);
            if (!parsed) {
                *error = std::format("{}:{}: {}", f.path, parsed.error().source().begin.line,
                                     parsed.error().description());
                return false;
            }
            for (const auto& [key, node] : parsed.table()) {
                SoundDef d;
                d.name = std::format("{}:{}", pack_name, key.str());
                std::string why;
                const toml::table* t = node.as_table();
                if (!world::is_voxel_identifier(key.str()) || !t) {
                    why = "must be a table [name] with files, the name of a-z, 0-9 and _";
                } else if (read_def(pack, *t, &d, &why) && !defs.emplace(d.name, d).second) {
                    why = "is there twice";
                }
                if (!why.empty()) {
                    *error = std::format("{}:{}: '{}' {}", f.path, key.source().begin.line, key.str(), why);
                    return false;
                }
            }
        }
    }
    e.sounds.defs = std::move(defs);
    e.sounds.warned.clear();
    stop_sounds(e); // emitters take the new files
    return true;
}

void open_sound(VfEngine& e) {
    std::string error;
    e.sounds.out = platform::audio_open(
        [](f32* stereo, u32 frames, void* user) { static_cast<audio::Mixer*>(user)->mix(stereo, frames); },
        &e.sounds.mixer, &error);
    if (e.sounds.out) {
        VF_INFO("audio", "sound: {}", platform::audio_device(e.sounds.out));
    } else {
        VF_WARN("audio", "no sound: {}", error);
    }
}

void close_sound(VfEngine& e) {
    platform::audio_close(e.sounds.out);
    e.sounds.out = nullptr;
}

void apply_sound_settings(VfEngine& e) {
    const Locked lock(e.sounds.out);
    audio::Mixer& m = e.sounds.mixer;
    const auto curve = [](f32 v) { return v * v; }; // the ear hears half of a slider as half as loud
    m.set_master(curve(e.sounds.master));
    for (usize i = 0; i < std::size(e.sounds.volumes); ++i) {
        m.set_volume(static_cast<audio::Group>(i), curve(e.sounds.volumes[i]));
    }
    m.set_listener(audio::Listener(m.listener()));
}

void stop_sounds(VfEngine& e) {
    const Locked lock(e.sounds.out);
    e.sounds.mixer.stop_all();
    e.sounds.carried.clear();
    e.sounds.emitting.clear();
}

void forget_sounds(VfEngine& e) {
    stop_sounds(e);
    e.sounds.heard_until = e.events.generation();
}

bool play_sound(VfEngine& e, const VfSound& s, std::string* error, bool at_ears) {
    SoundRuntime& r = e.sounds;
    SoundDef* d = find_def(e, s.sound);
    if (!d) {
        *error = std::format("no sound '{}' (see audio.list)", strings::get(s.sound));
        return false;
    }
    if (d->loop) {
        *error = std::format("'{}' is a loop: it plays while an entity has it in core:emitter", d->name);
        return false;
    }
    PlayedSound p;
    p.pos[0] = s.pos.x;
    p.pos[1] = s.pos.y;
    p.pos[2] = s.pos.z;
    if (s.at != 0) {
        const VfTransform* t = place_of(e, s.at);
        if (!t) {
            *error = std::format("entity {} is not there or has no core:transform", s.at);
            return false;
        }
        p.pos[0] += t->pos.x;
        p.pos[1] += t->pos.y;
        p.pos[2] += t->pos.z;
    }
    const u64 dice = scatter(r.played);
    const u32 n = static_cast<u32>(d->clips.size());
    u32 file = n == 1 ? 0 : static_cast<u32>(dice % (d->last < n ? n - 1 : n));
    file += n > 1 && d->last < n && file >= d->last ? 1u : 0u;
    d->last = file;
    const f32 part = static_cast<f32>(scatter(dice) >> 40) / static_cast<f32>(1u << 24); // 0..1
    audio::Voice v = voice_of(*d, file, p.pos, s.volume, s.pitch * (1 + d->vary * (part * 2 - 1)));
    v.range = at_ears ? 0 : v.range;
    const audio::Listener l = ears(e);
    p.number = ++r.played;
    p.tick = e.tick;
    p.sound = d->name;
    p.file = d->files[file];
    p.placed = v.range > 0;
    p.at = s.at;
    p.pitch = v.pitch;
    p.volume = v.volume;
    if (p.placed) {
        p.distance = l.present ? distance_to(l, p.pos) : -1.0f;
        p.volume *= l.present ? audio::loudness(p.distance, v.range) : 0.0f;
    }
    const f32 volume = p.volume;
    r.log.push_back(std::move(p));
    if (r.log.size() > SoundRuntime::kLog) {
        r.log.pop_front();
    }
    if (!r.out || !(volume > 0)) {
        return true;
    }
    const Locked lock(r.out);
    r.mixer.set_listener(l);
    const u32 voice = r.mixer.play(v);
    if (voice != 0 && s.at != 0 && v.range > 0) {
        r.carried.push_back({voice, s.at, {s.pos.x, s.pos.y, s.pos.z}, v.volume, v.pitch});
    }
    return true;
}

void hear_events(VfEngine& e) {
    const EventChannel* c = e.events.get(e.entities.sound);
    if (!c) {
        return;
    }
    u32 n = 0;
    const auto* sounds = reinterpret_cast<const VfSound*>(e.events.read(*c, e.sounds.heard_until, &n));
    e.sounds.heard_until = e.events.generation();
    for (u32 i = 0; i < n; ++i) {
        std::string error;
        if (sounds[i].sound == 0 || play_sound(e, sounds[i], &error)) {
            continue;
        }
        const SoundDef* d = find_def(e, sounds[i].sound);
        if ((!d || d->loop) &&
            e.sounds.warned.insert(sounds[i].sound).second) { // the entity may just be gone
            VF_WARN("audio", "core:sound: {}", error);
        }
    }
}

void update_sounds(VfEngine& e) {
    hear_events(e);
    SoundRuntime& r = e.sounds;
    if (!r.out) {
        return;
    }
    VF_PROFILE_SCOPE("sounds");
    const audio::Listener l = ears(e);
    const Locked lock(r.out);
    r.mixer.release_finished();
    std::erase_if(r.carried, [&](const SoundRuntime::Carried& c) {
        const VfTransform* t = place_of(e, c.at);
        if (t && r.mixer.playing(c.voice)) {
            const f64 pos[3] = {t->pos.x + c.offset[0], t->pos.y + c.offset[1], t->pos.z + c.offset[2]};
            r.mixer.change(c.voice, pos, c.volume, c.pitch);
            return false;
        }
        return true; // its entity is gone: the sound ends where it is
    });
    update_emitters(e, l);
    r.mixer.set_listener(l);
}

} // namespace vf

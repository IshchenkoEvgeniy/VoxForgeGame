#include "app/sounds.h"

#include "app/engine.h"
#include "core/log.h"
#include "core/profiler.h"
#include "core/strings.h"
#include "platform/audio.h"
#include "platform/platform.h"
#include "world/voxel_content.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <toml++/toml.hpp>

namespace vf {
namespace {

constexpr usize kMaxWav = usize{64} << 20;
constexpr f32 kMaxRange = 256;
constexpr f32 kStreamFrom = 10; // seconds: longer .ogg files are decoded while they play
constexpr u32 kRoomEvery = 15;  // frames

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

bool read_clip(const std::string& path, bool packed, audio::Clip* clip, std::string* error) {
    std::string bytes;
    if (!platform::file_read_all(path, &bytes, kMaxWav, error)) {
        return false;
    }
    if (!packed) {
        return platform::audio_decode_wav(bytes, audio::kRate, &clip->samples, &clip->channels, error);
    }
    platform::OggInfo info;
    platform::OggFile* ogg = platform::ogg_open(bytes, &info, error);
    if (!ogg) {
        return false;
    }
    platform::ogg_close(ogg);
    if (static_cast<f32>(info.frames) <= kStreamFrom * static_cast<f32>(info.rate)) {
        return platform::audio_decode_ogg(bytes, audio::kRate, &clip->samples, &clip->channels, error);
    }
    clip->packed = std::move(bytes);
    clip->packed_rate = info.rate;
    clip->packed_frames = info.frames;
    clip->channels = info.channels;
    return true;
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
        *why = "needs 'files': names of .wav or .ogg files next to it, without the extension";
        return false;
    }
    for (const toml::node& n : *files) {
        const std::string file = n.value_or(std::string());
        if (!world::is_voxel_identifier(file)) {
            *why = std::format("has a file '{}': a name may hold a-z, 0-9 and _, without .wav or .ogg", file);
            return false;
        }
        const std::string wav = std::format("{}/sounds/{}.wav", pack.dir, file);
        const std::string ogg = std::format("{}/sounds/{}.ogg", pack.dir, file);
        const bool packed = platform::file_exists(ogg);
        if (packed && platform::file_exists(wav)) {
            *why = std::format("has a file '{}' both as .wav and as .ogg", file);
            return false;
        }
        const std::string& path = packed ? ogg : wav;
        std::string error;
        auto clip = std::make_shared<audio::Clip>();
        if (!read_clip(path, packed, clip.get(), &error)) {
            *why = std::format("cannot read {}: {}", path, error);
            return false;
        }
        if (clip->samples.empty() && clip->packed.empty()) {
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

// ---- Walls and rooms. Presentation: only the loaded chunks are looked at.

world::VoxelState block_at(const VfEngine& e, const f64 p[3]) {
    u32 state = 0;
    const IVec3 cell{static_cast<i32>(std::floor(p[0])), static_cast<i32>(std::floor(p[1])),
                     static_cast<i32>(std::floor(p[2]))};
    return e.voxels.world.get(cell, world::kBlocks, &state) ? static_cast<world::VoxelState>(state)
                                                            : world::kAir;
}

// How much of a sound the blocks between it and the ears take, 0..1. The blocks both are in do not count:
// a furnace sounds from its middle.
f32 walls_between(const VfEngine& e, const audio::Listener& l, const f64 from[3]) {
    const f64 way[3] = {from[0] - l.pos[0], from[1] - l.pos[1], from[2] - l.pos[2]};
    const f64 length = std::hypot(way[0], way[1], way[2]);
    if (!l.present || !(length > 1) || !(length < static_cast<f64>(kMaxRange))) {
        return 0;
    }
    constexpr f64 kSteps = 64;
    const f64 step = std::max(0.5, length / kSteps);
    const auto cell = [](const f64 p[3]) {
        return IVec3{static_cast<i32>(std::floor(p[0])), static_cast<i32>(std::floor(p[1])),
                     static_cast<i32>(std::floor(p[2]))};
    };
    const IVec3 source = cell(from), ears_in = cell(l.pos);
    IVec3 last = ears_in;
    f32 through = 1;
    for (f64 at = step; at < length && through > 0.05f; at += step) {
        const f64 p[3] = {l.pos[0] + way[0] * at / length, l.pos[1] + way[1] * at / length,
                          l.pos[2] + way[2] * at / length};
        const IVec3 c = cell(p);
        if (c == last || c == source || c == ears_in) {
            continue;
        }
        last = c;
        const u8 flags = e.voxels.registry.flags(block_at(e, p));
        if ((flags & world::kVoxelSolid) != 0) {
            through *= (flags & world::kVoxelFullCube) != 0 ? 0.6f : 0.85f;
        }
    }
    return 1 - through;
}

f32 first_walls(VfEngine& e, const audio::Listener& l, const f64 from[3]) {
    if (e.sounds.checks_left == 0) {
        return 0;
    }
    --e.sounds.checks_left;
    return walls_between(e, l, from);
}

// The ears, and whether they are under water.
audio::Listener ears_in_world(const VfEngine& e) {
    audio::Listener l = ears(e);
    l.under_water = l.present && (e.voxels.registry.flags(block_at(e, l.pos)) & world::kVoxelFluid) != 0;
    return l;
}

} // namespace

// ---- Long files.

struct SoundRuntime::Playback {
    std::shared_ptr<const audio::Clip> clip; // the file: the decoder reads from it
    std::shared_ptr<audio::Stream> stream;
    platform::OggFile* ogg = nullptr;
    std::vector<f32> piece;
    u32 voice = 0;
    bool repeat = false;
    std::atomic<bool> busy{false}; // a job has it

    Playback() = default;
    ~Playback() { platform::ogg_close(ogg); }
    Playback(const Playback&) = delete;
    Playback& operator=(const Playback&) = delete;
};

SoundRuntime::SoundRuntime() = default;
SoundRuntime::~SoundRuntime() = default;

namespace {

void decode_ahead(void* user) { // a job
    auto& p = *static_cast<SoundRuntime::Playback*>(user);
    constexpr u32 kPiece = 4096;
    if (!p.ogg) {
        platform::OggInfo info;
        std::string error;
        p.ogg = platform::ogg_open(p.clip->packed, &info, &error); // it was fine when the pack was read
        p.piece.resize(usize{kPiece} * p.stream->channels);
    }
    bool rewound = false;
    while (p.ogg && !p.stream->ended() && p.stream->room() >= kPiece) {
        const u32 n = platform::ogg_read(p.ogg, p.piece.data(), kPiece);
        p.stream->write(p.piece.data(), n);
        if (n == kPiece) {
            rewound = false;
        } else if (p.repeat && !(rewound && n == 0)) {
            platform::ogg_rewind(p.ogg); // the next piece follows without a gap
            rewound = true;
        } else {
            p.stream->end();
        }
    }
    if (!p.ogg) {
        p.stream->end();
    }
    p.busy.store(false, std::memory_order_release);
}

void fill(VfEngine& e, SoundRuntime::Playback& p) {
    if (!p.busy.load(std::memory_order_acquire) && !p.stream->ended() &&
        p.stream->room() >= audio::Stream::kFrames / 4) {
        p.busy.store(true, std::memory_order_relaxed);
        (void)e.jobs.spawn(VF_PRIORITY_HIGH, decode_ahead, &p);
    }
}

// Mixer::play, also for files that are decoded on the way. The output is locked.
u32 start_voice(VfEngine& e, audio::Voice v) {
    if (v.clip->packed.empty()) {
        return e.sounds.mixer.play(v);
    }
    auto p = std::make_unique<SoundRuntime::Playback>();
    p->clip = v.clip;
    p->stream = std::make_shared<audio::Stream>(v.clip->channels, v.clip->packed_rate);
    p->repeat = v.loop;
    v.stream = p->stream;
    v.clip = nullptr;
    const u32 voice = p->voice = e.sounds.mixer.play(v);
    if (voice != 0) {
        fill(e, *p);
        e.sounds.playbacks.push_back(std::move(p));
    }
    return voice;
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
                audio::Voice begins = v;
                begins.muffle = d->range > 0 ? first_walls(e, l, pos) : 0.0f;
                mine.voice = start_voice(e, begins);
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

void update_weather_loops(VfEngine& e, const audio::Listener& l) {
    SoundRuntime& r = e.sounds;
    constexpr f64 kHere[3] = {};
    for (const auto& [name, heard] : e.weather.heard) {
        const f32 volume = l.present ? weather_volume(e, name, heard, l.pos) : 0.0f;
        const auto def = r.defs.find(name);
        const auto was = r.weather.find(name);
        const bool plays = was != r.weather.end() && r.mixer.playing(was->second);
        if (def == r.defs.end() || !(volume > 0.001f)) {
            if (was != r.weather.end()) {
                r.mixer.stop(was->second);
                r.weather.erase(was);
            }
            continue;
        }
        audio::Voice v = voice_of(def->second, 0, kHere, volume, 1);
        v.range = 0; // it is everywhere
        if (plays) {
            r.mixer.change(was->second, v.pos, v.volume, v.pitch);
        } else if (const u32 voice = start_voice(e, v); voice != 0) {
            r.weather[name] = voice;
        }
    }
}

} // namespace

bool room_around(const VfEngine& e, audio::Room* room, bool* under_water) {
    const audio::Listener l = ears_in_world(e);
    *under_water = l.under_water;
    *room = {};
    if (!l.present) {
        return false;
    }
    constexpr f64 kFar = 24;
    u32 closed = 0;
    f64 sum = 0;
    // The middles and corners of a cube.
    for (i32 i = 0; i < 27; ++i) {
        const f64 d[3] = {static_cast<f64>(i % 3 - 1), static_cast<f64>(i / 3 % 3 - 1),
                          static_cast<f64>(i / 9 - 1)};
        const f64 length = std::hypot(d[0], d[1], d[2]);
        if (length == 0 || (length > 1.1 && length < 1.5)) {
            continue;
        }
        f64 at = 1;
        bool hit = false;
        for (; at < kFar && !hit; at += 1) {
            const f64 p[3] = {l.pos[0] + d[0] * at / length, l.pos[1] + d[1] * at / length,
                              l.pos[2] + d[2] * at / length};
            hit = (e.voxels.registry.flags(block_at(e, p)) & world::kVoxelSolid) != 0;
        }
        closed += hit ? 1u : 0u;
        sum += at;
    }
    constexpr f32 kWays = 14;
    room->size = static_cast<f32>(sum) / kWays;
    // Under a tree or beside a house it is still open air; a closet does not echo either.
    room->echo = std::clamp((static_cast<f32>(closed) / kWays - 0.6f) / 0.3f, 0.0f, 1.0f) *
                 std::clamp((room->size - 1.5f) / 5, 0.0f, 1.0f);
    return true;
}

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
    e.jobs.wait_idle(); // it may still decode
    e.sounds.playbacks.clear();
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
    e.sounds.weather.clear();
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
    const audio::Listener l = ears_in_world(e);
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
        p.muffle = v.muffle = p.volume > 0 ? first_walls(e, l, p.pos) : 0.0f;
        p.volume *= audio::through_walls(p.muffle);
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
    const u32 voice = start_voice(e, v);
    if (voice != 0 && s.at != 0 && v.range > 0) {
        r.carried.push_back({voice, s.at, {s.pos.x, s.pos.y, s.pos.z}, v.volume, v.pitch, v.range});
    }
    return true;
}

void hear_events(VfEngine& e) {
    e.sounds.checks_left = SoundRuntime::kFirstChecks;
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

namespace {

void update_walls(VfEngine& e, const audio::Listener& l) { // sounds that go on, a few each frame
    SoundRuntime& r = e.sounds;
    const usize n = r.carried.size() + r.emitting.size();
    if (n == 0) {
        return;
    }
    const auto look = [&](u32 voice, VfEntity at, const f64 offset[3], f32 range) {
        const VfTransform* t = place_of(e, at);
        if (!t || !(range > 0)) {
            return;
        }
        const f64 pos[3] = {t->pos.x + offset[0], t->pos.y + offset[1], t->pos.z + offset[2]};
        r.mixer.set_muffle(voice, walls_between(e, l, pos));
    };
    const usize first = r.wall_turn % n, count = std::min<usize>(n, SoundRuntime::kWallChecks);
    r.wall_turn = static_cast<u32>((first + count) % n);
    const auto due = [&](usize i) { return (i + n - first) % n < count; };
    usize i = 0;
    for (const SoundRuntime::Carried& c : r.carried) {
        if (due(i++)) {
            look(c.voice, c.at, c.offset, c.range);
        }
    }
    constexpr f64 kHere[3] = {};
    for (const auto& [id, m] : r.emitting) { // at most as many as there are voices
        if (due(i++)) {
            const SoundDef* d = find_def(e, m.sound);
            look(m.voice, id, kHere, d ? d->range : 0.0f);
        }
    }
}

} // namespace

void update_sounds(VfEngine& e) {
    hear_events(e);
    SoundRuntime& r = e.sounds;
    if (!r.out) {
        return;
    }
    VF_PROFILE_SCOPE("sounds");
    const audio::Listener l = ears_in_world(e);
    if (r.room_age++ % kRoomEvery == 0) {
        bool wet = false;
        room_around(e, &r.room, &wet);
    }
    const Locked lock(r.out);
    r.mixer.set_room(r.room);
    r.mixer.release_finished();
    std::erase_if(r.playbacks, [&](const auto& p) {
        return !p->busy.load(std::memory_order_acquire) && !r.mixer.playing(p->voice);
    });
    for (const auto& p : r.playbacks) {
        fill(e, *p);
    }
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
    update_weather_loops(e, l);
    update_walls(e, l);
    r.mixer.set_listener(l);
}

} // namespace vf

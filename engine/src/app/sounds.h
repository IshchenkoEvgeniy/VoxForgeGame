#pragma once

#include "vf/vf_api.h"

#include "audio/mixer.h"
#include "core/types.h"

#include <deque>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

struct VfEngine;

namespace vf::platform {
struct AudioOut;
}

// Sounds of the content packs and what plays them: the event core:sound, the component core:emitter
// (docs/architecture/12-audio.md; ADR-077). Presentation only: nothing here changes the simulation.
namespace vf {

struct SoundDef {                   // [name] in <pack>/sounds/*.toml
    std::string name;               // "pack:name"
    std::vector<std::string> files; // one of them plays
    std::vector<std::shared_ptr<const audio::Clip>> clips;
    audio::Group group = audio::Group::Effects;
    f32 volume = 1, pitch = 1;
    f32 vary = 0;   // of the pitch, both ways
    f32 range = 16; // metres; 0: heard everywhere
    bool loop = false;
    u32 last = ~0u; // the file that played last: not twice in a row
};

struct PlayedSound { // audio.log
    u64 number = 0, tick = 0;
    std::string sound, file;
    bool placed = false;
    f64 pos[3] = {};
    VfEntity at = 0;
    f32 distance = -1; // -1: nobody listens
    f32 volume = 0;    // at the ear, before the settings of the player
    f32 pitch = 1;
    f32 muffle = 0; // 0..1: walls on the way
};

struct SoundRuntime {
    SoundRuntime();
    ~SoundRuntime();
    static constexpr usize kLog = 512;

    std::map<std::string, SoundDef, std::less<>> defs;
    audio::Mixer mixer;
    platform::AudioOut* out = nullptr; // null: headless, --no-sound or no sound card
    f32 master = 1;
    f32 volumes[static_cast<usize>(audio::Group::Count)] = {1, 1, 1, 1}; // audio.settings

    std::deque<PlayedSound> log; // the newest last
    u64 played = 0;
    u64 heard_until = 0; // generation of events

    struct Carried { // goes along with an entity
        u32 voice = 0;
        VfEntity at = 0;
        f64 offset[3] = {};
        f32 volume = 1, pitch = 1;
        f32 range = 0;
    };
    // A voice that is decoded while it plays (app/sounds.cpp).
    struct Playback;
    std::vector<std::unique_ptr<Playback>> playbacks;
    static constexpr u32 kWallChecks = 16;  // a frame: for sounds that go on, in turns
    static constexpr u32 kFirstChecks = 64; // a tick: for sounds that begin
    u32 checks_left = kFirstChecks;
    u32 wall_turn = 0;
    audio::Room room;
    u32 room_age = 0; // frames

    std::set<VfStringId> warned; // about these once
    std::vector<Carried> carried;
    struct Emitting {
        u32 voice = 0;
        VfStringId sound = 0;
    };
    std::map<VfEntity, Emitting> emitting; // core:emitter that is heard now
    std::map<std::string, u32> weather;    // loops of the weather: sound -> voice
};

// Reads the sounds of all packs; all or nothing.
[[nodiscard]] bool load_sounds(VfEngine& e, std::string* error);
// How closed it is around the ears: what the echo is made from. False: nobody listens.
bool room_around(const VfEngine& e, audio::Room* room, bool* under_water);
void open_sound(VfEngine& e); // without a sound card: a warning
void close_sound(VfEngine& e);
void apply_sound_settings(VfEngine& e);
void stop_sounds(VfEngine& e);   // everything fades out; emitters begin again
void forget_sounds(VfEngine& e); // the world was replaced

// Plays one sound; false: unknown, or its entity is gone. `at_ears`: heard as if it had no place.
bool play_sound(VfEngine& e, const VfSound& s, std::string* error, bool at_ears = false);
void hear_events(VfEngine& e);   // core:sound since the last call; after every tick
void update_sounds(VfEngine& e); // every frame: the ears, moving sources, emitters

} // namespace vf

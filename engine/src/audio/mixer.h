#pragma once

#include "audio/stream.h"
#include "core/types.h"

#include <memory>
#include <string>
#include <vector>

// Mixes the playing sounds into stereo (docs/architecture/12-audio.md; ADR-077). Pure code: no device, no
// engine. Not thread-safe: the owner locks the output while it calls anything but mix().
namespace vf::audio {

constexpr u32 kRate = 48000; // frames per second of clips and of the output

struct Clip {                 // decoded, at kRate
    std::vector<f32> samples; // interleaved
    u32 channels = 1;         // 1 or 2
    // A long file stays as it is, `samples` are empty: every voice decodes it into its own Stream.
    std::string packed;
    u32 packed_rate = 0, packed_frames = 0;

    u32 frames() const { return static_cast<u32>(samples.size() / channels); }
    f32 seconds() const {
        return packed.empty() ? static_cast<f32>(frames()) / static_cast<f32>(kRate)
                              : static_cast<f32>(packed_frames) / static_cast<f32>(packed_rate);
    }
};

enum class Group : u8 { Effects, Ambient, Music, Ui, Count };
constexpr const char* kGroupNames[] = {"effects", "ambient", "music", "ui"};

struct Listener {
    f64 pos[3] = {};
    f32 right[3] = {1, 0, 0}; // unit
    bool present = false;     // false: only what is heard everywhere
    bool under_water = false; // what has a place sounds dull
};

struct Room {      // around the listener
    f32 echo = 0;  // 0: open air .. 1: closed all around, far walls
    f32 size = 10; // metres to the walls
};

struct Voice {
    std::shared_ptr<const Clip> clip; // or:
    std::shared_ptr<Stream> stream;   // whoever fills it also repeats it
    f64 pos[3] = {};
    f32 range = 0; // metres to silence; 0: heard everywhere, no position
    f32 volume = 1;
    f32 pitch = 1;  // speed
    f32 muffle = 0; // 0..1: walls between it and the ears; only with a position
    Group group = Group::Effects;
    bool loop = false; // these come and go softly
};

// 1 near the ear, 0 from `range` on.
f32 loudness(f32 distance, f32 range);
// What is left of the loudness behind walls.
inline f32 through_walls(f32 muffle) {
    return 1 - 0.65f * muffle;
}

class Mixer {
  public:
    static constexpr u32 kMaxVoices = 64;

    Mixer();
    // When all places are taken the quietest voice gives way. 0: this one is the quietest.
    u32 play(const Voice& v);
    void change(u32 id, const f64 pos[3], f32 volume, f32 pitch);
    void set_muffle(u32 id, f32 muffle);
    void stop(u32 id); // fades out
    void stop_all();
    void release_finished(); // frees clips: never on the thread of the output
    bool playing(u32 id) const;
    u32 count() const;

    void set_listener(const Listener& l);
    void set_room(const Room& r); // changes softly
    void set_volume(Group g, f32 v) {
        m_volumes[static_cast<usize>(g)] = v;
    } // 0..1; heard after set_listener
    void set_master(f32 v) { m_master = v; }
    const Listener& listener() const { return m_listener; }

    // Fills `frames` stereo frames, every value in -1..1. The thread of the output: allocates nothing.
    void mix(f32* out, u32 frames) noexcept;
    f32 take_peak(); // the loudest value since the last call

  private:
    struct Playing {
        Voice v;
        u32 id = 0; // 0: free
        f64 cursor = 0;
        f32 left = 0, right = 0; // now
        f32 to_left = 0, to_right = 0;
        f32 dull = 0, to_dull = 0; // of the low-pass
        f32 low = 0;
        bool stopping = false, done = false;
    };
    void aim(Playing& p) const;
    Playing* find(u32 id);
    void mix_block(f32* out, u32 frames) noexcept; // up to kBlock
    template <bool kStream, bool kPlace> void add(Playing& p, f32* out, u32 frames) noexcept;
    void echo(f32* out, u32 frames) noexcept;

    Playing m_voices[kMaxVoices];
    Listener m_listener;
    f32 m_volumes[static_cast<usize>(Group::Count)] = {1, 1, 1, 1};
    f32 m_master = 1;
    f32 m_peak = 0;

    // The echo of the room: four delays that feed themselves, one for all voices.
    static constexpr u32 kDelays = 4, kDelayFrames = 1u << 13; // 0.17 s
    static constexpr u32 kBlock = 256;
    std::vector<f32> m_delay; // kDelays rows
    f32 m_delay_low[kDelays] = {};
    f32 m_send[kBlock] = {};
    u32 m_delay_at = 0;
    u32 m_delay_length[kDelays] = {1553, 1871, 2203, 2539};
    u32 m_next_length[kDelays] = {1553, 1871, 2203, 2539};
    f32 m_echo = 0, m_to_echo = 0;
    u32 m_tail = 0; // frames the echo still lasts
    u32 m_last_id = 0;
};

} // namespace vf::audio

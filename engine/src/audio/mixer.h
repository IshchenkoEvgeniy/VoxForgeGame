#pragma once

#include "core/types.h"

#include <memory>
#include <vector>

// Mixes the playing sounds into stereo (docs/architecture/12-audio.md; ADR-077). Pure code: no device, no
// engine. Not thread-safe: the owner locks the output while it calls anything but mix().
namespace vf::audio {

constexpr u32 kRate = 48000; // frames per second of clips and of the output

struct Clip {                 // decoded, at kRate
    std::vector<f32> samples; // interleaved
    u32 channels = 1;         // 1 or 2
    u32 frames() const { return static_cast<u32>(samples.size() / channels); }
};

enum class Group : u8 { Effects, Ambient, Music, Ui, Count };
constexpr const char* kGroupNames[] = {"effects", "ambient", "music", "ui"};

struct Listener {
    f64 pos[3] = {};
    f32 right[3] = {1, 0, 0}; // unit
    bool present = false;     // false: only what is heard everywhere
};

struct Voice {
    std::shared_ptr<const Clip> clip;
    f64 pos[3] = {};
    f32 range = 0; // metres to silence; 0: heard everywhere, no position
    f32 volume = 1;
    f32 pitch = 1; // speed
    Group group = Group::Effects;
    bool loop = false; // these come and go softly
};

// 1 near the ear, 0 from `range` on.
f32 loudness(f32 distance, f32 range);

class Mixer {
  public:
    static constexpr u32 kMaxVoices = 64;

    // When all places are taken the quietest voice gives way. 0: this one is the quietest.
    u32 play(const Voice& v);
    void change(u32 id, const f64 pos[3], f32 volume, f32 pitch);
    void stop(u32 id); // fades out
    void stop_all();
    void release_finished(); // frees clips: never on the thread of the output
    bool playing(u32 id) const;
    u32 count() const;

    void set_listener(const Listener& l);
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
        bool stopping = false, done = false;
    };
    void aim(Playing& p) const;
    Playing* find(u32 id);

    Playing m_voices[kMaxVoices];
    Listener m_listener;
    f32 m_volumes[static_cast<usize>(Group::Count)] = {1, 1, 1, 1};
    f32 m_master = 1;
    f32 m_peak = 0;
    u32 m_last_id = 0;
};

} // namespace vf::audio

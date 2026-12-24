#pragma once

#include "vf/vf_api.h"

#include "core/math.h"
#include "core/types.h"
#include "render/particle_draw.h"

#include <deque>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

struct VfEngine;

// Particles of the content packs and what throws them: the event core:burst, the component core:particles
// (docs/architecture/05-rendering.md, "Частицы"; ADR-080). For the eye only: they move with the ticks, but
// the simulation cannot see them and saves do not hold them.
namespace vf {

struct ParticleDef { // [name] in <pack>/particles/*.toml
    struct Range {
        f32 lo = 0, hi = 0;
    };
    std::string name;    // "pack:name"
    Range count{8, 8};   // of one burst
    f32 rate = 10;       // per second, of core:particles
    Range life{0.5f, 1}; // seconds
    Range size{0.1f, 0.1f};
    f32 grow = 1; // times its size at the end of its life
    Range speed{1, 2};
    f32 spread = 180;                  // degrees around the direction; 180: everywhere
    f32 area[3] = {};                  // half of the box they start in, metres
    f32 gravity = 0;                   // metres per second squared, downwards; negative: rises
    f32 drag = 0;                      // part of its speed lost per second
    f32 bounce = -1;                   // off blocks: part of the speed that stays; -1: goes through
    std::vector<u32> colors{0xFFFFFF}; // sRGB, one of them
    i64 color_end = -1;                // -1: stays
    f32 fade = 0;                      // the last part of its life in which it thins out, 0..1
    bool glow = false;
    bool block = false; // looks like a piece of the block of the event
};

struct Particle {
    VfDVec3 pos{}, before{};
    VfVec3 velocity{};
    f32 age = 0, life = 1, size = 0.1f, grow = 1, gravity = 0, drag = 0, bounce = -1, fade = 0;
    u32 color = 0xFFFFFF, color_end = 0xFFFFFF;
    u32 state = 0, piece = 0; // of a block and of its picture
    bool glow = false;
};

struct ThrownBurst { // particles.log
    u64 number = 0, tick = 0;
    std::string particles;
    f64 pos[3] = {};
    VfEntity at = 0;
    u32 count = 0; // that appeared
    u32 state = 0;
};

struct ParticleRuntime {
    static constexpr usize kMost = 4096, kLog = 512;
    static constexpr f64 kSeen = 64; // metres from the eye: farther ones are smaller than a pixel or two

    std::map<std::string, ParticleDef, std::less<>> defs;
    std::vector<Particle> live;
    std::deque<ThrownBurst> log; // the newest last
    u64 bursts = 0, dropped = 0;
    u64 seen_until = 0; // generation of events
    u64 dice = 1;
    std::set<VfStringId> warned;
    std::map<VfEntity, f32> owed; // of core:particles: parts of a particle
};

[[nodiscard]] bool load_particles(VfEngine& e, std::string* error); // of all packs; all or nothing
void forget_particles(VfEngine& e);                                 // the world was replaced
// False: unknown, or its entity is gone.
bool throw_burst(VfEngine& e, const VfBurst& b, std::string* error);
void run_particles(VfEngine& e); // after every tick: core:burst, core:particles, everything moves
void show_particles(const VfEngine& e, render::ParticleScene* out);

} // namespace vf

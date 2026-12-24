#include "audio/mixer.h"

#include <algorithm>
#include <cmath>

namespace vf::audio {
namespace {

constexpr f32 kPi = 3.14159265f;
constexpr f32 kNear = 1.0f;         // metres: no louder than here
constexpr f32 kSide = 0.8f;         // a sound at the side is still heard a little by the other ear
constexpr f32 kSoft = 1 / 480.0f;   // of the way to the wanted loudness per frame: about 10 ms
constexpr f32 kSlow = 1 / 24000.0f; // loops: about half a second
constexpr f32 kSilent = 1e-3f;
constexpr f32 kKnee = 0.8f;

f32 limit(f32 x) { // many loud sounds at once get dense instead of crackling
    const f32 a = std::abs(x);
    return a <= kKnee ? x : std::copysign(kKnee + (1 - kKnee) * std::tanh((a - kKnee) / (1 - kKnee)), x);
}

} // namespace

f32 loudness(f32 distance, f32 range) {
    if (!(distance < range)) {
        return 0;
    }
    if (distance <= kNear) {
        return 1;
    }
    const f32 rest = 1 - (distance - kNear) / (range - kNear);
    return rest * rest;
}

void Mixer::aim(Playing& p) const {
    f32 gain = p.stopping ? 0.0f : p.v.volume * m_volumes[static_cast<usize>(p.v.group)] * m_master;
    p.to_left = p.to_right = gain;
    if (p.v.range <= 0) {
        return;
    }
    if (!m_listener.present) {
        p.to_left = p.to_right = 0;
        return;
    }
    f32 d[3];
    for (usize i = 0; i < 3; ++i) {
        d[i] = static_cast<f32>(p.v.pos[i] - m_listener.pos[i]);
    }
    const f32 distance = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    gain *= loudness(distance, p.v.range);
    const f32* r = m_listener.right;
    const f32 side = (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) / std::max(distance, kNear) * kSide;
    const f32 angle = (std::clamp(side, -1.0f, 1.0f) + 1) * kPi / 4;
    p.to_left = gain * std::cos(angle) * std::sqrt(2.0f); // ahead: as loud as without a position
    p.to_right = gain * std::sin(angle) * std::sqrt(2.0f);
}

Mixer::Playing* Mixer::find(u32 id) {
    for (Playing& p : m_voices) {
        if (id != 0 && p.id == id) {
            return &p;
        }
    }
    return nullptr;
}

u32 Mixer::play(const Voice& v) {
    if (!v.clip || v.clip->frames() == 0 || !(v.pitch > 0)) {
        return 0;
    }
    Playing next;
    next.v = v;
    aim(next);
    if (!v.loop) { // an attack must not be softened
        next.left = next.to_left;
        next.right = next.to_right;
    }
    Playing* place = nullptr;
    f32 quietest = std::max(next.to_left, next.to_right);
    for (Playing& p : m_voices) {
        if (p.id == 0 || p.done) {
            place = &p;
            break;
        }
        const f32 loud = std::max(p.to_left, p.to_right);
        if (loud < quietest) {
            quietest = loud;
            place = &p;
        }
    }
    if (!place) {
        return 0;
    }
    m_last_id = m_last_id == ~0u ? 1 : m_last_id + 1;
    next.id = m_last_id;
    *place = std::move(next);
    return m_last_id;
}

void Mixer::change(u32 id, const f64 pos[3], f32 volume, f32 pitch) {
    if (Playing* p = find(id)) {
        std::copy(pos, pos + 3, p->v.pos);
        p->v.volume = volume;
        p->v.pitch = pitch > 0 ? pitch : p->v.pitch;
        aim(*p);
    }
}

void Mixer::stop(u32 id) {
    if (Playing* p = find(id)) {
        p->stopping = true;
        aim(*p);
    }
}

void Mixer::stop_all() {
    for (Playing& p : m_voices) {
        p.stopping = true;
        aim(p);
    }
}

void Mixer::release_finished() {
    for (Playing& p : m_voices) {
        if (p.done) {
            p = {};
        }
    }
}

bool Mixer::playing(u32 id) const {
    return id != 0 && std::ranges::any_of(m_voices, [&](const Playing& p) { return p.id == id && !p.done; });
}

u32 Mixer::count() const {
    return static_cast<u32>(
        std::ranges::count_if(m_voices, [](const Playing& p) { return p.id != 0 && !p.done; }));
}

void Mixer::set_listener(const Listener& l) {
    m_listener = l;
    for (Playing& p : m_voices) {
        if (p.id != 0) {
            aim(p);
        }
    }
}

void Mixer::mix(f32* out, u32 frames) noexcept {
    std::fill(out, out + usize{frames} * 2, 0.0f);
    for (Playing& p : m_voices) {
        if (p.id == 0 || p.done) {
            continue;
        }
        const Clip& c = *p.v.clip;
        const u32 n = c.frames();
        const f32* s = c.samples.data();
        const f32 step = p.v.loop ? kSlow : kSoft;
        const f64 speed = static_cast<f64>(p.v.pitch);
        const bool place = p.v.range > 0; // both channels at one point
        for (u32 i = 0; i < frames; ++i) {
            if (p.cursor >= static_cast<f64>(n)) {
                if (!p.v.loop) {
                    p.done = true;
                    break;
                }
                p.cursor = std::fmod(p.cursor, static_cast<f64>(n));
            }
            const u32 at = static_cast<u32>(p.cursor);
            const u32 after = at + 1 < n ? at + 1 : (p.v.loop ? 0 : at);
            const f32 t = static_cast<f32>(p.cursor - static_cast<f64>(at));
            const u32 ch = c.channels;
            f32 l = s[at * ch] + (s[after * ch] - s[at * ch]) * t;
            f32 r = s[at * ch + ch - 1] + (s[after * ch + ch - 1] - s[at * ch + ch - 1]) * t;
            if (place) {
                l = r = (l + r) * 0.5f;
            }
            p.left += (p.to_left - p.left) * step;
            p.right += (p.to_right - p.right) * step;
            out[usize{i} * 2] += l * p.left;
            out[usize{i} * 2 + 1] += r * p.right;
            p.cursor += speed;
        }
        p.done |= p.stopping && std::max(p.left, p.right) < kSilent;
    }
    for (usize i = 0; i < usize{frames} * 2; ++i) {
        out[i] = limit(out[i]);
        m_peak = std::max(m_peak, std::abs(out[i]));
    }
}

f32 Mixer::take_peak() {
    const f32 p = m_peak;
    m_peak = 0;
    return p;
}

} // namespace vf::audio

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
constexpr f32 kUnderWater = 0.85f;
constexpr f32 kEchoBack = 0.72f; // of a delay into itself
constexpr f32 kEchoLoud = 0.5f;
constexpr u32 kEchoTail = kRate * 2; // it is gone after that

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

Mixer::Mixer() : m_delay(usize{kDelays} * kDelayFrames) {
}

void Mixer::aim(Playing& p) const {
    f32 gain = p.stopping ? 0.0f : p.v.volume * m_volumes[static_cast<usize>(p.v.group)] * m_master;
    p.to_left = p.to_right = gain;
    p.to_dull = 0;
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
    p.to_dull = std::max(p.v.muffle, m_listener.under_water ? kUnderWater : 0.0f);
    gain *= loudness(distance, p.v.range) * through_walls(p.to_dull);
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
    if ((!v.stream && (!v.clip || v.clip->frames() == 0)) || !(v.pitch > 0)) {
        return 0;
    }
    Playing next;
    next.v = v;
    aim(next);
    next.dull = next.to_dull;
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

void Mixer::set_muffle(u32 id, f32 muffle) {
    if (Playing* p = find(id)) {
        p->v.muffle = std::clamp(muffle, 0.0f, 1.0f);
        aim(*p);
    }
}

void Mixer::set_room(const Room& r) {
    m_to_echo = std::clamp(r.echo, 0.0f, 1.0f);
    // Longer ways in a larger room. A delay changes only while nothing is in it: that would click.
    constexpr u32 kShort[kDelays] = {1553, 1871, 2203, 2539}; // primes: the echoes do not meet
    const f32 scale = std::clamp(r.size / 10, 0.5f, 3.0f);
    for (u32 i = 0; i < kDelays; ++i) {
        m_next_length[i] =
            std::min(static_cast<u32>(static_cast<f32>(kShort[i]) * scale) | 1u, kDelayFrames - 1);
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
    for (u32 done = 0; done < frames; done += kBlock) {
        mix_block(out + usize{done} * 2, std::min(kBlock, frames - done));
    }
}

template <bool kStream, bool kPlace> void Mixer::add(Playing& p, f32* out, u32 frames) noexcept {
    Stream* const stream = kStream ? p.v.stream.get() : nullptr;
    const bool ended = stream && stream->ended(); // before what is written is looked at
    const u64 base = stream ? stream->read() : 0;
    const u32 n = stream ? static_cast<u32>(stream->written() - base) : p.v.clip->frames();
    const u32 ch = stream ? stream->channels : p.v.clip->channels;
    const f32* s = stream ? nullptr : p.v.clip->samples.data();
    const bool repeats = p.v.loop && !stream;
    const f32 step = p.v.loop ? kSlow : kSoft;
    const f64 speed = static_cast<f64>(p.v.pitch) *
                      (stream ? static_cast<f64>(stream->rate) / static_cast<f64>(kRate) : 1.0);
    const f32 pass = 1 - 0.94f * p.dull; // of the low-pass
    const f32 send = kPlace && (p.v.group == Group::Effects || p.v.group == Group::Ambient) ? 0.5f : 0.0f;
    f64 cursor = p.cursor;
    f32 left = p.left, right = p.right, low = p.low;
    const f32 to_left = p.to_left, to_right = p.to_right;
    for (u32 i = 0; i < frames; ++i) {
        if (cursor >= static_cast<f64>(n)) {
            if (kStream && !ended) {
                break; // it is late: silence for a moment
            }
            if (!repeats) {
                p.done = true;
                break;
            }
            cursor = std::fmod(cursor, static_cast<f64>(n));
        }
        const u32 at = static_cast<u32>(cursor);
        const u32 after = at + 1 < n ? at + 1 : (repeats ? 0 : at);
        const f32 t = static_cast<f32>(cursor - static_cast<f64>(at));
        const auto value = [&](u32 frame, u32 channel) {
            if constexpr (kStream) {
                return stream->sample(base + frame, channel);
            } else {
                return s[usize{frame} * ch + channel];
            }
        };
        f32 l = value(at, 0), r = value(at, ch - 1);
        l += (value(after, 0) - l) * t;
        r += (value(after, ch - 1) - r) * t;
        if constexpr (kPlace) { // both channels at one point
            low += ((l + r) * 0.5f - low) * pass;
            l = r = low;
        }
        left += (to_left - left) * step;
        right += (to_right - right) * step;
        out[usize{i} * 2] += l * left;
        out[usize{i} * 2 + 1] += r * right;
        if constexpr (kPlace) {
            m_send[i] += l * (left + right) * send;
        }
        cursor += speed;
    }
    p.cursor = cursor;
    p.left = left;
    p.right = right;
    p.low = low;
    p.dull += (p.to_dull - p.dull) * std::min(1.0f, kSoft * static_cast<f32>(frames));
    if (stream) {
        const u32 used = std::min(static_cast<u32>(p.cursor), n);
        stream->release(base + used);
        p.cursor -= static_cast<f64>(used);
    }
    p.done |= p.stopping && std::max(p.left, p.right) < kSilent;
}

void Mixer::mix_block(f32* out, u32 frames) noexcept {
    std::fill(out, out + usize{frames} * 2, 0.0f);
    std::fill(m_send, m_send + frames, 0.0f);
    for (Playing& p : m_voices) {
        if (p.id == 0 || p.done) {
            continue;
        }
        const bool place = p.v.range > 0;
        if (p.v.stream) {
            place ? add<true, true>(p, out, frames) : add<true, false>(p, out, frames);
        } else {
            place ? add<false, true>(p, out, frames) : add<false, false>(p, out, frames);
        }
    }
    echo(out, frames);
    for (usize i = 0; i < usize{frames} * 2; ++i) {
        out[i] = limit(out[i]);
        m_peak = std::max(m_peak, std::abs(out[i]));
    }
}

void Mixer::echo(f32* out, u32 frames) noexcept {
    const bool open = m_to_echo < kSilent && m_echo < kSilent;
    if (!open && std::any_of(m_send, m_send + frames, [](f32 x) { return x != 0; })) {
        m_tail = kEchoTail;
    }
    if (m_tail == 0) { // nothing in the delays
        std::copy_n(m_next_length, kDelays, m_delay_length);
        m_echo = m_to_echo;
        return;
    }
    m_tail -= std::min(m_tail, frames);
    for (u32 i = 0; i < frames; ++i) {
        m_echo += (m_to_echo - m_echo) * kSlow;
        f32 heard[kDelays], sum = 0;
        for (u32 d = 0; d < kDelays; ++d) {
            const u32 from = (m_delay_at - m_delay_length[d]) % kDelayFrames;
            m_delay_low[d] += (m_delay[usize{d} * kDelayFrames + from] - m_delay_low[d]) * 0.55f;
            heard[d] = m_delay_low[d]; // each time round a little duller
            sum += heard[d];
        }
        for (u32 d = 0; d < kDelays; ++d) { // a Householder matrix: every delay feeds all, no energy is added
            m_delay[usize{d} * kDelayFrames + m_delay_at] =
                m_send[i] * m_echo + (heard[d] - sum * 0.5f) * kEchoBack;
        }
        m_delay_at = (m_delay_at + 1) % kDelayFrames;
        out[usize{i} * 2] += (heard[0] + heard[2]) * kEchoLoud;
        out[usize{i} * 2 + 1] += (heard[1] + heard[3]) * kEchoLoud;
    }
    if (m_tail == 0) {
        std::ranges::fill(m_delay, 0.0f);
        std::ranges::fill(m_delay_low, 0.0f);
    }
}

f32 Mixer::take_peak() {
    const f32 p = m_peak;
    m_peak = 0;
    return p;
}

} // namespace vf::audio

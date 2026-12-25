#pragma once

#include "core/types.h"

#include <algorithm>
#include <atomic>
#include <vector>

// A long sound that is decoded while it plays: a job writes, the mixer reads, neither waits for the other
// (docs/architecture/12-audio.md; ADR-092).
namespace vf::audio {

class Stream {
  public:
    static constexpr u32 kFrames = 1u << 17; // 2.7 s at 48 kHz

    Stream(u32 channel_count, u32 sample_rate)
        : channels(channel_count), rate(sample_rate), m_ring(usize{kFrames} * channel_count) {}
    const u32 channels, rate;

    // ---- One writer.
    u32 room() const {
        return kFrames - static_cast<u32>(m_written.load(std::memory_order_relaxed) -
                                          m_read.load(std::memory_order_acquire));
    }
    void write(const f32* from, u32 frames) { // no more than room()
        const u64 at = m_written.load(std::memory_order_relaxed);
        const u32 begin = static_cast<u32>(at % kFrames), first = std::min(frames, kFrames - begin);
        std::copy_n(from, usize{first} * channels, m_ring.data() + usize{begin} * channels);
        std::copy_n(from + usize{first} * channels, usize{frames - first} * channels, m_ring.data());
        m_written.store(at + frames, std::memory_order_release);
    }
    void end() { m_ended.store(true, std::memory_order_release); } // nothing follows

    // ---- One reader: the mixer.
    // `ended` first: what was written before it is seen, too.
    bool ended() const { return m_ended.load(std::memory_order_acquire); }
    u64 written() const { return m_written.load(std::memory_order_acquire); }
    u64 read() const { return m_read.load(std::memory_order_relaxed); }
    void release(u64 before) { m_read.store(before, std::memory_order_release); }
    f32 sample(u64 frame, u32 channel) const {
        return m_ring[static_cast<usize>(frame % kFrames) * channels + channel];
    }

  private:
    std::vector<f32> m_ring;
    std::atomic<u64> m_written{0}, m_read{0};
    std::atomic<bool> m_ended{false};
};

} // namespace vf::audio

#pragma once

#include "core/math.h"
#include "core/types.h"
#include "render/buffer.h"
#include "render/math3d.h"

#include <unordered_map>
#include <vector>

// What stands behind something else is not drawn (docs/architecture/05-rendering.md, "Отсечение"; ADR-069).
// After the world the boxes of everything in view are tried against its depth, with an occlusion query
// each. The answers are read when the slot comes around again, two frames later. Without a fresh answer a
// thing counts as visible, so turning the head shows no holes.
namespace vf::render {

class Occlusion {
  public:
    static constexpr u32 kMost = 4096; // boxes per frame; the rest is always drawn

    [[nodiscard]] bool init(const Gpu& gpu, std::string* error);
    void shutdown(const Gpu& gpu);
    // The GPU is done with the last frame of the slot. `on` = false (pictures): nothing is hidden or asked.
    void begin(const Gpu& gpu, u32 slot, u64 frame, Vec3 eye, IVec3 anchor, bool on);
    // Asks about a box, relative to the anchor. True: it was hidden when last looked at.
    bool hidden(u64 key, Vec3 lo, Vec3 hi);
    void reset(VkCommandBuffer cmd) const; // outside of a render pass
    void flush(const Gpu& gpu) const;
    // The pipeline is bound, the constants are pushed.
    void draw(VkCommandBuffer cmd) const;
    VkDeviceAddress boxes() const { return m_slots[m_slot].boxes.address; }
    u32 asked() const { return static_cast<u32>(m_slots[m_slot].keys.size()); }
    u32 hid() const { return m_hid; }

  private:
    struct Box { // shaders/world.slang, HullBox
        f32 lo[4], hi[4];
    };
    struct Slot {
        HostBuffer boxes;
        VkQueryPool queries = VK_NULL_HANDLE;
        std::vector<u64> keys; // of the boxes asked about
        u64 frame = 0;
    };
    struct Answer {
        u64 frame = 0; // that it is about
        bool visible = true;
    };
    Slot m_slots[2]; // kFramesInFlight
    std::unordered_map<u64, Answer> m_answers;
    std::vector<u32> m_results;
    u32 m_slot = 0;
    u64 m_frame = 0;
    Vec3 m_eye{};
    f64 m_last[3] = {}; // the eye in the world
    bool m_on = false;
    u32 m_hid = 0;
};

} // namespace vf::render

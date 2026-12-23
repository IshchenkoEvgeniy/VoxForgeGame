#include "render/occlusion.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vf::render {
namespace {

constexpr u64 kFresh = 4;     // frames an answer holds
constexpr f64 kJump = 4.0;    // metres in one frame: nothing known holds any more
constexpr f32 kAround = 2.0f; // around a box: the eye moves on before the answer arrives
constexpr f32 kInside = 6.0f; // this near a box may be cut by the near plane

} // namespace

bool Occlusion::init(const Gpu& gpu, std::string* error) {
    for (Slot& s : m_slots) {
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_OCCLUSION;
        qi.queryCount = kMost;
        if (vkCreateQueryPool(gpu.device(), &qi, nullptr, &s.queries) != VK_SUCCESS) {
            *error = "cannot create occlusion queries";
            return false;
        }
        if (!s.boxes.create(gpu, usize{kMost} * sizeof(Box), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, error)) {
            return false;
        }
    }
    return true;
}

void Occlusion::shutdown(const Gpu& gpu) {
    for (Slot& s : m_slots) {
        s.boxes.destroy(gpu);
        if (s.queries != VK_NULL_HANDLE) {
            vkDestroyQueryPool(gpu.device(), s.queries, nullptr);
            s.queries = VK_NULL_HANDLE;
        }
        s.keys.clear();
    }
    m_answers.clear();
}

void Occlusion::begin(const Gpu& gpu, u32 slot, u64 frame, Vec3 eye, IVec3 anchor, bool on) {
    m_slot = slot;
    m_frame = frame;
    m_eye = eye;
    m_on = on;
    m_hid = 0;
    Slot& s = m_slots[slot];
    if (!s.keys.empty()) {
        m_results.assign(s.keys.size(), 1);
        const VkResult r = vkGetQueryPoolResults(gpu.device(), s.queries, 0, static_cast<u32>(s.keys.size()),
                                                 m_results.size() * 4, m_results.data(), 4, 0);
        for (usize i = 0; r == VK_SUCCESS && i < s.keys.size(); ++i) {
            m_answers[s.keys[i]] = {s.frame, m_results[i] != 0};
        }
        s.keys.clear();
    }
    s.frame = frame;
    const f64 at[3] = {static_cast<f64>(anchor.x) + static_cast<f64>(eye.x),
                       static_cast<f64>(anchor.y) + static_cast<f64>(eye.y),
                       static_cast<f64>(anchor.z) + static_cast<f64>(eye.z)};
    if (std::abs(at[0] - m_last[0]) + std::abs(at[1] - m_last[1]) + std::abs(at[2] - m_last[2]) > kJump) {
        m_answers.clear();
    }
    std::copy(std::begin(at), std::end(at), m_last);
    if (frame % 256 == 0) {
        std::erase_if(m_answers, [&](const auto& a) { return a.second.frame + kFresh < frame; });
    }
}

bool Occlusion::hidden(u64 key, Vec3 lo, Vec3 hi) {
    Slot& s = m_slots[m_slot];
    const auto inside = [](f32 e, f32 a, f32 b) { return e > a - kInside && e < b + kInside; };
    if (!m_on || s.keys.size() == kMost ||
        (inside(m_eye.x, lo.x, hi.x) && inside(m_eye.y, lo.y, hi.y) && inside(m_eye.z, lo.z, hi.z))) {
        return false;
    }
    const Box box{{lo.x - kAround, lo.y - kAround, lo.z - kAround, 0},
                  {hi.x + kAround, hi.y + kAround, hi.z + kAround, 0}};
    std::memcpy(s.boxes.mapped + s.keys.size() * sizeof(Box), &box, sizeof(box));
    s.keys.push_back(key);
    const auto it = m_answers.find(key);
    const bool gone = it != m_answers.end() && !it->second.visible && it->second.frame + kFresh >= m_frame;
    m_hid += gone ? 1 : 0;
    return gone;
}

void Occlusion::reset(VkCommandBuffer cmd) const {
    if (asked() != 0) {
        vkCmdResetQueryPool(cmd, m_slots[m_slot].queries, 0, asked());
    }
}

void Occlusion::flush(const Gpu& gpu) const {
    m_slots[m_slot].boxes.flush(gpu, 0, usize{asked()} * sizeof(Box));
}

void Occlusion::draw(VkCommandBuffer cmd) const {
    const VkQueryPool queries = m_slots[m_slot].queries;
    for (u32 i = 0; i < asked(); ++i) {
        vkCmdBeginQuery(cmd, queries, i, 0);
        vkCmdDraw(cmd, 36, 1, 0, i);
        vkCmdEndQuery(cmd, queries, i);
    }
}

} // namespace vf::render

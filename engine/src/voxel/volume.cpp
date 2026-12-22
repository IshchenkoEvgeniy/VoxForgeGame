#include "voxel/volume.h"

#include "core/assert.h"

#include <algorithm>
#include <atomic>

namespace vf::voxel {
namespace {

constexpr u8 local(i32 v) {
    return static_cast<u8>(v & kBrickMask);
}

} // namespace

u16 Volume::get(IVec3 p) const {
    VF_ASSERT(in_range(p), "voxel coordinate out of range");
    const auto it = m_bricks.find(brick_key(brick_of(p)));
    if (it == m_bricks.end()) {
        return 0;
    }
    return it->second.get(local_index(local(p.x), local(p.y), local(p.z)));
}

Brick& Volume::brick_for_write(u64 key) {
    auto it = m_bricks.find(key);
    m_revision = 0;
    if (m_track_changes) {
        m_changed.insert(key);
    }
    if (m_journal && m_journal->touched.insert(key).second) {
        if (it != m_bricks.end()) {
            m_journal->entries.push_back({key, true, it->second});
        } else {
            m_journal->entries.push_back({key, false, Brick{}});
        }
    }
    if (it == m_bricks.end()) {
        it = m_bricks.emplace(key, Brick{}).first;
    }
    return it->second;
}

void Volume::after_write(u64 key, Brick& b, u32 nonzero_before) {
    m_count = m_count + b.count_nonzero() - nonzero_before;
    if (b.empty()) {
        m_bricks.erase(key);
    }
}

u16 Volume::set(IVec3 p, u16 value) {
    VF_ASSERT(in_range(p), "voxel coordinate out of range");
    const u64 key = brick_key(brick_of(p));
    const u32 idx = local_index(local(p.x), local(p.y), local(p.z));
    if (value == 0) { // erasing never needs to create a brick
        const auto it = m_bricks.find(key);
        if (it == m_bricks.end() || it->second.get(idx) == 0) {
            return 0;
        }
    } else {
        const auto it = m_bricks.find(key);
        if (it != m_bricks.end() && it->second.get(idx) == value) {
            return value;
        }
    }
    Brick& b = brick_for_write(key);
    const u32 before = b.count_nonzero();
    const u16 old = b.exchange(idx, value);
    after_write(key, b, before);
    return old;
}

void Volume::fill_box(const IBox& box, u16 value) {
    if (box.empty()) {
        return;
    }
    VF_ASSERT(in_range(box.min) && in_range(box.max), "box out of range");
    const IVec3 b0 = brick_of(box.min), b1 = brick_of(box.max);
    for (i32 by = b0.y; by <= b1.y; ++by) {
        for (i32 bz = b0.z; bz <= b1.z; ++bz) {
            for (i32 bx = b0.x; bx <= b1.x; ++bx) {
                const IVec3 origin{bx * kBrickSize, by * kBrickSize, bz * kBrickSize};
                const IBox brick_box{origin, origin + IVec3{kBrickMask, kBrickMask, kBrickMask}};
                const IBox part = box.intersect(brick_box);
                const u64 key = brick_key({bx, by, bz});
                if (value == 0 && m_bricks.find(key) == m_bricks.end()) {
                    continue;
                }
                Brick& b = brick_for_write(key);
                const u32 before = b.count_nonzero();
                (void)b.fill({local(part.min.x), local(part.min.y), local(part.min.z), local(part.max.x),
                              local(part.max.y), local(part.max.z)},
                             value);
                after_write(key, b, before);
            }
        }
    }
}

void Volume::read_box(const IBox& box, u16* out) const {
    if (box.empty()) {
        return;
    }
    const IVec3 s = box.size();
    const usize row = static_cast<usize>(s.x);
    const usize layer = row * static_cast<usize>(s.z);
    const IVec3 b0 = brick_of(box.min), b1 = brick_of(box.max);
    for (i32 by = b0.y; by <= b1.y; ++by) {
        for (i32 bz = b0.z; bz <= b1.z; ++bz) {
            for (i32 bx = b0.x; bx <= b1.x; ++bx) {
                const IVec3 origin{bx * kBrickSize, by * kBrickSize, bz * kBrickSize};
                const IBox part = box.intersect({origin, origin + IVec3{kBrickMask, kBrickMask, kBrickMask}});
                const auto it = m_bricks.find(brick_key({bx, by, bz}));
                for (i32 y = part.min.y; y <= part.max.y; ++y) {
                    for (i32 z = part.min.z; z <= part.max.z; ++z) {
                        u16* dst = out + static_cast<usize>(y - box.min.y) * layer +
                                   static_cast<usize>(z - box.min.z) * row +
                                   static_cast<usize>(part.min.x - box.min.x);
                        if (it == m_bricks.end()) {
                            std::fill(dst, dst + (part.max.x - part.min.x + 1), u16{0});
                            continue;
                        }
                        it->second.read_row(local_index(local(part.min.x), local(y), local(z)),
                                            static_cast<u32>(part.max.x - part.min.x + 1), dst);
                    }
                }
            }
        }
    }
}

usize Volume::memory_bytes() const {
    usize n = 0;
    for (const auto& [key, b] : m_bricks) {
        n += b.memory_bytes() + sizeof(key);
    }
    return n;
}

IBox Volume::bounds() const {
    IBox out = IBox::none();
    const auto box_of = [](u64 key) {
        const IVec3 b = brick_from_key(key);
        const IVec3 base{b.x * kBrickSize, b.y * kBrickSize, b.z * kBrickSize};
        return IBox{base, base + IVec3{kBrickMask, kBrickMask, kBrickMask}};
    };
    for (const auto& [key, b] : m_bricks) {
        u16 v = 0;
        if (b.uniform_value(&v)) { // non-empty bricks only are stored, so v != 0
            out.extend(box_of(key));
        }
    }
    // Partial bricks are scanned only if they can still move a side: few of them do.
    u16 row[kBrickSize];
    for (const auto& [key, b] : m_bricks) {
        const IBox box = box_of(key);
        if (!out.empty() && out.intersect(box) == box) {
            continue;
        }
        IBox local_box = IBox::none();
        for (i32 y = 0; y < kBrickSize; ++y) {
            for (i32 z = 0; z < kBrickSize; ++z) {
                b.read_row(local_index(0, static_cast<u32>(y), static_cast<u32>(z)), kBrickSize, row);
                i32 lo = 0, hi = kBrickSize - 1;
                while (lo < kBrickSize && row[lo] == 0) {
                    ++lo;
                }
                if (lo == kBrickSize) {
                    continue;
                }
                while (row[hi] == 0) {
                    --hi;
                }
                local_box.extend(IBox{{lo, y, z}, {hi, y, z}});
            }
        }
        out.extend(IBox{box.min + local_box.min, box.min + local_box.max});
    }
    return out;
}

u64 Volume::hash(u64 seed) const {
    std::vector<u16> scratch(kBrickVolume);
    u64 h = seed ^ 0x6A09E667F3BCC908ull;
    for (const IVec3 b : sorted_bricks()) {
        const u64 key = brick_key(b);
        h = (h ^ key) * 0x100000001B3ull;
        h = m_bricks.at(key).hash(h, scratch.data());
    }
    return h;
}

void Volume::compact() {
    for (auto& [key, b] : m_bricks) {
        b.compact();
    }
}

void Volume::clear() {
    if (m_track_changes) {
        for (const auto& [key, b] : m_bricks) {
            m_changed.insert(key);
        }
    }
    m_bricks.clear();
    m_count = 0;
    m_revision = 0;
}

u64 Volume::revision() const {
    // An id source, not state: results never depend on its values, only on them being unique.
    static std::atomic<u64> next{1};
    if (m_revision == 0) {
        m_revision = next.fetch_add(1, std::memory_order_relaxed);
    }
    return m_revision;
}

const Brick* Volume::find_brick(IVec3 brick) const {
    const auto it = m_bricks.find(brick_key(brick));
    return it == m_bricks.end() ? nullptr : &it->second;
}

void Volume::put_brick(IVec3 brick, Brick b) {
    const u64 key = brick_key(brick);
    Brick& dst = brick_for_write(key);
    const u32 before = dst.count_nonzero();
    dst = std::move(b);
    after_write(key, dst, before);
}

std::vector<IVec3> Volume::sorted_bricks() const {
    std::vector<u64> keys;
    keys.reserve(m_bricks.size());
    for (const auto& [key, b] : m_bricks) {
        keys.push_back(key);
    }
    std::sort(keys.begin(), keys.end());
    std::vector<IVec3> out;
    out.reserve(keys.size());
    for (const u64 k : keys) {
        out.push_back(brick_from_key(k));
    }
    return out;
}

} // namespace vf::voxel

namespace vf::voxel {

void Volume::track_changes(bool on) {
    m_track_changes = on;
    m_changed.clear();
    if (on) {
        for (const auto& [key, b] : m_bricks) {
            m_changed.insert(key);
        }
    }
}

void Volume::take_changes(std::vector<u64>* out) {
    out->assign(m_changed.begin(), m_changed.end());
    std::sort(out->begin(), out->end());
    m_changed.clear();
}

} // namespace vf::voxel

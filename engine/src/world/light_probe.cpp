#include "world/light_probe.h"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <limits>

namespace vf::world {
namespace {

constexpr i32 kUnknown = std::numeric_limits<i32>::max(), kNoRoof = std::numeric_limits<i32>::min();
constexpr i32 kMiddle = 16;
constexpr u8 kOpaque = 255;

u32 local(IVec3 p) {
    return voxel::local_index(static_cast<u32>(p.x & 31), static_cast<u32>(p.y & 31),
                              static_cast<u32>(p.z & 31));
}

} // namespace

LightProbe::LightProbe(const VoxelWorld& world, std::span<const LightTraits> traits)
    : m_world(world), m_traits(traits), m_steps(32768), m_roof(1024) {
    for (std::vector<u16>& q : m_queue) {
        q.reserve(1024);
    }
}

const voxel::Brick* LightProbe::brick(IVec3 chunk) const {
    const Chunk* c = m_world.resolve(m_world.find_chunk(chunk));
    const ChannelData* d = c ? c->channel(kBlocks) : nullptr;
    const voxel::Brick* b = d ? d->brick() : nullptr;
    return b && !b->empty() ? b : nullptr;
}

const LightProbe::Near& LightProbe::near(IVec3 chunk) {
    for (usize i = m_near.size(); i-- > 0;) { // points of a batch are often close to the one before
        if (m_near[i].chunk == chunk) {
            return m_near[i];
        }
    }
    if (m_near.size() == kMaxNear) {
        m_near.clear();
    }
    Near& n = m_near.emplace_back();
    n.chunk = chunk;
    n.brick = brick(chunk);
    if (!n.brick) {
        return n;
    }
    const voxel::Brick& b = *n.brick;
    const auto shines = [&](u16 v) {
        const u8* e = m_traits[v].emit;
        return (e[0] | e[1] | e[2]) != 0;
    };
    const auto add = [&](u16 v, u32 index) {
        Lamp l{IVec3{chunk.x * 32, chunk.y * 32, chunk.z * 32} + IVec3{static_cast<i32>(index & 31),
                                                                       static_cast<i32>(index >> 10),
                                                                       static_cast<i32>(index >> 5 & 31)},
               {}};
        for (u32 c = 0; c < 3; ++c) {
            l.emit[c] = m_traits[v].emit[c];
            n.brightest[c] = std::max(n.brightest[c], l.emit[c]);
        }
        if (n.lamps.size() < kMaxLamps) {
            n.lamps.push_back(l);
        } else {
            n.many = true;
        }
    };
    if (b.mode() == voxel::Brick::Mode::Uniform) {
        u16 v = 0;
        for (u32 i = 0; b.uniform_value(&v) && shines(v) && i <= kMaxLamps; ++i) {
            add(v, i);
        }
        return n;
    }
    if (b.mode() == voxel::Brick::Mode::Raw16) {
        for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
            if (shines(b.raw()[i])) {
                add(b.raw()[i], i);
            }
        }
        return n;
    }
    // Whole words of indices at once: lamps are few.
    const u32 bits = b.bits(), per_word = 64 / bits;
    const u64 ones = ~u64{0} / ((u64{1} << bits) - 1); // the lowest bit of every index
    for (usize k = 0; k < b.palette().size(); ++k) {
        const u16 v = b.palette()[k];
        if (!shines(v)) {
            continue;
        }
        const u64 all = ones * k;
        for (usize w = 0; w < b.words().size(); ++w) {
            u64 same = ~(b.words()[w] ^ all);
            for (u32 s = 1; s < bits; s *= 2) { // all bits of an index into its lowest one
                same &= same >> s;
            }
            for (same &= ones; same != 0; same &= same - 1) {
                add(v, static_cast<u32>(w) * per_word + static_cast<u32>(std::countr_zero(same)) / bits);
            }
        }
    }
    return n;
}

const LightProbe::Column& LightProbe::column(i32 cx, i32 cz) {
    if (m_last < m_columns.size() && m_columns[m_last].x == cx && m_columns[m_last].z == cz) {
        return m_columns[m_last];
    }
    for (m_last = 0; m_last < m_columns.size(); ++m_last) {
        if (m_columns[m_last].x == cx && m_columns[m_last].z == cz) {
            return m_columns[m_last];
        }
    }
    if (m_columns.size() == kMaxColumns) {
        m_columns.clear();
    }
    m_last = m_columns.size();
    Column& c = m_columns.emplace_back();
    c.x = cx, c.z = cz;
    const WorldHeight h = m_world.height();
    for (i32 y = h.max_y >> 5; y >= h.min_y >> 5; --y) {
        if (const voxel::Brick* b = brick({cx, y, cz})) {
            c.bricks.emplace_back(y, b);
        }
    }
    return c;
}

bool LightProbe::open_above(IVec3 p, u32 cell) {
    i32& roof = m_roof[cell & 1023];
    if (roof == kUnknown) {
        roof = kNoRoof;
        for (const auto& [cy, b] : column(p.x >> 5, p.z >> 5).bricks) {
            if (cy < m_base.y >> 5) { // below everything that is asked for
                break;
            }
            for (i32 y = 31; y >= 0 && roof == kNoRoof; --y) {
                if (m_traits[b->get(local({p.x, y, p.z}))].holds) {
                    roof = cy * 32 + y + 1;
                }
            }
            if (roof != kNoRoof) {
                break;
            }
        }
    }
    return p.y >= roof;
}

bool LightProbe::read(IVec3 p, u8 out[4]) {
    std::fill_n(out, 4, u8{0});
    if (!m_world.find_chunk(VoxelWorld::chunk_of(p)).valid()) {
        return false;
    }
    m_base = p - IVec3{kMiddle, kMiddle, kMiddle};
    const IVec3 corner = VoxelWorld::chunk_of(m_base);
    const IVec3 off = m_base - IVec3{corner.x * 32, corner.y * 32, corner.z * 32};
    const voxel::Brick* bricks[8];
    i32 brightest[3] = {}; // that any lamp around may be here, whatever stands between
    for (i32 i = 0; i < 8; ++i) {
        const Near& n = near(corner + IVec3{i & 1, i >> 2, i >> 1 & 1});
        bricks[i] = n.brick;
        for (u32 c = 0; c < 3 && n.many; ++c) {
            brightest[c] = std::max(brightest[c], i32{n.brightest[c]});
        }
        for (const Lamp& l : n.lamps) {
            const IVec3 d = l.at - p;
            const i32 away = std::abs(d.x) + std::abs(d.y) + std::abs(d.z);
            for (u32 c = 0; c < 3; ++c) {
                brightest[c] = std::max(brightest[c], l.emit[c] - away);
            }
        }
    }
    std::fill(m_steps.begin(), m_steps.end(), u8{255});
    std::fill(m_roof.begin(), m_roof.end(), kUnknown);
    for (std::vector<u16>& q : m_queue) {
        q.clear();
    }
    constexpr u32 kStart = kMiddle | kMiddle << 5 | kMiddle << 10; // x, z, y
    m_steps[kStart] = 0;
    m_queue[0].push_back(static_cast<u16>(kStart));
    bool sky = false;
    i32 lamp[3] = {};
    // The nearest ones first: the first voxel under the open sky gives the most of it.
    for (i32 lost = 0; lost <= kReach; ++lost) {
        std::vector<u16>& q = m_queue[static_cast<usize>(lost)];
        for (usize head = 0; head < q.size(); ++head) {
            const u32 cell = q[head];
            if (m_steps[cell] != lost) {
                continue; // reached on a better way
            }
            const IVec3 w{static_cast<i32>(cell & 31), static_cast<i32>(cell >> 10),
                          static_cast<i32>(cell >> 5 & 31)};
            const IVec3 in = w + off;
            const voxel::Brick* b = bricks[(in.x >> 5) | (in.z >> 5) << 1 | (in.y >> 5) << 2];
            const LightTraits& t = m_traits[b ? b->get(local(in)) : 0];
            if (!sky && !t.holds && open_above(m_base + w, cell)) {
                sky = true;
                out[0] = static_cast<u8>(15 - lost);
            }
            for (u32 c = 0; c < 3; ++c) {
                lamp[c] = std::max(lamp[c], t.emit[c] - lost);
            }
            const i32 next = lost + t.cost;
            if (t.cost == kOpaque || next > kReach) {
                continue; // no light comes in here
            }
            constexpr u32 kSteps[6] = {1, 0u - 1, 32, 0u - 32, 1024, 0u - 1024};
            for (const u32 step : kSteps) { // 14 steps from the middle: never over the edge
                u8& known = m_steps[cell + step];
                if (next < known) {
                    known = static_cast<u8>(next);
                    m_queue[static_cast<usize>(next)].push_back(static_cast<u16>(cell + step));
                }
            }
        }
        const auto done = [&](u32 c) { return lamp[c] >= brightest[c]; };
        if (sky && done(0) && done(1) && done(2)) {
            break;
        }
    }
    for (u32 c = 0; c < 3; ++c) {
        out[c + 1] = static_cast<u8>(lamp[c]);
    }
    return true;
}

} // namespace vf::world

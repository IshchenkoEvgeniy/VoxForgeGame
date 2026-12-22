#include "entity/spatial.h"

#include "voxel/volume.h"

#include <algorithm>
#include <cmath>

namespace vf::entity {
namespace {

constexpr f64 kLimit = static_cast<f64>(voxel::kCoordLimit - 1);

i32 chunk_at(f64 v) {
    return static_cast<i32>(std::floor(v)) >> voxel::kBrickShift;
}

u32 hash_chunk(IVec3 c) {
    u64 h = static_cast<u32>(c.x) * 0x9E3779B97F4A7C15ull;
    h = (h ^ static_cast<u32>(c.y)) * 0xBF58476D1CE4E5B9ull;
    h = (h ^ static_cast<u32>(c.z)) * 0x94D049BB133111EBull;
    return static_cast<u32>(h >> 32);
}

} // namespace

i32 SpatialIndex::chunk_of(f64 v) {
    return chunk_at(std::clamp(v, -kLimit, kLimit));
}

void SpatialIndex::clear() {
    m_largest = 0;
    m_added.clear();
    m_items.clear();
    m_cell_of.clear();
    m_cells.clear();
    std::fill(m_table.begin(), m_table.end(), 0u);
}

u32 SpatialIndex::slot_of(IVec3 c) const {
    const u32 mask = static_cast<u32>(m_table.size()) - 1;
    u32 s = hash_chunk(c) & mask;
    while (m_table[s] != 0 && !(m_cells[m_table[s] - 1].chunk == c)) {
        s = (s + 1) & mask;
    }
    return s;
}

void SpatialIndex::grow_table() {
    m_table.assign(std::max<usize>(256, m_table.size() * 2), 0u);
    for (u32 i = 0; i < m_cells.size(); ++i) {
        m_table[slot_of(m_cells[i].chunk)] = i + 1;
    }
}

const SpatialIndex::Cell* SpatialIndex::find(IVec3 c) const {
    const u32 at = m_table[slot_of(c)];
    return at != 0 ? &m_cells[at - 1] : nullptr;
}

void SpatialIndex::add(VfEntity e, const VfDVec3& p, f32 width, f32 height) {
    if (!(std::abs(p.x) < kLimit && std::abs(p.y) < kLimit && std::abs(p.z) < kLimit)) {
        return;
    }
    const IVec3 c{chunk_at(p.x), chunk_at(p.y), chunk_at(p.z)};
    u32 cell;
    if (!m_cell_of.empty() && m_cells[m_cell_of.back()].chunk == c) { // neighbours in a table often are
        cell = m_cell_of.back();
    } else {
        if ((m_cells.size() + 1) * 2 > m_table.size()) {
            grow_table();
        }
        const u32 s = slot_of(c);
        if (m_table[s] == 0) {
            m_cells.push_back({c});
            m_table[s] = static_cast<u32>(m_cells.size());
        }
        cell = m_table[s] - 1;
    }
    ++m_cells[cell].count;
    m_cell_of.push_back(cell);
    m_largest = std::max({m_largest, width, height});
    m_added.push_back({p, e, width, height});
}

void SpatialIndex::build() {
    u32 at = 0;
    for (Cell& c : m_cells) {
        c.begin = at;
        at += c.count;
        c.count = 0;
    }
    m_items.resize(m_added.size());
    for (usize i = 0; i < m_added.size(); ++i) {
        Cell& c = m_cells[m_cell_of[i]];
        m_items[c.begin + c.count++] = m_added[i];
    }
}

f64 SpatialIndex::distance(f64 squared) {
    return std::sqrt(squared);
}

bool SpatialIndex::range(const VfNearQuery& q, IVec3* lo, IVec3* hi) {
    const f64 r = std::min(static_cast<f64>(q.radius), static_cast<f64>(VF_NEAR_MAX_RADIUS));
    if (!(r >= 0 && std::abs(q.center.x) < 2 * kLimit && std::abs(q.center.y) < 2 * kLimit &&
          std::abs(q.center.z) < 2 * kLimit)) {
        return false;
    }
    *lo = {chunk_at(q.center.x - r), chunk_at(q.center.y - r), chunk_at(q.center.z - r)};
    *hi = {chunk_at(q.center.x + r), chunk_at(q.center.y + r), chunk_at(q.center.z + r)};
    return true;
}

// A heap with the farthest hit on top: the best `max` stay, without memory of its own.
void SpatialIndex::insert(VfNearHit* heap, u32* n, u32 max, const VfNearHit& h) {
    if (*n == max) {
        if (!closer(h, heap[0])) {
            return;
        }
        std::pop_heap(heap, heap + *n, closer);
        heap[*n - 1] = h;
    } else {
        heap[(*n)++] = h;
    }
    std::push_heap(heap, heap + *n, closer);
}

void SpatialIndex::sort_hits(VfNearHit* heap, u32 n) {
    std::sort_heap(heap, heap + n, closer);
}

} // namespace vf::entity

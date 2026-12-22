#pragma once

#include "vf/vf_api.h"

#include "core/math.h"
#include "core/types.h"

#include <vector>

// Which entities are near a point (docs/architecture/03-ecs-and-simulation.md, "Сущности в мире").
// Rebuilt from the transforms at the start of every tick in O(entities), read-only during the phases:
// any number of tasks may search. The answers do not depend on the order of insertion.
namespace vf::entity {

class SpatialIndex {
  public:
    struct Item {
        VfDVec3 pos;
        VfEntity entity;
        f32 width = 0, height = 0; // of its core:body; 0: none
    };
    struct Cell { // a chunk with entities
        IVec3 chunk;
        u32 begin = 0, count = 0; // in items()
    };

    void clear();
    // Positions outside the world's coordinates (or not a number) are left out.
    void add(VfEntity e, const VfDVec3& pos, f32 width = 0, f32 height = 0);
    void build(); // after the last add

    const std::vector<Cell>& cells() const { return m_cells; }
    const std::vector<Item>& items() const { return m_items; }

    // The nearest q.max entities within q.radius that `accept` takes; nearest first, then by id.
    template <class F> u32 near(const VfNearQuery& q, VfNearHit* out, F&& accept) const;

    // Calls fn(item) for everything in the chunks that the box touches, in no useful order.
    template <class F> void each_in(const f64 lo[3], const f64 hi[3], F&& fn) const;
    f32 largest() const { return m_largest; } // the longest side of a body

  private:
    static i32 chunk_of(f64 v);
    template <class F> void each_cell(IVec3 lo, IVec3 hi, F&& look) const;
    const Cell* find(IVec3 chunk) const;
    static f64 distance(f64 squared);
    static bool closer(const VfNearHit& a, const VfNearHit& b) {
        return a.distance != b.distance ? a.distance < b.distance : a.entity < b.entity;
    }
    static void insert(VfNearHit* heap, u32* n, u32 max, const VfNearHit& h);
    static void sort_hits(VfNearHit* heap, u32 n);
    static bool range(const VfNearQuery& q, IVec3* lo, IVec3* hi);

    std::vector<Item> m_added, m_items;
    std::vector<u32> m_cell_of; // by m_added
    std::vector<Cell> m_cells;
    std::vector<u32> m_table; // open addressing: index into m_cells + 1
    f32 m_largest = 0;
    u32 slot_of(IVec3 chunk) const;
    void grow_table();
};

template <class F> u32 SpatialIndex::near(const VfNearQuery& q, VfNearHit* out, F&& accept) const {
    IVec3 lo, hi;
    if (q.max == 0 || m_cells.empty() || !range(q, &lo, &hi)) {
        return 0;
    }
    const f64 r = static_cast<f64>(q.radius);
    u32 n = 0;
    const auto look = [&](const Cell& c) {
        for (u32 i = c.begin; i < c.begin + c.count; ++i) {
            const Item& it = m_items[i];
            const f64 x = it.pos.x - q.center.x, y = it.pos.y - q.center.y, z = it.pos.z - q.center.z;
            const f64 d2 = x * x + y * y + z * z;
            if (d2 <= r * r && accept(it.entity)) {
                insert(out, &n, q.max, VfNearHit{it.entity, static_cast<f32>(distance(d2)), 0});
            }
        }
    };
    each_cell(lo, hi, look);
    sort_hits(out, n);
    return n;
}

template <class F> void SpatialIndex::each_in(const f64 lo[3], const f64 hi[3], F&& fn) const {
    if (m_cells.empty()) {
        return;
    }
    each_cell({chunk_of(lo[0]), chunk_of(lo[1]), chunk_of(lo[2])},
              {chunk_of(hi[0]), chunk_of(hi[1]), chunk_of(hi[2])}, [&](const Cell& c) {
                  for (u32 i = c.begin; i < c.begin + c.count; ++i) {
                      fn(m_items[i]);
                  }
              });
}

template <class F> void SpatialIndex::each_cell(IVec3 lo, IVec3 hi, F&& look) const {
    const u64 wanted = static_cast<u64>(hi.x - lo.x + 1) * static_cast<u64>(hi.y - lo.y + 1) *
                       static_cast<u64>(hi.z - lo.z + 1);
    if (wanted >= m_cells.size()) {
        for (const Cell& c : m_cells) {
            if (c.chunk.x >= lo.x && c.chunk.x <= hi.x && c.chunk.y >= lo.y && c.chunk.y <= hi.y &&
                c.chunk.z >= lo.z && c.chunk.z <= hi.z) {
                look(c);
            }
        }
    } else {
        for (i32 y = lo.y; y <= hi.y; ++y) {
            for (i32 z = lo.z; z <= hi.z; ++z) {
                for (i32 x = lo.x; x <= hi.x; ++x) {
                    if (const Cell* c = find({x, y, z})) {
                        look(*c);
                    }
                }
            }
        }
    }
}

} // namespace vf::entity

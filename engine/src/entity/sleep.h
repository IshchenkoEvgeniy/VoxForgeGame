#pragma once

#include "vf/vf_api.h"

#include "core/math.h"
#include "core/types.h"
#include "ecs/world.h"

#include <deque>
#include <unordered_map>
#include <vector>

// Entities of chunks that are not loaded (docs/architecture/03-ecs-and-simulation.md, "Сущности в
// мире"; ADR-056): their components are kept as bytes with the layout they were written with, so a hot
// reload may change components meanwhile. References to entities are kept as numbers (core:persistent).
namespace vf::entity {

// Turns a live entity into its number and back; 0: none.
struct References {
    u64 (*number_of)(void* user, VfEntity e) = nullptr;
    VfEntity (*entity_of)(void* user, u64 number) = nullptr;
    void* user = nullptr;
};

class SleepStore {
  public:
    // Takes the saved components of `e`; the caller destroys it.
    void put(const ecs::World& world, VfEntity e, u64 number, IVec3 chunk, const References& refs);
    // Spawns everything that sleeps in the chunk, by number. Their references still hold numbers until
    // resolve().
    void wake(ecs::World& world, u64 chunk_key, std::vector<std::pair<u64, VfEntity>>* woken);
    static void resolve(ecs::World& world, VfEntity e, const References& refs);

    void clear();
    bool contains(u64 number) const { return m_chunk_of.contains(number); }
    bool chunk_of(u64 number, IVec3* out) const;
    bool in_chunk(u64 chunk_key) const { return m_chunks.contains(chunk_key); }
    std::vector<u64> chunks() const; // keys, sorted
    usize count() const { return m_chunk_of.size(); }
    u64 hash(u64 h) const; // independent of when and in which order they fell asleep

  private:
    struct Value {
        u32 type; // into m_types
        std::vector<u8> bytes;
    };
    struct Sleeper {
        u64 number;
        std::vector<Value> values;
    };
    u32 type_of(const ecs::ComponentEntry& c);

    std::deque<reflect::TypeInfo> m_types; // every layout that something sleeps with
    std::unordered_map<u64, std::vector<Sleeper>> m_chunks;
    std::unordered_map<u64, u64> m_chunk_of; // number -> chunk key
};

} // namespace vf::entity

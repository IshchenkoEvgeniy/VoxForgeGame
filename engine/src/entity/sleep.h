#pragma once

#include "vf/vf_api.h"

#include "core/math.h"
#include "core/types.h"
#include "ecs/world.h"

#include <memory>
#include <unordered_map>
#include <vector>

// Entities of chunks that are not loaded (docs/architecture/03-ecs-and-simulation.md, "Сущности в
// мире"; ADR-056): their components are kept as bytes with the layout they were written with, so a hot
// reload may change components meanwhile. References to entities are kept as numbers (core:persistent).
// Saves use the same form for all entities (state_file.h, ADR-076).
namespace vf::entity {

// Turns a live entity into its number and back; 0: none.
struct References {
    u64 (*number_of)(void* user, VfEntity e) = nullptr;
    VfEntity (*entity_of)(void* user, u64 number) = nullptr;
    void* user = nullptr;
};

// The components of one entity: structs in the layout types[type], one after the other (nothing for a tag).
struct StoredEntity {
    struct Value {
        u32 type = 0;
        u32 offset = 0; // in `bytes`
    };
    u64 number = 0;
    u64 since = 0; // the tick it fell asleep; 0: unknown, or awake (saves)
    std::vector<Value> values;
    std::vector<u8> bytes;
};
using StoredTypes = std::vector<std::shared_ptr<const reflect::TypeInfo>>;
// Sleepers of a chunk, by number. Shared with snapshots: copied before a change while one exists.
using StoredChunk = std::shared_ptr<std::vector<StoredEntity>>;

// `value` with every entity in it replaced by its number, and back.
void to_numbers(const reflect::TypeInfo& type, u8* value, const References& refs);
void to_entities(const reflect::TypeInfo& type, u8* value, const References& refs);

class SleepStore {
  public:
    // The saved components of `e`; types are those of types().
    StoredEntity pack(const ecs::World& world, VfEntity e, u64 number, const References& refs);
    u32 type_index(const reflect::TypeInfo& type); // into types(); adds an unknown layout
    const StoredTypes& types() const { return m_types; }
    // Spawns a stored entity; its references still hold numbers until resolve(). Components that do not
    // exist any more, or are not saved any more, are left out.
    static VfEntity spawn(ecs::World& world, const StoredEntity& s, const StoredTypes& types);
    static void resolve(ecs::World& world, VfEntity e, const References& refs);

    // Takes the saved components of `e`; the caller destroys it.
    void put(const ecs::World& world, VfEntity e, u64 number, IVec3 chunk, const References& refs,
             u64 tick = 0);
    struct Woken {
        u64 number;
        VfEntity id;
        u64 since;
    };
    // Spawns everything that sleeps in the chunk, by number, without resolve().
    void wake(ecs::World& world, u64 chunk_key, std::vector<Woken>* woken);

    void clear();
    std::vector<std::pair<u64, StoredChunk>> all() const; // by chunk key; costs a pointer each
    void assign(StoredTypes types, std::vector<std::pair<u64, StoredChunk>> chunks); // replaces everything

    bool contains(u64 number) const { return m_chunk_of.contains(number); }
    bool chunk_of(u64 number, IVec3* out) const;
    bool in_chunk(u64 chunk_key) const { return m_chunks.contains(chunk_key); }
    std::vector<u64> chunks() const; // keys, sorted
    usize count() const { return m_chunk_of.size(); }
    u64 hash(u64 h) const; // independent of when and in which order they fell asleep

  private:
    struct Known { // the layout of a component; its flecs id changes with the layout
        u64 fid = 0;
        u32 type = 0;
    };
    StoredTypes m_types;                       // every layout that something is stored with
    std::vector<Known> m_known;                // by component id
    std::vector<ecs::ComponentValue> m_values; // reused
    std::unordered_map<u64, StoredChunk> m_chunks;
    std::unordered_map<u64, u64> m_chunk_of; // number -> chunk key
};

} // namespace vf::entity

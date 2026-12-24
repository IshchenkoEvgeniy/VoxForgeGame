#pragma once

#include "vf/vf_api.h"

#include "core/types.h"
#include "reflect/reflect.h"

#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

struct ecs_world_t;
struct ecs_query_t;

// Entity-component storage of one world. flecs lives only behind this class (ADR-003): no other
// module includes flecs.h, so a replacement stays local to engine/src/ecs/.
// docs/architecture/03-ecs-and-simulation.md
namespace vf::ecs {

// A component type registered by the engine or the game. The entry (and its VfComponentId)
// survives hot reload; the flecs id changes when the layout changes (data is migrated).
struct ComponentEntry {
    VfComponentId id = 0;
    reflect::TypeInfo type;
    u64 fid = 0;      // flecs id of the component
    bool tag = false; // zero-sized: presence only, no column
};

// A term of a cached query: a component and its VF_ACCESS_* mode.
struct QueryTerm {
    VfComponentId component = 0;
    u32 access = VF_ACCESS_READ;
};
using QueryId = u32; // 0 = none

// A component and the raw bytes of one value (type.size bytes; NULL for tags).
struct ComponentValue {
    const ComponentEntry* component = nullptr;
    const void* data = nullptr;
};

// What stands for an entity in a hash instead of its id, which differs after a load. 0: a dead one.
struct EntityNames {
    u64 (*name_of)(void* user, VfEntity e) = nullptr;
    void* user = nullptr;
};

class World {
  public:
    World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    ~World();

    // ---- component types (registration happens on the main thread, outside ticks) ----

    // New name: creates the type. Same name and layout: keeps everything (hot reload). Changed
    // layout: creates a new flecs component, migrates every value field by field, deletes the old.
    VfResult register_component(const VfTypeDesc& desc, VfComponentId* out_id, std::string* error);
    const ComponentEntry* component(VfComponentId id) const;
    const ComponentEntry* find_component(std::string_view name) const;
    const std::vector<ComponentEntry*>& components() const { return m_components; }

    // ---- entities (main thread, never while systems run in parallel) ----

    // True for a live entity created through the engine API (not a flecs-internal entity).
    bool alive(VfEntity e) const;
    // Creates `n` empty entities (deterministic ids: same operation order => same ids).
    void create(u32 n, VfEntity* out);
    // Creates `n` entities with `comp_count` components; data[i] points to n values (NULL = defaults).
    void create_with(u32 n, const ComponentEntry* const* comps, const void* const* data, u32 comp_count,
                     VfEntity* out);
    void destroy(VfEntity e);
    void set(VfEntity e, const ComponentEntry& c, const void* data); // tag: data ignored
    void remove(VfEntity e, const ComponentEntry& c);
    bool has(VfEntity e, const ComponentEntry& c) const;
    const void* get(VfEntity e, const ComponentEntry& c) const; // NULL if absent or a tag
    // All engine-registered components of `e`, in VfComponentId order.
    void components_of(VfEntity e, std::vector<ComponentValue>* out) const;
    u64 entity_count() const;

    // ---- cached queries (systems) ----

    // Creates a cached query over `terms` (VF_ACCESS_*). Columns: one per READ/WRITE/OPTIONAL_*
    // term, in term order; optional columns are NULL in tables without the component. WITH and
    // WITHOUT are filters without columns. Queries survive component migration (rebuilt).
    QueryId query_create(const QueryTerm* terms, u32 n, std::string* error);
    void query_destroy(QueryId q);
    u32 query_column_count(QueryId q) const;
    // Calls fn(entities, count, columns) for every non-empty matching table, in the deterministic
    // order of the query cache (table creation order).
    template <typename Fn> void query_each(QueryId q, Fn&& fn) const;

    // ---- iteration for queries and hashing (main thread) ----

    // Calls fn(entities, count, columns) for every table that has all `with` and none of
    // `without`. columns[i] is the column of with[i] (NULL for tags). Order of tables is
    // unspecified: callers that need determinism sort by entity.
    template <typename Fn>
    void each_table(const ComponentEntry* const* with, u32 with_count, const ComponentEntry* const* without,
                    u32 without_count, Fn&& fn) const;

    // Deterministic 64-bit hash of all saved component data (VF_TYPE_FLAG_NO_SAVE excluded),
    // entities in the order of their names (none given: ids), fields by schema (padding never hashed).
    u64 hash(const EntityNames* names = nullptr) const;

    ecs_world_t* raw() const { return m_world; }

  private:
    using TableFn = void (*)(void* user, const VfEntity* entities, u32 count, void* const* columns);
    void each_table_raw(const ComponentEntry* const* with, u32 with_count,
                        const ComponentEntry* const* without, u32 without_count, TableFn fn,
                        void* user) const;
    void migrate_component(ComponentEntry& entry, reflect::TypeInfo&& type);
    u64 make_flecs_component(const reflect::TypeInfo& type) const;
    struct CachedQuery {
        std::vector<QueryTerm> terms;
        u32 columns = 0;
        ecs_query_t* query = nullptr;
    };
    void query_each_raw(QueryId q, TableFn fn, void* user) const;
    void build_query(CachedQuery& q) const;
    std::vector<CachedQuery*> m_queries; // index = id - 1; NULL = destroyed

    ecs_world_t* m_world = nullptr;
    u64 m_entity_tag = 0; // added to every engine-API entity: separates them from flecs internals
    std::vector<ComponentEntry*> m_components; // index = id - 1; stable addresses
    std::unordered_map<std::string, VfComponentId> m_by_name;
};

template <typename Fn>
void World::each_table(const ComponentEntry* const* with, u32 with_count,
                       const ComponentEntry* const* without, u32 without_count, Fn&& fn) const {
    each_table_raw(
        with, with_count, without, without_count,
        [](void* user, const VfEntity* entities, u32 count, void* const* columns) {
            (*static_cast<Fn*>(user))(entities, count, columns);
        },
        &fn);
}

template <typename Fn> void World::query_each(QueryId q, Fn&& fn) const {
    using F = std::remove_reference_t<Fn>;
    query_each_raw(
        q,
        [](void* user, const VfEntity* entities, u32 count, void* const* columns) {
            (*static_cast<F*>(user))(entities, count, columns);
        },
        const_cast<void*>(static_cast<const void*>(&fn)));
}

// Hash helper shared with resources: hashes `src` field by field (no padding).
u64 hash_value(const reflect::TypeInfo& type, const void* src, u64 h, const EntityNames* names = nullptr);
u64 hash_bytes(const void* data, usize size, u64 h);

} // namespace vf::ecs

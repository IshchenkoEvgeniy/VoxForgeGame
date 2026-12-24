#include "ecs/world.h"

#include "core/assert.h"
#include "core/log.h"
#include "core/memory.h"
#include "core/strings.h"

#include <algorithm>
#include <cstring>
#include <flecs.h>

namespace vf::ecs {
namespace {

constexpr u64 kFnvOffset = 0xcbf29ce484222325ull;
constexpr u64 kFnvPrime = 0x100000001b3ull;

bool valid_name(std::string_view name) {
    // "namespace:snake_name" (docs/rules/rust.md)
    const usize colon = name.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= name.size()) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == ':';
    });
}

// Repeats the default value of `type` n times (bulk creation without explicit data).
std::vector<u8> defaults_array(const reflect::TypeInfo& type, u32 n) {
    std::vector<u8> bytes(static_cast<usize>(type.size) * n);
    if (n > 0) {
        reflect::init_defaults(type, bytes.data());
        for (u32 i = 1; i < n; ++i) {
            std::memcpy(bytes.data() + static_cast<usize>(i) * type.size, bytes.data(), type.size);
        }
    }
    return bytes;
}

} // namespace

u64 hash_bytes(const void* data, usize size, u64 h) {
    const auto* p = static_cast<const u8*>(data);
    for (usize i = 0; i < size; ++i) {
        h = (h ^ p[i]) * kFnvPrime;
    }
    return h;
}

u64 hash_value(const reflect::TypeInfo& type, const void* src, u64 h, const EntityNames* names) {
    const auto* base = static_cast<const u8*>(src);
    for (const reflect::FieldInfo& f : type.fields) {
        if (f.type == VF_FIELD_STRING_ID) { // the text: ids depend on what was interned before
            for (u32 i = 0; i < f.array_len; ++i) {
                u32 id;
                std::memcpy(&id, base + f.offset + usize{i} * sizeof(id), sizeof(id));
                const std::string_view s = strings::get(id);
                h = hash_bytes(s.data(), s.size(), h);
                h = hash_bytes("", 1, h);
            }
            continue;
        }
        if (f.type == VF_FIELD_ENTITY && names) {
            for (u32 i = 0; i < f.array_len; ++i) {
                u64 e;
                std::memcpy(&e, base + f.offset + usize{i} * sizeof(e), sizeof(e));
                e = e == 0 ? 0 : names->name_of(names->user, e);
                h = hash_bytes(&e, sizeof(e), h);
            }
            continue;
        }
        h = hash_bytes(base + f.offset, static_cast<usize>(f.elem_size) * f.array_len, h);
    }
    return h;
}

World::World() {
    m_world = ecs_init();
    VF_VERIFY(m_world != nullptr, "flecs world creation failed");
    m_entity_tag = ecs_new(m_world);
}

World::~World() {
    for (CachedQuery* q : m_queries) {
        delete q; // flecs frees the queries themselves in ecs_fini
    }
    ecs_fini(m_world);
    for (ComponentEntry* c : m_components) {
        delete c;
    }
}

// ---- component types ----

u64 World::make_flecs_component(const reflect::TypeInfo& type) const {
    if (type.size == 0) {
        return ecs_new(m_world); // a tag is a plain id without data
    }
    ecs_component_desc_t desc{};
    desc.type.size = static_cast<ecs_size_t>(type.size);
    desc.type.alignment = static_cast<ecs_size_t>(type.align);
    return ecs_component_init(m_world, &desc);
}

VfResult World::register_component(const VfTypeDesc& desc, VfComponentId* out_id, std::string* error) {
    reflect::TypeInfo type;
    if (const VfResult r = reflect::type_from_desc(desc, &type, error); r != VF_OK) {
        return r;
    }
    if (!valid_name(type.name)) {
        *error = "component name '" + type.name + "' must look like 'namespace:snake_name'";
        return VF_ERR_INVALID_ARG;
    }
    if ((type.flags & VF_TYPE_FLAG_TAG) && type.size != 0) {
        *error =
            "component '" + type.name + "' is flagged as a tag but has size " + std::to_string(type.size);
        return VF_ERR_INVALID_ARG;
    }
    if (type.size == 0) {
        type.flags |= VF_TYPE_FLAG_TAG;
    }

    if (auto it = m_by_name.find(type.name); it != m_by_name.end()) {
        ComponentEntry& entry = *m_components[it->second - 1];
        if (reflect::same_layout(entry.type, type)) {
            entry.type = std::move(type); // docs and defaults may change freely
        } else {
            migrate_component(entry, std::move(type));
        }
        if (out_id) {
            *out_id = entry.id;
        }
        return VF_OK;
    }

    auto* entry = new ComponentEntry();
    entry->id = static_cast<VfComponentId>(m_components.size() + 1);
    entry->tag = type.size == 0;
    entry->fid = make_flecs_component(type);
    entry->type = std::move(type);
    m_components.push_back(entry);
    m_by_name.emplace(entry->type.name, entry->id);
    if (out_id) {
        *out_id = entry->id;
    }
    return VF_OK;
}

void World::migrate_component(ComponentEntry& entry, reflect::TypeInfo&& type) {
    // flecs cannot change the size of a component in place: build a new one, move every value
    // over (field by field, by name) and delete the old one. Runs at a tick boundary (hot reload).
    const u64 old_fid = entry.fid;
    const reflect::TypeInfo old_type = std::move(entry.type);
    const bool old_tag = entry.tag;
    entry.type = std::move(type);
    entry.tag = entry.type.size == 0;
    entry.fid = make_flecs_component(entry.type);

    // Collect first: the storage must not change while it is being iterated.
    std::vector<VfEntity> entities;
    std::vector<u8> old_values;
    {
        ComponentEntry old_entry;
        old_entry.fid = old_fid;
        old_entry.tag = old_tag;
        old_entry.type.size = old_type.size; // ecs_field_w_size checks it in debug builds
        const ComponentEntry* with[] = {&old_entry};
        each_table(with, 1, nullptr, 0, [&](const VfEntity* ents, u32 count, void* const* columns) {
            entities.insert(entities.end(), ents, ents + count);
            if (!old_tag) {
                const auto* bytes = static_cast<const u8*>(columns[0]);
                old_values.insert(old_values.end(), bytes, bytes + static_cast<usize>(count) * old_type.size);
            }
        });
    }

    std::vector<std::string> notes;
    std::vector<u8> value(entry.type.size);
    for (usize i = 0; i < entities.size(); ++i) {
        if (!entry.tag) {
            if (old_tag) {
                reflect::init_defaults(entry.type, value.data());
            } else {
                reflect::migrate(old_type, old_values.data() + i * old_type.size, entry.type, value.data(),
                                 i == 0 ? &notes : nullptr);
            }
        }
        set(entities[i], entry, value.data());
        ecs_remove_id(m_world, entities[i], old_fid);
    }
    // Cached queries reference flecs ids: drop them before the old component goes away and
    // rebuild them against the new one.
    for (CachedQuery* q : m_queries) {
        if (q && q->query) {
            ecs_query_fini(q->query);
            q->query = nullptr;
        }
    }
    ecs_delete(m_world, old_fid);
    for (CachedQuery* q : m_queries) {
        if (q) {
            build_query(*q);
        }
    }

    for (const std::string& n : notes) {
        VF_WARN("ecs", "component '{}' layout changed: {}", entry.type.name, n);
    }
    VF_INFO("ecs", "component '{}' migrated to the new layout ({} entities)", entry.type.name,
            entities.size());
}

const ComponentEntry* World::component(VfComponentId id) const {
    return id >= 1 && id <= m_components.size() ? m_components[id - 1] : nullptr;
}

const ComponentEntry* World::find_component(std::string_view name) const {
    auto it = m_by_name.find(std::string(name));
    return it == m_by_name.end() ? nullptr : m_components[it->second - 1];
}

// ---- entities ----

bool World::alive(VfEntity e) const {
    if (e == 0 || (e & ECS_ID_FLAGS_MASK) != 0) {
        return false;
    }
    return ecs_is_alive(m_world, e) && ecs_has_id(m_world, e, m_entity_tag);
}

void World::create(u32 n, VfEntity* out) {
    create_with(n, nullptr, nullptr, 0, out);
}

void World::create_with(u32 n, const ComponentEntry* const* comps, const void* const* data, u32 comp_count,
                        VfEntity* out) {
    if (n == 0) {
        return;
    }
    VF_VERIFY(comp_count + 1 <= FLECS_ID_DESC_MAX, "too many components in one spawn");
    std::vector<std::vector<u8>> defaults;
    void* columns[FLECS_ID_DESC_MAX] = {};
    ecs_bulk_desc_t desc{};
    desc.count = static_cast<int32_t>(n);
    desc.ids[0] = m_entity_tag;
    for (u32 i = 0; i < comp_count; ++i) {
        desc.ids[i + 1] = comps[i]->fid;
        if (comps[i]->tag) {
            continue; // tags carry no data
        }
        if (data && data[i]) {
            columns[i + 1] = const_cast<void*>(data[i]); // flecs copies, never writes the source
        } else {
            columns[i + 1] = defaults.emplace_back(defaults_array(comps[i]->type, n)).data();
        }
    }
    desc.data = columns;
    const ecs_entity_t* created = ecs_bulk_init(m_world, &desc);
    std::memcpy(out, created, sizeof(VfEntity) * n);
}

void World::destroy(VfEntity e) {
    ecs_delete(m_world, e);
}

void World::set(VfEntity e, const ComponentEntry& c, const void* data) {
    if (c.tag) {
        ecs_add_id(m_world, e, c.fid);
    } else {
        ecs_set_id(m_world, e, c.fid, c.type.size, data);
    }
}

void World::remove(VfEntity e, const ComponentEntry& c) {
    ecs_remove_id(m_world, e, c.fid);
}

bool World::has(VfEntity e, const ComponentEntry& c) const {
    return ecs_has_id(m_world, e, c.fid);
}

const void* World::get(VfEntity e, const ComponentEntry& c) const {
    return c.tag ? nullptr : ecs_get_id(m_world, e, c.fid);
}

void World::components_of(VfEntity e, std::vector<ComponentValue>* out) const {
    out->clear();
    for (const ComponentEntry* c : m_components) {
        if (ecs_has_id(m_world, e, c->fid)) {
            out->push_back(ComponentValue{c, get(e, *c)});
        }
    }
}

u64 World::entity_count() const {
    return static_cast<u64>(ecs_count_id(m_world, m_entity_tag));
}

// ---- cached queries ----

namespace {
bool has_column(u32 access) {
    return access == VF_ACCESS_READ || access == VF_ACCESS_WRITE || access == VF_ACCESS_OPTIONAL_READ ||
           access == VF_ACCESS_OPTIONAL_WRITE;
}
} // namespace

QueryId World::query_create(const QueryTerm* terms, u32 n, std::string* error) {
    error->clear();
    if (n + 1 > FLECS_TERM_COUNT_MAX) {
        *error = "at most " + std::to_string(FLECS_TERM_COUNT_MAX - 1) + " terms per query";
        return 0;
    }
    auto* q = new CachedQuery();
    for (u32 i = 0; i < n; ++i) {
        const ComponentEntry* c = component(terms[i].component);
        if (!c) {
            *error =
                "term " + std::to_string(i) + ": unknown component id " + std::to_string(terms[i].component);
        } else if (terms[i].access < VF_ACCESS_READ || terms[i].access > VF_ACCESS_WITHOUT) {
            *error = "term '" + c->type.name + "': unknown access " + std::to_string(terms[i].access);
        } else if (c->tag && has_column(terms[i].access)) {
            *error = "term '" + c->type.name + "' is a tag: it has no data, filter on it with WITH/WITHOUT";
        } else {
            for (u32 k = 0; k < i; ++k) {
                if (terms[k].component == terms[i].component) {
                    *error = "component '" + c->type.name + "' appears twice in one query";
                }
            }
        }
        if (!error->empty()) {
            delete q;
            return 0;
        }
        q->terms.push_back(terms[i]);
        q->columns += has_column(terms[i].access) ? 1 : 0;
    }
    build_query(*q);
    for (usize i = 0; i < m_queries.size(); ++i) {
        if (!m_queries[i]) {
            m_queries[i] = q;
            return static_cast<QueryId>(i + 1);
        }
    }
    m_queries.push_back(q);
    return static_cast<QueryId>(m_queries.size());
}

void World::build_query(CachedQuery& q) const {
    // Field 0 is the engine's entity tag; column terms come first so that field index = column + 1.
    ecs_query_desc_t desc{};
    desc.cache_kind = EcsQueryCacheAuto;
    u32 t = 0;
    desc.terms[t].id = m_entity_tag;
    desc.terms[t++].inout = static_cast<int16_t>(EcsInOutNone);
    for (int pass = 0; pass < 2; ++pass) {
        for (const QueryTerm& term : q.terms) {
            if (has_column(term.access) != (pass == 0)) {
                continue;
            }
            ecs_term_t& et = desc.terms[t++];
            et.id = component(term.component)->fid;
            switch (term.access) {
            case VF_ACCESS_READ:
                et.inout = static_cast<int16_t>(EcsIn);
                break;
            case VF_ACCESS_WRITE:
                et.inout = static_cast<int16_t>(EcsInOut);
                break;
            case VF_ACCESS_OPTIONAL_READ:
                et.inout = static_cast<int16_t>(EcsIn);
                et.oper = static_cast<int16_t>(EcsOptional);
                break;
            case VF_ACCESS_OPTIONAL_WRITE:
                et.inout = static_cast<int16_t>(EcsInOut);
                et.oper = static_cast<int16_t>(EcsOptional);
                break;
            case VF_ACCESS_WITH:
                et.inout = static_cast<int16_t>(EcsInOutNone);
                break;
            default: // VF_ACCESS_WITHOUT
                et.inout = static_cast<int16_t>(EcsInOutNone);
                et.oper = static_cast<int16_t>(EcsNot);
                break;
            }
        }
    }
    q.query = ecs_query_init(m_world, &desc);
    VF_VERIFY(q.query != nullptr, "flecs query creation failed");
}

void World::query_destroy(QueryId id) {
    if (id == 0 || id > m_queries.size() || !m_queries[id - 1]) {
        return;
    }
    CachedQuery* q = m_queries[id - 1];
    if (q->query) {
        ecs_query_fini(q->query);
    }
    delete q;
    m_queries[id - 1] = nullptr;
}

u32 World::query_column_count(QueryId id) const {
    return id >= 1 && id <= m_queries.size() && m_queries[id - 1] ? m_queries[id - 1]->columns : 0;
}

void World::query_each_raw(QueryId id, TableFn fn, void* user) const {
    if (id == 0 || id > m_queries.size() || !m_queries[id - 1]) {
        return;
    }
    const CachedQuery& q = *m_queries[id - 1];
    void* columns[FLECS_TERM_COUNT_MAX] = {};
    u32 sizes[FLECS_TERM_COUNT_MAX] = {};
    u32 c = 0;
    for (const QueryTerm& term : q.terms) {
        if (has_column(term.access)) {
            sizes[c++] = component(term.component)->type.size;
        }
    }
    ecs_iter_t it = ecs_query_iter(m_world, q.query);
    while (ecs_query_next(&it)) {
        if (it.count == 0) {
            continue;
        }
        for (u32 i = 0; i < q.columns; ++i) {
            const auto field = static_cast<int8_t>(i + 1);
            columns[i] = ecs_field_is_set(&it, field) ? ecs_field_w_size(&it, sizes[i], field) : nullptr;
        }
        fn(user, it.entities, static_cast<u32>(it.count), columns);
    }
}

// ---- iteration ----

void World::each_table_raw(const ComponentEntry* const* with, u32 with_count,
                           const ComponentEntry* const* without, u32 without_count, TableFn fn,
                           void* user) const {
    VF_VERIFY(1 + with_count + without_count <= FLECS_TERM_COUNT_MAX, "too many terms in one query");
    ecs_query_desc_t desc{};
    desc.cache_kind = EcsQueryCacheNone;
    u32 t = 0;
    desc.terms[t].id = m_entity_tag;
    desc.terms[t++].inout = static_cast<int16_t>(EcsInOutNone);
    for (u32 i = 0; i < with_count; ++i) {
        desc.terms[t].id = with[i]->fid;
        desc.terms[t++].inout = static_cast<int16_t>(with[i]->tag ? EcsInOutNone : EcsIn);
    }
    for (u32 i = 0; i < without_count; ++i) {
        desc.terms[t].id = without[i]->fid;
        desc.terms[t].inout = static_cast<int16_t>(EcsInOutNone);
        desc.terms[t++].oper = static_cast<int16_t>(EcsNot);
    }
    ecs_query_t* q = ecs_query_init(m_world, &desc);
    VF_VERIFY(q != nullptr, "flecs query creation failed");

    void* columns[FLECS_TERM_COUNT_MAX] = {};
    ecs_iter_t it = ecs_query_iter(m_world, q);
    while (ecs_query_next(&it)) {
        for (u32 i = 0; i < with_count; ++i) {
            columns[i] = with[i]->tag ? nullptr
                                      : ecs_field_w_size(&it, with[i]->type.size, static_cast<int8_t>(i + 1));
        }
        fn(user, it.entities, static_cast<u32>(it.count), columns);
    }
    ecs_query_fini(q);
}

u64 World::hash(const EntityNames* names) const {
    struct Row {
        u64 name;
        VfEntity entity; // two entities may carry the same number
        const void* data;
    };
    const auto by_name = [](const Row& a, const Row& b) {
        return a.name != b.name ? a.name < b.name : a.entity < b.entity;
    };
    const auto name = [&](VfEntity e) { return names ? names->name_of(names->user, e) : e; };
    u64 h = kFnvOffset;
    std::vector<Row> rows;

    // Entity set: catches entities without saved components and id drift.
    each_table(nullptr, 0, nullptr, 0, [&](const VfEntity* ents, u32 count, void* const*) {
        for (u32 i = 0; i < count; ++i) {
            rows.push_back(Row{name(ents[i]), ents[i], nullptr});
        }
    });
    std::sort(rows.begin(), rows.end(), by_name);
    for (const Row& r : rows) {
        h = hash_bytes(&r.name, sizeof(r.name), h);
    }

    for (const ComponentEntry* c : m_components) {
        if (c->type.flags & VF_TYPE_FLAG_NO_SAVE) {
            continue;
        }
        rows.clear();
        const ComponentEntry* with[] = {c};
        each_table(with, 1, nullptr, 0, [&](const VfEntity* ents, u32 count, void* const* columns) {
            const auto* bytes = static_cast<const u8*>(columns[0]);
            for (u32 i = 0; i < count; ++i) {
                rows.push_back(Row{name(ents[i]), ents[i],
                                   bytes ? bytes + static_cast<usize>(i) * c->type.size : nullptr});
            }
        });
        std::sort(rows.begin(), rows.end(), by_name);
        h = hash_bytes(c->type.name.data(), c->type.name.size(), h);
        for (const Row& r : rows) {
            h = hash_bytes(&r.name, sizeof(r.name), h);
            if (r.data) {
                h = hash_value(c->type, r.data, h, names);
            }
        }
    }
    return h;
}

} // namespace vf::ecs

#include "entity/sleep.h"

#include "voxel/volume.h"

#include <algorithm>
#include <cstring>

namespace vf::entity {
namespace {

template <class F> void each_reference(const reflect::TypeInfo& type, u8* value, F&& fn) {
    for (const reflect::FieldInfo& f : type.fields) {
        for (u32 i = 0; f.type == VF_FIELD_ENTITY && i < f.array_len; ++i) {
            u64 ref;
            std::memcpy(&ref, value + f.offset + i * sizeof(ref), sizeof(ref));
            if (ref != 0) {
                ref = fn(ref);
                std::memcpy(value + f.offset + i * sizeof(ref), &ref, sizeof(ref));
            }
        }
    }
}

} // namespace

void to_numbers(const reflect::TypeInfo& type, u8* value, const References& refs) {
    each_reference(type, value, [&](u64 ref) { return refs.number_of(refs.user, ref); });
}

void to_entities(const reflect::TypeInfo& type, u8* value, const References& refs) {
    each_reference(type, value, [&](u64 number) { return refs.entity_of(refs.user, number); });
}

u32 SleepStore::type_index(const reflect::TypeInfo& type) {
    for (usize i = m_types.size(); i-- > 0;) { // the newest layout first
        if (m_types[i]->name == type.name && reflect::same_layout(*m_types[i], type)) {
            return static_cast<u32>(i);
        }
    }
    m_types.push_back(std::make_shared<reflect::TypeInfo>(type));
    return static_cast<u32>(m_types.size() - 1);
}

StoredEntity SleepStore::pack(const ecs::World& world, VfEntity e, u64 number, const References& refs) {
    world.components_of(e, &m_values);
    StoredEntity s{number, {}, {}};
    usize size = 0;
    for (const ecs::ComponentValue& v : m_values) {
        size += v.component->type.size;
    }
    s.values.reserve(m_values.size());
    s.bytes.reserve(size);
    for (const ecs::ComponentValue& v : m_values) {
        const reflect::TypeInfo& type = v.component->type;
        if (type.flags & VF_TYPE_FLAG_NO_SAVE) {
            continue;
        }
        if (m_known.size() <= v.component->id) {
            m_known.resize(v.component->id + 1);
        }
        Known& known = m_known[v.component->id];
        if (known.fid != v.component->fid) {
            known = {v.component->fid, type_index(type)};
        }
        const auto offset = static_cast<u32>(s.bytes.size());
        s.values.push_back({known.type, offset});
        if (v.data) {
            const auto* bytes = static_cast<const u8*>(v.data);
            s.bytes.insert(s.bytes.end(), bytes, bytes + type.size);
            to_numbers(type, s.bytes.data() + offset, refs);
        }
    }
    return s;
}

VfEntity SleepStore::spawn(ecs::World& world, const StoredEntity& s, const StoredTypes& types) {
    VfEntity e = 0;
    world.create(1, &e);
    for (const StoredEntity::Value& v : s.values) {
        const reflect::TypeInfo& from = *types[v.type];
        const u8* bytes = s.bytes.data() + v.offset;
        const ecs::ComponentEntry* c = world.find_component(from.name);
        if (!c || (c->type.flags & VF_TYPE_FLAG_NO_SAVE)) {
            continue;
        }
        if (c->tag || reflect::same_layout(from, c->type)) {
            world.set(e, *c, bytes);
            continue;
        }
        std::vector<u8> now(c->type.size);
        reflect::migrate(from, bytes, c->type, now.data(), nullptr); // from a tag: defaults
        world.set(e, *c, now.data());
    }
    return e;
}

void SleepStore::resolve(ecs::World& world, VfEntity e, const References& refs) {
    std::vector<ecs::ComponentValue> values;
    world.components_of(e, &values);
    std::vector<u8> bytes;
    for (const ecs::ComponentValue& v : values) {
        const auto& fields = v.component->type.fields;
        if (!v.data || std::none_of(fields.begin(), fields.end(),
                                    [](const reflect::FieldInfo& f) { return f.type == VF_FIELD_ENTITY; })) {
            continue;
        }
        const auto* from = static_cast<const u8*>(v.data);
        bytes.assign(from, from + v.component->type.size);
        to_entities(v.component->type, bytes.data(), refs);
        world.set(e, *v.component, bytes.data());
    }
}

void SleepStore::put(const ecs::World& world, VfEntity e, u64 number, IVec3 chunk, const References& refs,
                     u64 tick) {
    const u64 key = voxel::brick_key(chunk);
    StoredChunk& all = m_chunks[key];
    if (!all || all.use_count() > 1) { // a save still reads it
        all = all ? std::make_shared<std::vector<StoredEntity>>(*all)
                  : std::make_shared<std::vector<StoredEntity>>();
    }
    const auto at = std::upper_bound(all->begin(), all->end(), number,
                                     [](u64 n, const StoredEntity& other) { return n < other.number; });
    all->insert(at, pack(world, e, number, refs))->since = tick;
    m_chunk_of[number] = key;
}

void SleepStore::wake(ecs::World& world, u64 chunk_key, std::vector<Woken>* woken) {
    auto node = m_chunks.extract(chunk_key);
    if (node.empty()) {
        return;
    }
    for (const StoredEntity& s : *node.mapped()) {
        woken->push_back({s.number, spawn(world, s, m_types), s.since});
        m_chunk_of.erase(s.number);
    }
    if (m_chunks.empty()) {
        clear();
    }
}

void SleepStore::clear() {
    m_types.clear();
    m_known.clear();
    m_chunks.clear();
    m_chunk_of.clear();
}

std::vector<std::pair<u64, StoredChunk>> SleepStore::all() const {
    std::vector<std::pair<u64, StoredChunk>> out;
    out.reserve(m_chunks.size());
    for (const u64 key : chunks()) {
        out.emplace_back(key, m_chunks.at(key));
    }
    return out;
}

void SleepStore::assign(StoredTypes types, std::vector<std::pair<u64, StoredChunk>> chunks) {
    clear();
    if (chunks.empty()) {
        return;
    }
    m_types = std::move(types);
    for (auto& [key, list] : chunks) {
        for (const StoredEntity& s : *list) {
            m_chunk_of[s.number] = key;
        }
        m_chunks[key] = std::move(list);
    }
}

bool SleepStore::chunk_of(u64 number, IVec3* out) const {
    const auto it = m_chunk_of.find(number);
    if (it == m_chunk_of.end()) {
        return false;
    }
    *out = voxel::brick_from_key(it->second);
    return true;
}

std::vector<u64> SleepStore::chunks() const {
    std::vector<u64> keys;
    keys.reserve(m_chunks.size());
    for (const auto& [key, list] : m_chunks) {
        keys.push_back(key);
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

u64 SleepStore::hash(u64 h) const {
    for (const u64 key : chunks()) {
        for (const StoredEntity& s : *m_chunks.at(key)) {
            h = ecs::hash_bytes(&s.number, sizeof(s.number), h);
            for (const StoredEntity::Value& v : s.values) {
                const reflect::TypeInfo& t = *m_types[v.type];
                h = ecs::hash_bytes(t.name.data(), t.name.size(), h);
                h = ecs::hash_value(t, s.bytes.data() + v.offset, h);
            }
        }
    }
    return h;
}

} // namespace vf::entity

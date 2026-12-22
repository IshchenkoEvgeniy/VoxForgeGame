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

u32 SleepStore::type_of(const ecs::ComponentEntry& c) {
    for (usize i = m_types.size(); i-- > 0;) { // the newest layout first
        if (m_types[i].name == c.type.name && reflect::same_layout(m_types[i], c.type)) {
            return static_cast<u32>(i);
        }
    }
    m_types.push_back(c.type);
    return static_cast<u32>(m_types.size() - 1);
}

void SleepStore::put(const ecs::World& world, VfEntity e, u64 number, IVec3 chunk, const References& refs) {
    std::vector<ecs::ComponentValue> values;
    world.components_of(e, &values);
    Sleeper s{number, {}};
    for (const ecs::ComponentValue& v : values) {
        if (v.component->type.flags & VF_TYPE_FLAG_NO_SAVE) {
            continue;
        }
        Value out{type_of(*v.component), {}};
        if (v.data) {
            const auto* bytes = static_cast<const u8*>(v.data);
            out.bytes.assign(bytes, bytes + v.component->type.size);
            each_reference(v.component->type, out.bytes.data(),
                           [&](u64 ref) { return refs.number_of(refs.user, ref); });
        }
        s.values.push_back(std::move(out));
    }
    const u64 key = voxel::brick_key(chunk);
    std::vector<Sleeper>& all = m_chunks[key];
    const auto at = std::upper_bound(all.begin(), all.end(), number,
                                     [](u64 n, const Sleeper& other) { return n < other.number; });
    all.insert(at, std::move(s));
    m_chunk_of[number] = key;
}

void SleepStore::wake(ecs::World& world, u64 chunk_key, std::vector<std::pair<u64, VfEntity>>* woken) {
    auto node = m_chunks.extract(chunk_key);
    if (node.empty()) {
        return;
    }
    for (const Sleeper& s : node.mapped()) {
        VfEntity e = 0;
        world.create(1, &e);
        for (const Value& v : s.values) {
            const reflect::TypeInfo& from = m_types[v.type];
            const ecs::ComponentEntry* c = world.find_component(from.name);
            if (!c) {
                continue; // the game no longer has it
            }
            if (c->tag || reflect::same_layout(from, c->type)) {
                world.set(e, *c, v.bytes.data());
                continue;
            }
            std::vector<u8> now(c->type.size);
            if (v.bytes.empty()) {
                reflect::init_defaults(c->type, now.data());
            } else {
                reflect::migrate(from, v.bytes.data(), c->type, now.data(), nullptr);
            }
            world.set(e, *c, now.data());
        }
        m_chunk_of.erase(s.number);
        woken->emplace_back(s.number, e);
    }
    if (m_chunks.empty()) {
        m_types.clear();
    }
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
        each_reference(v.component->type, bytes.data(),
                       [&](u64 number) { return refs.entity_of(refs.user, number); });
        world.set(e, *v.component, bytes.data());
    }
}

void SleepStore::clear() {
    m_types.clear();
    m_chunks.clear();
    m_chunk_of.clear();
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
        for (const Sleeper& s : m_chunks.at(key)) {
            h = ecs::hash_bytes(&s.number, sizeof(s.number), h);
            for (const Value& v : s.values) {
                const reflect::TypeInfo& t = m_types[v.type];
                h = ecs::hash_bytes(t.name.data(), t.name.size(), h);
                h = v.bytes.empty() ? h : ecs::hash_value(t, v.bytes.data(), h);
            }
        }
    }
    return h;
}

} // namespace vf::entity

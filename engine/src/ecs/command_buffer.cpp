#include "ecs/command_buffer.h"

#include "ecs/world.h"

#include <cstring>

namespace vf::ecs {
namespace {

constexpr usize kDataAlign = 16;

bool has_entity_fields(const ComponentEntry& c) {
    for (const reflect::FieldInfo& f : c.type.fields) {
        if (f.type == VF_FIELD_ENTITY) {
            return true;
        }
    }
    return false;
}

} // namespace

void CommandBuffer::reset(World* world, u32 slot, bool immediate_ids) {
    m_world = world;
    m_slot = slot;
    m_immediate = immediate_ids;
    m_ops.clear();
    m_comps.clear();
    m_entities.clear();
    m_data.clear();
    m_resolved.clear();
    m_provisional = 0;
    m_skipped = 0;
}

usize CommandBuffer::push_data(const void* src, usize size) {
    const usize offset = (m_data.size() + kDataAlign - 1) & ~(kDataAlign - 1);
    m_data.resize(offset + size);
    if (size > 0) {
        std::memcpy(m_data.data() + offset, src, size);
    }
    return offset;
}

bool CommandBuffer::owns(VfEntity e) const {
    return is_provisional(e) && static_cast<u32>((e >> 32) & 0x7fffffffu) == m_slot &&
           static_cast<u32>(e) < m_provisional;
}

VfEntity CommandBuffer::resolve(VfEntity e) const {
    if (!is_provisional(e)) {
        return e;
    }
    const u32 index = static_cast<u32>(e);
    // Not owns(): it also works after flush (which resets the issue counter), for task events.
    const u32 slot = static_cast<u32>((e >> 32) & 0x7fffffffu);
    return slot == m_slot && index < m_resolved.size() ? m_resolved[index] : 0;
}

void CommandBuffer::fix_entity_fields(const ComponentEntry& c, u8* values, u32 n) const {
    resolve_entity_fields(c.type, values, n);
}

void CommandBuffer::resolve_entity_fields(const reflect::TypeInfo& type, u8* values, u32 n) const {
    for (u32 i = 0; i < n; ++i) {
        u8* value = values + static_cast<usize>(i) * type.size;
        for (const reflect::FieldInfo& f : type.fields) {
            if (f.type != VF_FIELD_ENTITY) {
                continue;
            }
            for (u32 k = 0; k < f.array_len; ++k) {
                VfEntity ref;
                std::memcpy(&ref, value + f.offset + k * sizeof(VfEntity), sizeof(ref));
                if (is_provisional(ref)) {
                    ref = resolve(ref);
                    std::memcpy(value + f.offset + k * sizeof(VfEntity), &ref, sizeof(ref));
                }
            }
        }
    }
}

// ---- recording ----

void CommandBuffer::spawn(const ComponentEntry* const* comps, u32 comp_count, const void* const* data, u32 n,
                          VfEntity* out) {
    if (m_immediate) {
        m_world->create_with(n, comps, data, comp_count, out);
        return;
    }
    m_ops.push_back(Op{OpKind::Spawn, n, comp_count, m_comps.size(), m_entities.size()});
    for (u32 i = 0; i < comp_count; ++i) {
        const bool given = !comps[i]->tag && data && data[i];
        m_comps.push_back(
            OpComponent{comps[i], given ? push_data(data[i], usize(comps[i]->type.size) * n) : kNoData});
    }
    for (u32 i = 0; i < n; ++i) {
        const VfEntity e = kProvisionalBit | (static_cast<u64>(m_slot) << 32) | m_provisional++;
        m_entities.push_back(e);
        out[i] = e;
    }
}

void CommandBuffer::destroy(const VfEntity* entities, u32 n) {
    if (m_immediate) {
        for (u32 i = 0; i < n; ++i) {
            if (m_world->alive(entities[i])) {
                m_world->destroy(entities[i]);
            }
        }
        return;
    }
    m_ops.push_back(Op{OpKind::Destroy, n, 0, m_comps.size(), m_entities.size()});
    m_entities.insert(m_entities.end(), entities, entities + n);
}

void CommandBuffer::set(const ComponentEntry& c, const VfEntity* entities, const void* data, u32 n) {
    if (m_immediate) {
        for (u32 i = 0; i < n; ++i) {
            if (m_world->alive(entities[i])) {
                m_world->set(entities[i], c,
                             c.tag ? nullptr : static_cast<const u8*>(data) + usize(i) * c.type.size);
            }
        }
        return;
    }
    m_ops.push_back(Op{OpKind::Set, n, 1, m_comps.size(), m_entities.size()});
    m_comps.push_back(OpComponent{&c, c.tag ? kNoData : push_data(data, usize(c.type.size) * n)});
    m_entities.insert(m_entities.end(), entities, entities + n);
}

void CommandBuffer::remove(const ComponentEntry& c, const VfEntity* entities, u32 n) {
    if (m_immediate) {
        for (u32 i = 0; i < n; ++i) {
            if (m_world->alive(entities[i])) {
                m_world->remove(entities[i], c);
            }
        }
        return;
    }
    m_ops.push_back(Op{OpKind::Remove, n, 1, m_comps.size(), m_entities.size()});
    m_comps.push_back(OpComponent{&c, kNoData});
    m_entities.insert(m_entities.end(), entities, entities + n);
}

// ---- flush ----

void CommandBuffer::flush() {
    if (m_ops.empty()) {
        return;
    }
    World& w = *m_world;
    m_resolved.assign(m_provisional, 0);
    std::vector<VfEntity> real;
    std::vector<const ComponentEntry*> comps;
    std::vector<const void*> columns;
    std::vector<u8> value;

    for (const Op& op : m_ops) {
        const VfEntity* ents = m_entities.data() + op.entities;
        const OpComponent* opc = m_comps.data() + op.comps;
        switch (op.kind) {
        case OpKind::Spawn: {
            comps.resize(op.comp_count);
            columns.resize(op.comp_count);
            for (u32 i = 0; i < op.comp_count; ++i) {
                comps[i] = opc[i].component;
                columns[i] =
                    opc[i].data == kNoData ? nullptr : m_data.data() + opc[i].data; // NULL = defaults
            }
            real.resize(op.n);
            w.create_with(op.n, comps.data(), columns.data(), op.comp_count, real.data());
            for (u32 i = 0; i < op.n; ++i) {
                m_resolved[static_cast<u32>(ents[i])] = real[i];
            }
            // Entity fields may name provisional ids, including ones created by this very op, so
            // they are fixed after creation.
            for (u32 i = 0; i < op.comp_count; ++i) {
                if (!columns[i] || !has_entity_fields(*comps[i])) {
                    continue;
                }
                const usize size = comps[i]->type.size;
                value.resize(size);
                for (u32 k = 0; k < op.n; ++k) {
                    const u8* src = static_cast<const u8*>(columns[i]) + usize(k) * size;
                    std::memcpy(value.data(), src, size);
                    fix_entity_fields(*comps[i], value.data(), 1);
                    if (std::memcmp(value.data(), src, size) != 0) {
                        w.set(real[k], *comps[i], value.data());
                    }
                }
            }
            break;
        }
        case OpKind::Destroy:
            for (u32 i = 0; i < op.n; ++i) {
                const VfEntity e = resolve(ents[i]);
                if (w.alive(e)) {
                    w.destroy(e);
                } else {
                    ++m_skipped;
                }
            }
            break;
        case OpKind::Set: {
            const ComponentEntry& c = *opc[0].component;
            u8* values = opc[0].data == kNoData ? nullptr : m_data.data() + opc[0].data;
            if (values && has_entity_fields(c)) {
                fix_entity_fields(c, values, op.n);
            }
            for (u32 i = 0; i < op.n; ++i) {
                const VfEntity e = resolve(ents[i]);
                if (w.alive(e)) {
                    w.set(e, c, values ? values + usize(i) * c.type.size : nullptr);
                } else {
                    ++m_skipped;
                }
            }
            break;
        }
        case OpKind::Remove: {
            const ComponentEntry& c = *opc[0].component;
            for (u32 i = 0; i < op.n; ++i) {
                const VfEntity e = resolve(ents[i]);
                if (w.alive(e)) {
                    w.remove(e, c);
                } else {
                    ++m_skipped;
                }
            }
            break;
        }
        }
    }
    m_ops.clear();
    m_comps.clear();
    m_entities.clear();
    m_data.clear();
    m_provisional = 0;
}

} // namespace vf::ecs

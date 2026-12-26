#include "app/world_state.h"

#include "app/engine.h"
#include "core/log.h"

#include <algorithm>
#include <cstring>
#include <set>

namespace vf {
namespace {

bool is_saved(const ResourceEntry& r) { // the same ones that world.hash sees
    return !(r.type.flags & VF_TYPE_FLAG_NO_SAVE);
}

} // namespace

entity::WorldState capture_state(VfEngine& e, StateCounts* counts) {
    entity::WorldState s;
    EntityRuntime& r = e.entities;
    number_entities(e);
    const entity::References refs = entity_references(e);
    s.awake.reserve(r.numbers.size());
    for (const auto& [number, id] : r.numbers) {
        s.awake.push_back(r.sleep.pack(e.world, id, number, refs));
    }
    s.asleep = r.sleep.all();
    for (const ResourceEntry* res : e.resources.all()) {
        if (is_saved(*res)) {
            const auto* bytes = static_cast<const u8*>(res->data);
            const auto offset = static_cast<u32>(s.resources.bytes.size());
            s.resources.values.push_back({r.sleep.type_index(res->type), offset});
            s.resources.bytes.insert(s.resources.bytes.end(), bytes, bytes + res->type.size);
            entity::to_numbers(res->type, s.resources.bytes.data() + offset, refs);
        }
    }
    s.types = r.sleep.types();
    s.next_number = r.next_number;
    counts->asleep = r.sleep.count();
    counts->entities = s.awake.size() + counts->asleep;
    counts->left_out = e.world.entity_count() - s.awake.size();
    counts->resources = s.resources.values.size();
    return s;
}

void check_state(VfEngine& e, const entity::WorldState& state, std::vector<std::string>* missing) {
    std::set<u32> components, resources;
    const auto collect = [](const std::vector<entity::StoredEntity>& list, std::set<u32>* types) {
        for (const entity::StoredEntity& s : list) {
            for (const entity::StoredEntity::Value& v : s.values) {
                types->insert(v.type);
            }
        }
    };
    collect(state.awake, &components);
    for (const auto& [key, list] : state.asleep) {
        collect(*list, &components);
    }
    collect({state.resources}, &resources);
    const auto check = [&](const char* kind, u32 index, const reflect::TypeInfo* now) {
        const reflect::TypeInfo& was = *state.types[index];
        if (!now) {
            missing->push_back(std::string(kind) + " " + was.name);
            return;
        }
        std::vector<u8> from(was.size), to(now->size);
        std::vector<std::string> notes;
        reflect::migrate(was, from.data(), *now, to.data(), &notes);
        for (const std::string& n : notes) {
            VF_WARN("world", "{} '{}' changed since the save: {}", kind, was.name, n);
        }
    };
    for (const u32 i : components) {
        const ecs::ComponentEntry* c = e.world.find_component(state.types[i]->name);
        check("component", i, c ? &c->type : nullptr);
    }
    for (const u32 i : resources) {
        const ResourceEntry* r = e.resources.find(state.types[i]->name);
        check("resource", i, r ? &r->type : nullptr);
    }
}

StateCounts apply_state(VfEngine& e, entity::WorldState&& state, bool same_world) {
    EntityRuntime& r = e.entities;
    const entity::References refs = entity_references(e);
    std::vector<u64> followed; // numbers, by follower
    u64 watched = 0;
    if (same_world) {
        for (const VoxelRuntime::Follower& f : e.voxels.followers) {
            followed.push_back(refs.number_of(refs.user, f.entity));
        }
        watched = refs.number_of(refs.user, e.view.follow);
    }

    std::vector<VfEntity> old;
    e.world.each_table(nullptr, 0, nullptr, 0, [&](const VfEntity* ids, u32 count, void* const*) {
        old.insert(old.end(), ids, ids + count);
    });
    std::sort(old.begin(), old.end()); // ids are given again in this order
    for (const VfEntity id : old) {
        e.world.destroy(id);
    }

    StateCounts counts;
    std::vector<VfEntity> awake;
    for (const entity::StoredEntity& s : state.awake) {
        awake.push_back(entity::SleepStore::spawn(e.world, s, state.types));
    }
    r.sleep.assign(state.types, std::move(state.asleep));
    counts.asleep = r.sleep.count();
    counts.entities = awake.size() + counts.asleep;
    r.next_number = state.next_number;
    number_entities(e);
    for (const VfEntity id : awake) {
        entity::SleepStore::resolve(e.world, id, refs);
    }

    if (VfWeather* weather = weather_of(e)) { // likewise
        *weather = default_weather();
    }
    if (VfDay* day = day_of(e)) { // a save from before ADR-081 has none
        *day = default_day();
    }
    for (const entity::StoredEntity::Value& v : state.resources.values) {
        const reflect::TypeInfo& was = *state.types[v.type];
        ResourceEntry* res = e.resources.find(was.name);
        if (!res || !is_saved(*res)) {
            continue;
        }
        std::vector<u8> value(res->type.size);
        auto* data = static_cast<u8*>(res->data);
        reflect::migrate(was, state.resources.bytes.data() + v.offset, res->type, value.data(), nullptr);
        entity::to_entities(res->type, value.data(), refs);
        for (const reflect::FieldInfo& f : res->type.fields) {
            if (res->configured.contains(f.name)) {
                std::memcpy(value.data() + f.offset, data + f.offset, usize{f.elem_size} * f.array_len);
            }
        }
        std::copy(value.begin(), value.end(), data);
        ++counts.resources;
    }

    for (usize i = 0; i < followed.size(); ++i) {
        e.voxels.followers[i].entity = entity_by_number(e, followed[i]);
    }
    if (watched != 0) {
        e.view.follow = entity_by_number(e, watched);
    }
    index_entities(e);
    return counts;
}

void clear_state(VfEngine& e, std::span<const std::string_view> keep) {
    apply_state(e, {}, false);
    for (ResourceEntry* res : e.resources.all()) {
        if (!is_saved(*res) || res->type.name.starts_with("core:") ||
            std::ranges::find(keep, res->type.name) != keep.end()) {
            continue;
        }
        for (const reflect::FieldInfo& f : res->type.fields) {
            if (!res->configured.contains(f.name)) {
                std::memcpy(static_cast<u8*>(res->data) + f.offset, res->initial.data() + f.offset,
                            usize{f.elem_size} * f.array_len);
            }
        }
    }
}

ecs::EntityNames entity_names(VfEngine& e) {
    ecs::EntityNames names;
    names.user = &e;
    names.name_of = [](void* user, VfEntity id) -> u64 {
        const VfEngine& engine = *static_cast<VfEngine*>(user);
        if (!engine.world.alive(id)) {
            return 0;
        }
        constexpr u64 kById = u64{1} << 63; // never mistaken for a number
        const VfComponentId c = engine.entities.persistent;
        const auto* p =
            c == 0 ? nullptr
                   : static_cast<const VfPersistent*>(engine.world.get(id, *engine.world.component(c)));
        return p && p->number != 0 ? p->number : id | kById;
    };
    return names;
}

} // namespace vf

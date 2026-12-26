#include "app/resources.h"

#include "core/log.h"
#include "core/memory.h"

#include <cstring>

namespace vf {

ResourceRegistry::~ResourceRegistry() {
    for (ResourceEntry* e : m_entries) {
        mem::free(e->data, e->type.size, mem::Tag::Game);
        delete e;
    }
}

VfResult ResourceRegistry::add(const VfTypeDesc& desc, const void* initial, VfResourceId* out_id,
                               std::string* error) {
    reflect::TypeInfo type;
    if (const VfResult r = reflect::type_from_desc(desc, &type, error); r != VF_OK) {
        return r;
    }
    if (type.size == 0) {
        *error = "resource '" + type.name + "' has size 0";
        return VF_ERR_INVALID_ARG;
    }

    std::vector<u8> first(type.size);
    if (initial) {
        std::memcpy(first.data(), initial, type.size);
    } else {
        reflect::init_defaults(type, first.data());
    }
    if (ResourceEntry* existing = find(type.name)) {
        if (!reflect::same_layout(existing->type, type)) {
            void* data = mem::alloc(type.size, type.align, mem::Tag::Game);
            std::vector<std::string> notes;
            reflect::migrate(existing->type, existing->data, type, data, &notes);
            for (const std::string& n : notes) {
                VF_WARN("resources", "resource '{}' layout changed: {}", type.name, n);
            }
            mem::free(existing->data, existing->type.size, mem::Tag::Game);
            existing->data = data;
        }
        existing->type = std::move(type);
        existing->initial = std::move(first);
        if (out_id) {
            *out_id = existing->id;
        }
        return VF_OK;
    }

    auto* e = new ResourceEntry();
    e->id = static_cast<VfResourceId>(m_entries.size() + 1);
    e->data = mem::alloc(type.size, type.align, mem::Tag::Game);
    std::memcpy(e->data, first.data(), type.size);
    e->initial = std::move(first);
    e->type = std::move(type);
    m_entries.push_back(e);
    if (out_id) {
        *out_id = e->id;
    }
    return VF_OK;
}

ResourceEntry* ResourceRegistry::find(std::string_view name) {
    for (ResourceEntry* e : m_entries) {
        if (e->type.name == name) {
            return e;
        }
    }
    return nullptr;
}

const ResourceEntry* ResourceRegistry::get(VfResourceId id) const {
    return id >= 1 && id <= m_entries.size() ? m_entries[id - 1] : nullptr;
}

ResourceEntry* ResourceRegistry::get(VfResourceId id) {
    return id >= 1 && id <= m_entries.size() ? m_entries[id - 1] : nullptr;
}

} // namespace vf

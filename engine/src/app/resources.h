#pragma once

#include "vf/vf_api.h"

#include "core/types.h"
#include "reflect/reflect.h"

#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace vf {

// World resources: named singleton structs owned by the engine (principle P2: the game module is
// stateless, so its global state lives here and survives hot reload). Phase 2 moves them into the
// ECS world; the API stays the same.
struct ResourceEntry {
    VfResourceId id = 0;
    reflect::TypeInfo type;
    void* data = nullptr; // type.size bytes, aligned to type.align
    // Fields set by content packs or by the player's files. They belong to the installed game, not to the
    // world: loading a save keeps them.
    std::unordered_set<std::string> configured;
    std::vector<u8> initial;  // what the game registered it with: a fresh world begins with this
    bool from_player = false; // the player's files had something for it
};

class ResourceRegistry {
  public:
    ResourceRegistry() = default;
    ResourceRegistry(const ResourceRegistry&) = delete;
    ResourceRegistry& operator=(const ResourceRegistry&) = delete;
    ~ResourceRegistry();

    // New name: allocate and copy `initial` (or defaults). Existing name: keep the data if the
    // layout is unchanged, otherwise migrate it field by field (hot reload with a changed struct).
    VfResult add(const VfTypeDesc& desc, const void* initial, VfResourceId* out_id, std::string* error);

    ResourceEntry* find(std::string_view name);
    ResourceEntry* get(VfResourceId id);
    const ResourceEntry* get(VfResourceId id) const;
    const std::vector<ResourceEntry*>& all() const { return m_entries; }

  private:
    std::vector<ResourceEntry*> m_entries; // index = id - 1; stable addresses
};

} // namespace vf

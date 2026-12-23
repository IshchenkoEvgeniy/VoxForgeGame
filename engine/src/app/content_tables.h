#pragma once

#include "vf/vf_api.h"

#include "core/types.h"
#include "reflect/reflect.h"

#include <deque>
#include <string>
#include <string_view>
#include <vector>

struct VfEngine;

namespace vf {

// Rows of one kind that the game declared: <pack>/<kind>/*.toml, a table [name] per row
// (docs/architecture/08-persistence-content.md, "Таблицы игры"; ADR-063). The engine knows the shape
// of a row, not its meaning. Rows change only between ticks.
struct ContentTable {
    std::string kind; // the folder: "items"
    reflect::TypeInfo type;
    std::vector<u64> data;         // rows one after another; u64 for the alignment
    std::vector<VfStringId> names; // "pack:name", sorted by text
    bool declared = false;         // by the running game module

    const u8* row(usize i) const { return reinterpret_cast<const u8*>(data.data()) + i * type.size; }
};

class ContentTables {
  public:
    static constexpr usize kMaxKinds = 64, kMaxRows = 65536;

    void begin_registration();
    void end_registration(); // kinds the reloaded game left out are gone
    [[nodiscard]] VfResult define(std::string_view kind, const VfTypeDesc& desc, std::string* error);

    std::deque<ContentTable>& all() { return m_tables; }
    const std::deque<ContentTable>& all() const { return m_tables; }
    const ContentTable* find(std::string_view kind) const;

  private:
    std::deque<ContentTable> m_tables;
};

// Reads the files of all packs into the tables of the game; all or nothing. Every reference
// (VfFieldDesc::registry_name) must exist.
[[nodiscard]] bool load_content_tables(VfEngine& e, std::string* error);

} // namespace vf

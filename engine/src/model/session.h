#pragma once

#include "core/types.h"
#include "model/model.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Open model documents of the engine (editor session). Lives in VfEngine; commands model.* address a
// document by id or use the active one. docs/architecture/11-voxel-editor.md, "Архитектура".
namespace vf::model {

struct Document {
    u32 id = 0;
    Model model;
    u32 active_part = 0; // part that edits go to by default
    std::string path;    // file it was opened from or saved to; empty for a new model
    bool dirty = false;  // changed since open/save
};

class Session {
  public:
    Document& create(Model model);
    Document* find(u32 id);
    Document* active() { return find(m_active); }
    u32 active_id() const { return m_active; }
    void activate(u32 id) { m_active = id; }
    // Closes a document; the active one passes to the most recently created remaining document.
    bool close(u32 id);
    // Documents in id order (stable addresses: history may refer to them).
    const std::vector<std::unique_ptr<Document>>& documents() const { return m_docs; }

  private:
    std::vector<std::unique_ptr<Document>> m_docs;
    u32 m_next_id = 1;
    u32 m_active = 0;
};

} // namespace vf::model

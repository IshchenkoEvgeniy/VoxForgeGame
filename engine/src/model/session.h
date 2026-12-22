#pragma once

#include "core/types.h"
#include "model/history.h"
#include "model/model.h"
#include "model/selection.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Open model documents of the engine (editor session). Lives in VfEngine; commands model.* address a
// document by id or use the active one. docs/architecture/11-voxel-editor.md, "Архитектура".
namespace vf::model {

// How a document began. model.recipe.record replays the history on top of a new model, so it
// works only for Origin::New with no evicted steps.
enum class Origin : u8 { New, File, Import };

struct Document {
    u32 id = 0;
    Model model;
    u32 active_part = 0; // part that edits go to by default
    std::string path;    // file it was opened from or saved to; empty for a new model
    bool dirty = false;  // changed since open/save
    Origin origin = Origin::New;
    std::string origin_palette = "default"; // model.new palette (Origin::New)
    // What the viewport shows in Pose mode: the pose, and the clip and frame it was taken from. Not
    // saved; undo brings a pose back only in steps that changed it.
    Pose pose;
    u32 clip = 0; // 0: none
    f32 frame = 0;
    History history;
    Selection selection; // editor state: not saved, not in the history
};

// Shows a clip at a frame: the pose follows it. Another clip starts from rest. 0: no clip.
void show_clip(Document& d, u32 clip, f32 frame);

class Session {
  public:
    Document& create(Model model);
    Document* find(u32 id) const;
    Document* active() const { return find(m_active); }
    u32 active_id() const { return m_active; }
    void activate(u32 id) { m_active = id; }
    // Closes a document; the active one passes to the most recently created remaining document.
    bool close(u32 id);
    // Documents in id order (stable addresses: history may refer to them).
    const std::vector<std::unique_ptr<Document>>& documents() const { return m_docs; }

    Clipboard clipboard; // shared by all documents: copy in one model, paste in another

  private:
    std::vector<std::unique_ptr<Document>> m_docs;
    u32 m_next_id = 1;
    u32 m_active = 0;
};

} // namespace vf::model

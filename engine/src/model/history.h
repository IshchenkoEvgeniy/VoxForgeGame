#pragma once

#include "core/math.h"
#include "core/types.h"
#include "model/model.h"
#include "voxel/volume.h"

#include <map>
#include <string>
#include <string_view>
#include <vector>

// Undo/redo of a model document: each step keeps brick deltas (before and after) of the parts it
// touched and, if it changed them, the model's metadata (palette, part list) before and after.
// docs/architecture/11-voxel-editor.md: "Undo хранит дельты кирпичей, а не снимки модели".
namespace vf::model {

struct Document;

// Everything of a model except the voxels.
struct PartMeta {
    u32 id = 0;
    std::string name;
    u32 parent = 0;
    IVec3 offset{};
    bool visible = true, locked = false;
    std::vector<Modifier> modifiers;
    u32 next_modifier_id = 1;
    u32 bone = 0;
    bool has_pivot = false;
    Vec3 pivot{};
    std::string option;
    friend bool operator==(const PartMeta&, const PartMeta&) = default;
};
struct ModelMeta {
    std::string name;
    f32 voxel_size = 0;
    std::vector<PaletteEntry> palette;
    std::vector<PartMeta> parts;
    u32 next_part_id = 0;
    u32 active_part = 0;
    Rig rig;
    std::vector<Reference> references;
    u32 next_reference_id = 1;
    Pose pose; // restored only by steps that changed it
};
bool meta_equal(const ModelMeta& a, const ModelMeta& b);
ModelMeta capture_meta(const Document& d);
// Restores metadata; parts missing from `meta` are dropped, parts missing from the model are
// created empty (their voxels come back from brick deltas).
void restore_meta(Document& d, const ModelMeta& meta);
// Brings the document from one side of a step to the other: `from` and `to` are its two metas.
void switch_meta(Document& d, const ModelMeta& from, const ModelMeta& to);

// Brick deltas of one part in one step, packed into a zstd frame (ADR-031): per brick u64 key,
// u8 flags (1 = existed before, 2 = exists after), then the bricks (voxel/brick_io.h) that exist.
struct PartDelta {
    u32 part;
    u32 bricks;
    std::string packed;
};

struct HistoryStep {
    u64 seq = 0;
    std::string label;  // command name, e.g. "model.fill_box"
    std::string source; // who made the change ("rpc", "game"; "user" / "ai:<name>" with the editor window)
    std::string args;   // params of the command as JSON (model.recipe.record replays them)
    // A group (model.history.begin_group/end_group, e.g. a brush stroke in the editor): the commands
    // it is made of, in order; recipe.record replays them. Empty for a single command.
    struct SubCommand {
        std::string cmd, args;
    };
    std::vector<SubCommand> group;
    std::vector<PartDelta> parts;
    bool has_meta = false;
    ModelMeta meta_before, meta_after;
    usize bytes = 0;
    u64 bricks() const;
};

constexpr usize kDefaultHistoryBudget = usize{512} << 20; // 512 MB, glava 11 "Бюджеты"

class History {
  public:
    // Starts recording a change of `d`. Nested begins are part of the outer step (recipes).
    // `args`: the command's params as JSON (for model.recipe.record).
    void begin(Document& d, std::string_view label, std::string_view source, std::string_view args = {});
    bool recording() const { return m_depth > 0; }
    // Starts a group: commands until end_group (History::end) become one step labelled `label`.
    void begin_group(Document& d, std::string_view label, std::string_view source);
    bool group_open() const { return m_grouping; }
    // Forgets the last command recorded into the open group (it failed).
    void discard_group_command() {
        if (m_grouping && !m_group.empty()) {
            m_group.pop_back();
        }
    }
    // Attaches a journal to a part so that its brick writes are recorded (idempotent).
    void track(Part& part);
    // Ends recording; a step is pushed if anything changed. Returns true if a step was added.
    bool end(Document& d);

    bool undo(Document& d);
    bool redo(Document& d);

    const std::vector<HistoryStep>& steps() const { return m_steps; }
    usize position() const { return m_pos; } // steps[0..pos) are applied
    usize bytes() const { return m_bytes; }
    u64 evicted() const { return m_evicted; }
    void set_budget(usize bytes) { m_budget = bytes; }
    usize budget() const { return m_budget; }
    void clear();

  private:
    void evict();

    std::vector<HistoryStep> m_steps;
    usize m_pos = 0;
    usize m_bytes = 0;
    usize m_budget = kDefaultHistoryBudget;
    u64 m_evicted = 0;
    u64 m_next_seq = 1;

    // recording state
    u32 m_depth = 0;
    std::string m_label, m_source, m_args;
    bool m_grouping = false;
    std::vector<HistoryStep::SubCommand> m_group;
    ModelMeta m_meta_before;
    std::map<u32, voxel::BrickJournal> m_journals; // by part id: stable addresses
};

} // namespace vf::model

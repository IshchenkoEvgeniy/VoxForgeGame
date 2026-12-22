#pragma once

#include "blocks/rules.h"

#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>

// The test stand (docs/architecture/11-voxel-editor.md, "Стенд"; ADR-038, ADR-051): a small grid
// of blocks where families are placed next to each other and checked. Files: *.vfbench.toml.
namespace vf::blocks {

constexpr std::string_view kBenchExt = ".vfbench.toml";
constexpr IVec3 kBenchSize{24, 12, 24}, kMaxBenchSize{48, 16, 48};
constexpr usize kMaxBenchUndo = 256;

struct LoadedFamily {
    Family source;
    BlockSet blocks;
    bool dirty = false;
};

// Shapes and families the engine knows.
class Library {
  public:
    [[nodiscard]] bool init(std::string* error); // the built-in shapes
    // Adds a shape or replaces the one of the same name; families that use it are rebuilt.
    [[nodiscard]] bool add_shape(Shape s, std::string* error);
    // Builds and adds a family, or replaces the one of the same name. On error nothing changes.
    [[nodiscard]] bool put_family(Family f, bool dirty, std::string* error);
    bool remove_family(std::string_view name);

    const Shape* find_shape(std::string_view name) const;
    LoadedFamily* find_family(std::string_view name) const;
    // "oak:oak_stairs", "oak_stairs" (searched in all families) or either with "[facing=east]".
    [[nodiscard]] bool resolve(std::string_view name, const LoadedFamily** family, Cell* cell,
                               std::string* error) const;

    const std::vector<Shape>& shapes() const { return m_shapes; }
    const std::vector<std::unique_ptr<LoadedFamily>>& families() const { return m_families; } // by name
    u64 revision() const { return m_revision; } // changes with every family: BlockType pointers die

  private:
    std::vector<Shape> m_shapes; // by name
    std::vector<std::unique_ptr<LoadedFamily>> m_families;
    u64 m_revision = 1;
};

struct Label {
    IVec3 pos; // block
    std::string text;
    friend bool operator==(const Label&, const Label&) = default;
};

// A voxel model shown on the stand among the blocks: a character, a chest. It stands on the floor of
// its block, turned to `facing`, at rest or as it is at a frame of a clip. Rules do not see it.
struct StandModel {
    std::string path; // absolute; in the file relative to the stand when it is below it
    IVec3 pos{};
    u8 facing = South; // models are drawn facing south (+Z)
    std::string clip;  // empty: at rest
    i32 frame = 0;
    friend bool operator==(const StandModel&, const StandModel&) = default;
};
constexpr usize kMaxStandModels = 64;

struct Issue {
    bool error = true;
    std::string code, block, message;
    bool has_pos = false;
    IVec3 pos{};
};

struct CheckReport {
    std::vector<Issue> issues;  // errors first
    u32 blocks = 0, states = 0; // examined in the families
    u32 cells = 0;              // blocks on the stand
    struct Coverage {
        std::string block;
        u32 shown = 0, states = 0; // different states on the stand
    };
    std::vector<Coverage> coverage;
};

class Bench {
  public:
    explicit Bench(const Library* lib) : m_lib(lib) { reset(kBenchSize); }

    void reset(IVec3 size); // empty, without a file and history
    IVec3 size() const { return m_size; }
    bool inside(IVec3 p) const {
        return p.x >= 0 && p.y >= 0 && p.z >= 0 && p.x < m_size.x && p.y < m_size.y && p.z < m_size.z;
    }
    usize index(IVec3 p) const {
        return static_cast<usize>(p.x) +
               static_cast<usize>(m_size.x) *
                   (static_cast<usize>(p.z) + static_cast<usize>(m_size.z) * static_cast<usize>(p.y));
    }
    IVec3 pos(usize i) const {
        const i32 n = static_cast<i32>(i);
        return {n % m_size.x, n / (m_size.x * m_size.z), n / m_size.x % m_size.z};
    }
    u16 id(IVec3 p) const { return m_cells[index(p)]; } // 0: air
    const std::vector<u16>& cells() const { return m_cells; }
    const std::string& name(u16 id) const { return m_names[id]; } // "oak:oak_fence[north=true,...]"
    // Block and family behind an id; a null type for air and for blocks that no longer exist.
    Cell cell(u16 id) const { return resolved(id).cell; }
    const LoadedFamily* family(u16 id) const { return resolved(id).family; }
    Cell at(IVec3 p) const { return inside(p) ? cell(id(p)) : Cell{}; }
    void neighbours(IVec3 p, Cell (&near)[6]) const;

    // Edits: begin, change, commit (one undo step). Without `raw` the rules run on commit.
    void begin();
    [[nodiscard]] bool place(IVec3 p, const LoadedFamily& f, const Cell& c,
                             std::string* error); // both halves of a pair
    void erase(IVec3 p);                          // with the other half
    // Models: every call is one undo step.
    [[nodiscard]] bool add_model(StandModel m, std::string* error);
    [[nodiscard]] bool remove_model(usize index, std::string* error);
    const std::vector<StandModel>& models() const { return m_models; }
    void resolve_models(const std::function<std::string(const std::string&)>& path); // after from_toml
    [[nodiscard]] bool interact(IVec3 p, std::string* error);
    u32 commit(bool raw); // number of cells changed
    void rollback();
    // Clears the stand and arranges what checks every rule of the families; one undo step.
    [[nodiscard]] bool layout(std::span<const LoadedFamily* const> families, std::string* error);
    bool undo();
    bool redo();
    usize undo_steps() const { return m_undo.size(); }
    usize redo_steps() const { return m_redo.size(); }

    CheckReport check(const LoadedFamily* only) const;
    u64 hash() const; // geometry and colours of every block

    std::vector<Label> labels;
    std::string path;
    bool dirty = false;

    std::string to_toml() const;
    // `families`: files the stand needs, relative to it. The stand is replaced on success.
    [[nodiscard]] static bool read_families(std::string_view text, std::string_view path,
                                            std::vector<std::string>* families, std::string* error);
    [[nodiscard]] bool from_toml(std::string_view text, std::string_view path, std::string* error);

  private:
    struct Resolved {
        const LoadedFamily* family = nullptr;
        Cell cell;
        u64 hash = 0;
        bool done = false;
    };
    struct Change {
        u32 cell;
        u16 before, after;
    };
    struct Snapshot {
        IVec3 size;
        std::vector<u16> cells;
        std::vector<Label> labels;
        std::vector<StandModel> models;
    };
    struct Step {
        std::vector<Change> changes;
        std::unique_ptr<Snapshot> all;                 // instead of changes: the other side of a layout
        std::optional<std::vector<StandModel>> models; // the other side of a change of the models
    };
    const Resolved& resolved(u16 id) const;
    [[nodiscard]] bool intern(const LoadedFamily& f, const Cell& c, u16* id, std::string* error);
    void set(IVec3 p, u16 id);
    void settle();
    void swap_step(Step& s, bool forward);
    void push(Step s);

    const Library* m_lib;
    IVec3 m_size{};
    std::vector<u16> m_cells;
    std::vector<StandModel> m_models;
    std::vector<std::string> m_names; // only grows until reset: undo refers to the ids
    std::unordered_map<std::string, u16> m_ids;
    mutable std::vector<Resolved> m_resolved; // by id, for m_resolved_rev
    mutable u64 m_resolved_rev = 0;
    std::unordered_map<u32, u16> m_edit; // cells touched since begin: their value before
    std::deque<Step> m_undo;
    std::vector<Step> m_redo;
};

} // namespace vf::blocks

#pragma once

#include "blocks/box_model.h"
#include "blocks/rules.h"
#include "world/collision.h"
#include "world/edits.h"
#include "world/voxel_content.h"
#include "world/voxel_registry.h"

#include <memory>
#include <span>
#include <string>
#include <vector>

// Voxel types of the content packs as blocks: geometry from models/*.toml and neighbour rules in the
// world (docs/architecture/08-persistence-content.md, "Модели блоков"; ADR-053). Fixed after loading.
namespace vf::blocks {

constexpr u32 kMaxRuleRounds = 16; // a change travels at most this many blocks per edit

// A face of a model as the renderer draws it, in blocks (0..1).
struct WorldQuad {
    model::Vec3 corner, right, down;    // seen from outside
    f32 uv[2], uv_right[2], uv_down[2]; // of the picture, 0..1
    i32 picture = -1;                   // WorldBlocks::pictures; -1: the flat colour of the type
    u8 face = 0;                        // the side it faces most, mesh::Face
    u8 cull = 6;                        // hidden by an opaque cube there, mesh::Face; 6: never
    u8 side = 6; // looks exactly there, mesh::Face: unseen from behind that plane; 6: askew
};

class WorldBlocks {
  public:
    // Reads the models of the packs' types and checks their rules. `images`: pictures not on disk.
    [[nodiscard]] bool load(std::span<const world::ContentPack> packs, const world::VoxelRegistry& registry,
                            std::vector<std::string>* errors, const model::ImageFiles* images = nullptr);
    const std::vector<std::string>& warnings() const { return m_warnings; }

    bool has_models() const { return !m_quads.empty(); }
    bool has_model(u32 state) const { return state < m_models.size() && m_models[state].on; }
    std::span<const WorldQuad> quads(u32 state) const {
        return has_model(state) ? std::span(m_quads).subspan(m_models[state].first, m_models[state].count)
                                : std::span<const WorldQuad>();
    }
    u32 first_quad(u32 state) const { return m_models[state].first; }
    const std::vector<WorldQuad>& all_quads() const { return m_quads; }
    const std::vector<std::shared_ptr<const model::Image>>& pictures() const { return m_pictures; }

    const world::CollisionShapes& collision() const { return m_collision; }

    // Rules. A cell of a state without tags, rules and models still has its full faces.
    bool has_rules() const { return m_has_rules; }
    Cell cell(u32 state) const;

    // One round around the changes of the log: what each block next to them becomes. Every block sees the
    // world as it is now, so the order does not matter. Blocks at chunks that are not loaded wait.
    void settle(const world::VoxelWorld& w, const world::ChangeLog& log, world::EditBuffer* out);

  private:
    struct ModelRange {
        u32 first = 0, count = 0;
        bool on = false;
    };
    std::vector<std::unique_ptr<BlockType>> m_types; // by type of the registry
    std::vector<u32> m_first;                        // first state by type
    std::vector<u16> m_type_of;                      // state -> type
    std::vector<u64> m_ruled;                        // bit per state
    std::vector<ModelRange> m_models;                // by state
    std::vector<WorldQuad> m_quads;
    std::vector<std::shared_ptr<const model::Image>> m_pictures;
    std::vector<std::string> m_warnings;
    world::CollisionShapes m_collision;
    bool m_has_rules = false;
    std::vector<IVec3> m_cells; // reused by settle
};

} // namespace vf::blocks

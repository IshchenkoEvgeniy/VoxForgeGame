#pragma once

#include "app/viewport.h"
#include "blocks/bench.h"

#include <deque>
#include <memory>
#include <optional>

struct VfEngine;

// Block families and the test stand inside the engine (chapter 11, "Стенд", ADR-051). The stand is
// shown as a locked voxel model, so the viewport, screenshots and renders work on it as they are.
namespace vf {

struct StandGame; // the stand as a voxel world with baked textures (app/stand_game.cpp)

struct BlocksRuntime {
    blocks::Library library;
    blocks::Bench bench{&library};
    bool open = false;      // there is a stand
    bool mannequin = false; // a 1.8 m figure next to it, for scale

    // Undo of the stand and of the families in one order. An entry without a family is a bench step.
    struct Edit {
        std::optional<blocks::Family> family; // the other side of the change
    };
    std::deque<Edit> undo, redo;

    // The model that shows the stand.
    u32 doc = 0;
    u64 shown_revision = 0;
    IVec3 shown_size{};
    bool shown_mannequin = false;
    std::vector<u16> shown; // block ids by cell
    std::vector<blocks::StandModel> shown_models;
    std::shared_ptr<StandGame> game; // made when it is first shown
};

// A model as it stands: posed, turned, all parts in one volume. False: the file, the clip or the size is
// wrong.
struct PosedModel {
    std::string name;
    voxel::Volume volume; // around the middle of its block, y = 0 is the floor
    std::vector<model::PaletteEntry> palette;
};
bool pose_model(VfEngine& e, const blocks::StandModel& m, PosedModel* out, std::string* error);

// Built-in shapes, then `shapes/*.vfshape.toml` and `blocks/*.vfblocks.toml` of the packs.
bool load_block_content(VfEngine& e, std::span<const std::string> packs);

// Records a finished bench edit, or a family as it was before its change.
void push_block_edit(BlocksRuntime& b, std::optional<blocks::Family> family);
bool undo_block_edit(BlocksRuntime& b, bool forward, std::string* error); // false: nothing to do, or an error

// Brings the model of the stand up to date with its blocks: only changed cells are written.
void sync_stand(VfEngine& e, bool activate);
// The blocks as the game would load and draw them; only changed cells are written. nullptr: a family does
// not load (said once in the log).
StandGame* sync_stand_game(VfEngine& e);
// Shading::Game of a scene that shows the stand: its blocks come from that world, not from voxels.
void apply_game_look(VfEngine& e, render::Scene* s);
bool stand_active(const VfEngine& e); // the viewport shows the stand

// The block under a ray, or the floor of the stand (hit.block is then the empty cell above it).
struct StandHit {
    bool hit = false, floor = false;
    IVec3 block{};
    u8 face = blocks::Up;
    f32 hit_y = 0;
};
StandHit stand_pick(const VfEngine& e, render::Vec3 origin, render::Vec3 dir);
IVec3 stand_origin(const VfEngine& e); // model voxel of the corner of block [0, 0, 0]

} // namespace vf

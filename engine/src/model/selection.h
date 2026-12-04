#pragma once

#include "core/math.h"
#include "core/types.h"
#include "model/model.h"
#include "voxel/volume.h"

#include <string>
#include <vector>

// Voxel selection of one part and the clipboard. The selection is editor state: it is not saved
// and not part of the undo history (docs/architecture/11-voxel-editor.md, "Выделение").
namespace vf::model {

// Mask in the local coordinates of `part`: value 1 = selected.
struct Selection {
    u32 part = 0;
    voxel::Volume mask;

    u64 count() const { return mask.count(); }
    void clear() {
        part = 0;
        mask.clear();
    }
};

enum class SelectMode : u8 { Replace, Add, Subtract, Intersect };
bool parse_select_mode(std::string_view s, SelectMode* out);

// Candidates (value 1) from the non-empty voxels of a part.
void candidates_box(const Part& part, const IBox& box, u16 color, voxel::Volume* out); // color 0 = any
void candidates_all(const Part& part, voxel::Volume* out);
// Connected (6-neighbour) non-empty voxels from `start`: of the start colour, or of any colour.
void candidates_wand(const Part& part, IVec3 start, bool same_color, voxel::Volume* out);
// Non-empty voxels of the part that are not selected.
void candidates_invert(const Part& part, const Selection& sel, voxel::Volume* out);

// The face under the cursor: voxels connected to `start` in its layer across `normal` (a unit
// axis vector) whose neighbour in direction `normal` is empty, i.e. the flat region of exposed faces
// the cursor is on. same_color: only voxels of the start colour.
void candidates_face(const Part& part, IVec3 start, IVec3 normal, bool same_color, voxel::Volume* out);
// Grow: the selection plus the non-empty 6-neighbours of selected voxels. Shrink (voxel erosion):
// the selected voxels none of whose non-empty 6-neighbours is unselected.
void candidates_grow(const Part& part, const Selection& sel, voxel::Volume* out);
void candidates_shrink(const Part& part, const Selection& sel, voxel::Volume* out);
// Non-empty voxels for which inside(IVec3 local_position) is true (screen rectangle and lasso).
template <class F> void candidates_where(const Part& part, F&& inside, voxel::Volume* out) {
    out->clear();
    part.volume.visit_box(part.volume.bounds(), [&](IVec3 p, u16 v) {
        if (v != 0 && inside(p)) {
            out->set(p, 1);
        }
    });
}
void combine(Selection* sel, u32 part, const voxel::Volume& candidates, SelectMode mode);

// Calls fn(IVec3) for every selected position (bricks in key order, voxels in brick order).
template <class F> void for_each_selected(const voxel::Volume& mask, F&& fn) {
    std::vector<u16> values(voxel::kBrickVolume);
    for (const IVec3 bc : mask.sorted_bricks()) {
        mask.find_brick(bc)->decode(values.data());
        const IVec3 base{bc.x * voxel::kBrickSize, bc.y * voxel::kBrickSize, bc.z * voxel::kBrickSize};
        for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
            if (values[i] != 0) {
                fn(base + IVec3{static_cast<i32>(i & 31), static_cast<i32>(i >> 10),
                                static_cast<i32>((i >> 5) & 31)});
            }
        }
    }
}

u64 delete_selected(Part& part, const Selection& sel);
u64 paint_selected(Part& part, const Selection& sel, u16 color);

// Mirror, then rotate by 90° steps (right-hand rule around the axis), then move. Rotation and
// mirroring keep the selection's bounding box centred where it was. copy = keep the originals.
struct SelTransform {
    IVec3 move{};
    i32 rotate_axis = -1; // -1 = no rotation
    i32 turns = 0;        // quarter turns, any sign
    i32 mirror_axis = -1; // -1 = no mirror
    bool copy = false;
};
// Moves the selected voxels; the selection follows them. Fails (nothing changed) if a voxel would
// leave the coordinate range.
bool transform_selected(Part& part, Selection* sel, const SelTransform& t, u64* changed, std::string* error);

struct Clipboard {
    std::vector<IVec3> pos; // relative to `origin`
    std::vector<u16> value; // index into `colors`
    std::vector<PaletteEntry> colors;
    IVec3 origin{}; // model-space min of the copied voxels (default paste position)
    bool empty() const { return pos.empty(); }
};
void copy_selected(const Model& m, const Part& part, const Selection& sel, Clipboard* out);
// Pastes at `at` (part-local), maps colours to the target palette (same name and colour, else
// the same RGBA, else a new entry) and selects the pasted voxels. Fails if the palette is full.
bool paste(Model& m, Part& part, const Clipboard& clip, IVec3 at, Selection* sel, u64* changed,
           std::string* error);

} // namespace vf::model

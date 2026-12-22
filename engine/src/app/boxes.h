#pragma once

#include "blocks/box_model.h"

#include <deque>
#include <optional>
#include <string>
#include <utility>
#include <vector>

struct VfEngine;

// The box model being edited (chapter 11, "Формы блоков и текстуры", ADR-052). The viewport shows it as
// a locked model: a thin plate of voxels per face, a voxel per texel, so light, screenshots and picking
// of single pixels work as for any model.
namespace vf {

struct BoxRuntime {
    blocks::BoxModel model;
    std::string path; // empty: never saved
    bool open = false, dirty = false;
    // Block state to look at: elements whose `when` it does not meet are hidden.
    std::vector<std::pair<std::string, std::string>> state;

    struct Step {
        blocks::BoxModel model; // the other side of the change; pictures are shared, not copied
        std::string painted;    // slot of a stroke that box.texture.paint may continue
    };
    std::deque<Step> undo, redo;

    u32 doc = 0; // the model that shows it
    struct Plate {
        u32 part = 0, element = 0;
        u8 face = 0;
        i32 width = 0, height = 0;
        u64 key = 0; // of its colours
    };
    std::vector<Plate> plates;
};

// Remembers the model before a change. `paint`: slot of a stroke; `more` joins it to the last one.
void push_box_edit(BoxRuntime& b, blocks::BoxModel before, std::string paint = {}, bool more = false);
bool undo_box_edit(BoxRuntime& b, bool forward);

void sync_boxes(VfEngine& e, bool activate); // only faces that changed are written
bool boxes_active(const VfEngine& e);

struct BoxHit {
    bool hit = false;
    u32 element = 0;
    u8 face = 0;
    bool has_pixel = false; // the face shows a picture here
    i32 x = 0, y = 0;       // the pixel of its texture
    f32 t = 0;
};
BoxHit box_pick(const VfEngine& e, const model::Vec3& origin, const model::Vec3& dir);
// A point of the block (0..16) in the coordinates of the viewport.
constexpr model::Vec3 kBoxShift{-8, 0, -8};

// Writes the model and its changed or new textures. New pictures go to the pack's textures/ when the
// model is saved to its models/, and next to the model otherwise.
[[nodiscard]] bool save_boxes(BoxRuntime& b, const std::string& path, std::vector<std::string>* written,
                              std::string* error);

} // namespace vf

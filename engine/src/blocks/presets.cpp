#include "blocks/shape.h"
#include "embed/shape_beam.h"
#include "embed/shape_block.h"
#include "embed/shape_button.h"
#include "embed/shape_column.h"
#include "embed/shape_door.h"
#include "embed/shape_fence.h"
#include "embed/shape_gate.h"
#include "embed/shape_ladder.h"
#include "embed/shape_layer.h"
#include "embed/shape_pane.h"
#include "embed/shape_plate.h"
#include "embed/shape_slab.h"
#include "embed/shape_slab_vertical.h"
#include "embed/shape_stairs.h"
#include "embed/shape_tile.h"
#include "embed/shape_trapdoor.h"
#include "embed/shape_wall.h"

// Shape templates of assets/editor/presets/shapes, embedded by CMake.
namespace vf::blocks {

bool preset_shapes(std::vector<Shape>* out, std::string* error) {
    using namespace presets;
    struct File {
        const char* name;
        const unsigned char* data;
        unsigned size;
    };
#define VF_SHAPE(n)                                                                                          \
    File {                                                                                                   \
        #n, k_shape_##n, k_shape_##n##_size                                                                  \
    }
    const File files[] = {
        // by name
        VF_SHAPE(beam),     VF_SHAPE(block), VF_SHAPE(button),        VF_SHAPE(column), VF_SHAPE(door),
        VF_SHAPE(fence),    VF_SHAPE(gate),  VF_SHAPE(ladder),        VF_SHAPE(layer),  VF_SHAPE(pane),
        VF_SHAPE(plate),    VF_SHAPE(slab),  VF_SHAPE(slab_vertical), VF_SHAPE(stairs), VF_SHAPE(tile),
        VF_SHAPE(trapdoor), VF_SHAPE(wall),
    };
#undef VF_SHAPE
    out->clear();
    for (const File& f : files) {
        const std::string_view text(reinterpret_cast<const char*>(f.data), f.size);
        Shape s;
        if (!parse_shape(text, std::string("<engine>/") + f.name + ".vfshape.toml", &s, error)) {
            return false;
        }
        out->push_back(std::move(s));
    }
    return true;
}

} // namespace vf::blocks

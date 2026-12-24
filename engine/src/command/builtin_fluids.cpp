// Flowing fluids: world.fluids (docs/architecture/06, "Жидкости"; ADR-079).
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"

#include <yyjson.h>

namespace vf {
namespace {

VfResult world_fluids(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const sim::Fluids& f = e.voxels.fluids;
    out.begin_object();
    out.key("types");
    out.begin_array();
    for (const world::VoxelType& t : e.voxels.registry.types()) {
        if (t.flow.reach == 0) {
            continue;
        }
        out.begin_object();
        out.key("type");
        out.string(t.name);
        out.key("reach");
        out.u64(t.flow.reach);
        out.key("every");
        out.u64(t.flow.every);
        out.key("renews");
        out.boolean(t.flow.renews);
        out.end_object();
    }
    out.end_array();
    out.key("still");
    out.boolean(f.pending() == f.waiting());
    out.key("moving");
    out.u64(f.pending() - f.waiting());
    out.key("waiting");
    out.u64(f.waiting());
    out.key("changed");
    out.u64(f.changed());
    out.key("looked_at");
    out.u64(f.looked_at());
    out.key("dropped");
    out.u64(f.dropped());
    out.end_object();
    return VF_OK;
}

} // namespace

void register_fluid_commands(VfEngine& e) {
    e.commands.add_native(
        {"world.fluids", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Fluids that flow (voxel types with 'flow'): their types; still: nothing moves; moving: cells that "
         "will be looked at; waiting: cells at the edge of the loaded chunks; since the start: changed "
         "voxels, "
         "looked_at cells, dropped ones (too many at once). A state is type[level=source|1..reach|falling].",
         R"({"type":"object","properties":{},"additionalProperties":false})", world_fluids});
}

} // namespace vf

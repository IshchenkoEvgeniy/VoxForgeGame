#pragma once

// Shared by the viewport commands (builtin_view.cpp) and rendering to files (builtin_render.cpp).
#include "render/lighting.h"

#include <string>
#include <vector>
#include <yyjson.h>

struct VfEngine;
namespace vf::render {
class Renderer;
}
namespace vf::model {
struct Model;
}

namespace vf::viewcmd {

// The window's renderer, or (headless) an offscreen one created on first use.
render::Renderer* get_renderer(VfEngine& e, std::string* error);
// Parameters shading, sun [yaw, pitch] (degrees), shadows, glow; absent ones keep their values.
bool get_lighting(yyjson_val* p, render::Lighting* light, std::string* error);
const char* shading_name(render::Shading s);
// A model as a square icon with a clear background (builtin_render.cpp).
bool render_icon(render::Renderer& r, model::Model& m, u32 side, std::vector<u8>* rgba, std::string* error);

} // namespace vf::viewcmd

#define VF_V_LIGHTING                                                                                        \
    R"j("shading":{"type":"string","enum":["solid","studio","sun","game"]},"sun":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2,"description":"[yaw, pitch] in degrees: where the sun stands (yaw 0: in front of the model); turns shading to sun, unless it is game"},"shadows":{"type":"boolean"},"glow":{"type":"boolean"})j"

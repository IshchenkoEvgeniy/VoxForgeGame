// Block models of boxes with textures (phase 3 E6b, ADR-052).
#include "app/boxes.h"
#include "app/engine.h"
#include "command/commands.h"
#include "editor/editor.h"
#include "platform/platform.h"
#include "test.h"

#include <cmath>
#include <cstdio>
#include <format>
#include <imgui.h>
#include <memory>
#include <yyjson.h>

using namespace vf;
using namespace vf::blocks;

namespace {

constexpr const char* kDir = "target/vf-test-logs/boxes";
constexpr u32 kRed = 0xFF0000FF, kBlue = 0xFFFF0000;

bool near(const model::Vec3& a, const model::Vec3& b) {
    return std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]) < 1e-3f;
}

VfResult call(VfEngine& e, const char* cmd, const std::string& params, std::string* error,
              std::string* reply = nullptr) {
    yyjson_doc* doc = yyjson_read(params.data(), params.size(), 0);
    JsonWriter out;
    const VfResult r = execute_command(e, "test", cmd, yyjson_doc_get_root(doc), out, error);
    yyjson_doc_free(doc);
    if (reply) {
        *reply = out.str();
    }
    return r;
}

std::string base64(std::string_view s) {
    constexpr std::string_view k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (usize i = 0; i < s.size(); i += 3) {
        u32 v = 0;
        for (usize j = 0; j < 3; ++j) {
            v = v << 8 | (i + j < s.size() ? static_cast<u8>(s[i + j]) : 0u);
        }
        for (usize j = 0; j < 4; ++j) {
            out += j <= s.size() - i ? k[v >> (18 - 6 * j) & 63] : '=';
        }
    }
    return out;
}

void pixel_tests(test::Runner& t) {
    t.begin("boxes: pixels of a texture");
    model::Image img = make_texture(8, 4, kRed);
    const Pixel dot[] = {{2, 1}, {-1, 0}, {8, 0}, {0, 4}};
    VF_CHECK(t, paint(img, PixelTool::Pencil, dot, kBlue) == 1 && img.at(2, 1) == kBlue);
    VF_CHECK(t, paint(img, PixelTool::Pencil, dot, kBlue) == 0);
    const Pixel wall[] = {{4, 0}, {4, 3}};
    VF_CHECK(t, paint(img, PixelTool::Line, wall, kBlue) == 4);
    const Pixel right[] = {{6, 2}};
    VF_CHECK(t, paint(img, PixelTool::Fill, right, 0) == 12 && img.at(0, 0) == kRed && img.at(7, 3) == 0);
    const Pixel at[] = {{4, 0}};
    VF_CHECK(t, paint(img, PixelTool::Replace, at, kRed) == 5 && img.at(2, 1) == kRed);
    const Pixel corners[] = {{1, 2}, {0, 1}};
    VF_CHECK(t, paint(img, PixelTool::Rect, corners, kBlue) == 4 && img.at(0, 1) == kBlue);
    model::Image back;
    std::string error;
    VF_CHECK(t, model::decode_image(model::encode_png(img), &back, &error) && back.pixels == img.pixels);
}

void geometry_tests(test::Runner& t) {
    t.begin("boxes: faces, UV and turns");
    BoxElement e;
    e.from = {4, 0, 6};
    e.to = {12, 10, 10};
    for (u8 d = 0; d < 6; ++d) { // right x down points into the box
        const FaceFrame f = face_frame(e, d);
        const model::Vec3 in{f.right[1] * f.down[2] - f.right[2] * f.down[1],
                             f.right[2] * f.down[0] - f.right[0] * f.down[2],
                             f.right[0] * f.down[1] - f.right[1] * f.down[0]};
        const IVec3 n = kDirVec[d];
        VF_CHECK(t, in[0] * static_cast<f32>(n.x) + in[1] * static_cast<f32>(n.y) +
                            in[2] * static_cast<f32>(n.z) <
                        0);
    }
    // South, seen from outside: west is on the left.
    f32 uv[4];
    face_uv(e, static_cast<u8>(4 - 2), uv);
    VF_CHECK(t, uv[0] == 4 && uv[1] == 6 && uv[2] == 12 && uv[3] == 16);
    e.angles = {0, 90, 0};
    e.origin = {8, 0, 8};
    VF_CHECK(t, near(element_matrix(e).point({12, 0, 8}), {8, 0, 4})); // counter-clockwise from above
    BoxFace& f = e.faces[2];
    f.has_uv = true;
    f.uv[0] = 4, f.uv[1] = 0, f.uv[2] = 0, f.uv[3] = 4; // mirrored
    FaceGrid g = face_grid(e, 2, 16, 16);
    VF_CHECK(t, g.width == 4 && g.height == 4 && g.cells[0] == 3 && g.cells[3] == 0);
    f.uv[0] = 0, f.uv[2] = 4, f.rotation = 90; // clockwise: the bottom left comes to the top left
    g = face_grid(e, 2, 16, 16);
    VF_CHECK(t, g.cells[0] == 3 * 16 && g.cells[3] == 0);
}

void file_tests_(test::Runner& t) {
    t.begin("boxes: files of chapter 08");
    BoxModel m;
    m.name = "torch";
    m.textures.push_back({"main", {}, std::make_shared<model::Image>(make_texture(16, 16, kRed)), true});
    BoxElement e;
    e.name = "stick \"A\"";
    e.from = {7, 0, 7};
    e.to = {9, 10.5f, 9};
    e.angles = {0, 0, 22.5f};
    e.origin = {8, 0, 8};
    e.when = {{"lit", {"true"}}, {"facing", {"north", "south"}}};
    e.wind = 0.5f;
    e.faces[1].on = false;
    e.faces[4].has_uv = true;
    e.faces[4].uv[2] = 2;
    e.faces[4].rotation = 270;
    e.faces[5].cull = true;
    m.elements = {BoxElement{}, e};
    BoxRuntime b;
    b.model = m;
    std::string error, text;
    std::vector<std::string> written, warnings;
    VF_CHECK(t, platform::dir_create_all(kDir));
    const std::string path = platform::path_absolute(std::string(kDir) + "/torch.toml");
    std::remove(platform::path_absolute(std::string(kDir) + "/torch_main.png").c_str());
    VF_CHECK(t, save_boxes(b, path, &written, &error) && written.size() == 2 && !b.dirty);
    VF_CHECK(t, platform::file_read_all(path, &text, 1 << 20, &error));
    BoxModel back;
    VF_CHECK(t, parse_box_model(text, path, &back, &warnings, &error) && warnings.empty());
    VF_CHECK(t, back.elements.size() == 2 && back.elements[1].name == e.name &&
                    back.elements[1].angles == e.angles && back.elements[1].wind == e.wind &&
                    back.elements[1].when.size() == 2);
    for (u8 d = 0; back.elements.size() == 2 && d < 6; ++d) {
        VF_CHECK(t, back.elements[1].faces[d].on == e.faces[d].on &&
                        (!e.faces[d].on || back.elements[1].faces[d] == e.faces[d]));
    }
    VF_CHECK(t, back.textures.size() == 1 && back.textures[0].image &&
                    back.textures[0].image->pixels == m.textures[0].image->pixels);
    VF_CHECK(t, box_model_to_toml(back, path) == text); // stable
    // A picture that is not this model's is not overwritten.
    BoxRuntime other;
    other.model = m;
    VF_CHECK(t,
             !save_boxes(other, path, &written, &error) && error.find("torch_main.png") != std::string::npos);
    // The example of chapter 08: one axis, and slots that a family fills.
    const std::string doc =
        "[[element]]\nfrom = [6, 0, 6]\nto = [10, 24, 10]\nfaces = { all = { texture = \"#main\" } }\n"
        "[[element]]\nfrom = [7, 9, 0]\nto = [9, 12, 6]\nrotation = { axis = \"y\", angle = 45, origin = [8, "
        "8, 8] }\n"
        "faces = { all = { texture = \"#main\" } }\nwhen = { north = true }\n";
    VF_CHECK(t, parse_box_model(doc, path, &back, &warnings, &error) && back.elements[1].angles[1] == 45);
    // `turns`: the boxes of the other sides are those of "north" around the middle of the block.
    VF_CHECK(t, parse_box_model("turns = \"facing\"\n[[element]]\nfrom = [1, 0, 12]\nto = [3, 16, 16]\n"
                                "rotation = { angles = [30, 0, 0], origin = [2, 4, 14] }\n",
                                path, &back, &warnings, &error) &&
                    back.turns == "facing" &&
                    box_model_to_toml(back, path).find("turns = \"facing\"") != std::string::npos);
    for (const auto& [side, x, z] : {std::tuple{"north", 2.0f, 14.0f},
                                     {"west", 14.0f, 14.0f},
                                     {"south", 14.0f, 2.0f},
                                     {"east", 2.0f, 2.0f}}) {
        const model::Vec3 p =
            element_matrix(turned_to(back.elements[0], side)).point(turned_to(back.elements[0], side).origin);
        VF_CHECK(t, std::abs(p[0] - x) < 1e-3f && std::abs(p[1] - 4) < 1e-3f && std::abs(p[2] - z) < 1e-3f);
    }
    VF_CHECK(t, !parse_box_model("turns = \"facing\"\n[[element]]\nrotation = { angles = [0, 0, 45] }\n",
                                 path, &back, &warnings, &error));
    VF_CHECK(t, !parse_box_model("[[element]]\nfrom = [6, 0, 6]\nto = [1, 24, 10]\n", path, &back, &warnings,
                                 &error) &&
                    error.find("torch.toml") != std::string::npos);
}

void import_tests(test::Runner& t) {
    t.begin("boxes: Blockbench and Java models");
    model::Image img = make_texture(32, 32, kRed);
    img.pixels[0] = kBlue;
    const std::string project = std::format(
        R"({{"meta":{{"format_version":"4.5","model_format":"free"}},"resolution":{{"width":32,"height":32}},)"
        R"("elements":[{{"name":"arm","type":"cube","from":[-2,0,-2],"to":[2,8,2],"rotation":[0,45,10],"origin":[0,0,0],)"
        R"("faces":{{"north":{{"uv":[0,0,8,16],"texture":0,"rotation":90}},"east":{{"uv":[0,0,4,4],"texture":null}}}}}},)"
        R"({{"name":"point","type":"locator"}}],"outliner":[{{"name":"turned","rotation":[0,20,0],"children":[]}}],)"
        R"("textures":[{{"name":"Oak Skin.png","source":"data:image/png;base64,{}"}}]}})",
        base64(model::encode_png(img)));
    BoxModel m;
    std::vector<std::string> warnings;
    std::string error;
    VF_CHECK(t, import_blockbench(project, "x/arm.bbmodel", &m, &warnings, &error));
    VF_CHECK(t, m.name == "arm" && m.elements.size() == 1 && warnings.size() == 2); // the locator, the group
    VF_CHECK(t, m.textures.size() == 1 && m.textures[0].slot == "oak_skin" && m.textures[0].image &&
                    m.textures[0].image->at(0, 0) == kBlue);
    if (m.elements.size() == 1) {
        const BoxElement& e = m.elements[0];
        VF_CHECK(t, near(e.from, {6, 0, 6}) && near(e.origin, {8, 0, 8}) && near(e.angles, {0, 45, 10}));
        VF_CHECK(t, e.faces[0].on && e.faces[0].uv[2] == 4 && e.faces[0].uv[3] == 8 &&
                        e.faces[0].rotation == 90);
        VF_CHECK(t, !e.faces[1].on && !e.faces[5].on);
    }
    warnings.clear();
    const std::string java =
        R"({"textures":{"all":"minecraft:block/none","side":"#all"},"elements":[{"from":[0,0,0],"to":[16,8,16],)"
        R"("rotation":{"origin":[8,8,8],"axis":"x","angle":-22.5},)"
        R"("faces":{"up":{"texture":"#side","cullface":"up"}}}]})";
    VF_CHECK(t, import_blockbench(java, "x/slab.json", &m, &warnings, &error) && warnings.size() == 1);
    VF_CHECK(t, m.elements[0].angles[0] == -22.5f && m.elements[0].faces[4].on &&
                    m.elements[0].faces[4].cull && m.elements[0].faces[4].texture == "none" &&
                    !m.elements[0].faces[0].on);
    for (const char* bad : {"", "[]", "{\"elements\":[{}]}", R"({"parent":"block/cube"})",
                            R"({"elements":[{"from":[0,0,0],"to":[999,1,1]}]})"}) {
        VF_CHECK(t, !import_blockbench(bad, "x/bad.json", &m, &warnings, &error) &&
                        error.find("bad.json") != std::string::npos);
    }
}

} // namespace

// Boxes by hand: what the mouse and the keys do in the window.
namespace vf::editor {
struct BoxTestAccess {
    test::Runner& t;
    VfEngine& e;
    Editor ed;

    platform::WindowEvents at(const model::Vec3& p, bool pressed) {
        platform::WindowEvents ev;
        const ViewProjector proj = viewport_projector(e, e.view.rect_w, e.view.rect_h);
        VF_CHECK(t, proj.project({p[0] - 8, p[1], p[2] - 8}, &ev.mouse_x, &ev.mouse_y));
        ev.left = true;
        ev.left_pressed = pressed;
        return ev;
    }
    void release() { ed.box_input(e, {}, true); }
    const BoxModel& m() { return e.boxes.model; }

    void run() {
        std::string error;
        e.view.rect_w = 1280;
        e.view.rect_h = 720;
        VF_CHECK(t, call(e, "box.new", R"({"name":"hand"})", &error) == VF_OK);
        VF_CHECK(t, call(e, "box.texture.add", R"({"slot":"main","color":"#ff0000"})", &error) == VF_OK);
        ed.box_action(e, Action::BoxAdd); // 4..12, 0..8, 4..12
        VF_CHECK(t, m().elements.size() == 1 && ed.m_box.selected == 0 && boxes_active(e) &&
                        e.boxes.plates.size() == 6);
        VF_CHECK(t, call(e, "view.camera", R"({"yaw":20,"pitch":35,"target":[0,4,0],"distance":60})",
                         &error) == VF_OK);

        // Pull the top by 4: one undo step for the whole drag.
        const usize before = e.boxes.undo.size();
        ed.box_input(e, at({8, 8, 8}, true), true);
        VF_CHECK(t, ed.m_box.pull && ed.m_box.face == 4);
        ed.box_input(e, at({8, 10, 8}, false), true);
        ed.box_input(e, at({8, 12, 8}, false), true);
        release();
        VF_CHECK(t, m().elements[0].to[1] == 12 && m().elements[0].from[1] == 0 &&
                        e.boxes.undo.size() == before + 1);
        platform::WindowEvents ev = at({8, 12, 8}, true); // with Shift the box moves
        ed.box_input(e, ev, true);
        ev = at({8, 15, 8}, false);
        ev.shift = true;
        ed.box_input(e, ev, true);
        release();
        VF_CHECK(t, m().elements[0].to[1] == 15 && m().elements[0].from[1] == 3);
        ed.undo(e, false);
        ed.undo(e, false);
        VF_CHECK(t, m().elements[0].to[1] == 8);

        // A stroke on the model paints exactly the pixels under the mouse, as one step.
        ed.box_action(e, Action::BoxPaint);
        const f32 blue[4] = {0, 0, 1, 1};
        std::copy(std::begin(blue), std::end(blue), ed.m_box.color);
        const usize steps = e.boxes.undo.size();
        ed.box_input(e, at({5.5f, 8, 6.5f}, true), true);
        ed.box_input(e, at({8.5f, 8, 6.5f}, false), true); // the mouse skipped two pixels
        release();
        const model::Image& img = *m().textures[0].image;
        u32 painted = 0;
        for (const u32 c : img.pixels) {
            painted += c == kBlue ? 1 : 0;
        }
        VF_CHECK(t, painted == 4 && img.at(5, 6) == kBlue && img.at(8, 6) == kBlue &&
                        e.boxes.undo.size() == steps + 1);
        ed.box_action(e, Action::BoxPick);
        ed.box_input(e, at({10.5f, 8, 10.5f}, true), true);
        release();
        VF_CHECK(t, ed.m_box.color[0] == 1 && ed.m_box.color[2] == 0 && e.boxes.undo.size() == steps + 1);
        ed.undo(e, false);
        VF_CHECK(t, m().textures[0].image->at(5, 6) == kRed);

        // Turned boxes are hit where they are seen.
        VF_CHECK(t, call(e, "box.set", R"({"elements":[{"index":0,"angles":[0,0,45],"origin":[8,0,8]}]})",
                         &error) == VF_OK);
        const model::Vec3 corner = element_matrix(m().elements[0]).point({11.5f, 8, 11.5f});
        ed.box_input(e, at(corner, false), true);
        VF_CHECK(t,
                 ed.m_box.hit.hit && ed.m_box.hit.face == 4 && ed.m_box.hit.x == 11 && ed.m_box.hit.y == 11);

        ed.box_action(e, Action::BoxDuplicate);
        VF_CHECK(t, m().elements.size() == 2 && m().elements[1].angles == m().elements[0].angles &&
                        ed.m_box.selected == 1);
        ed.box_action(e, Action::BoxDelete);
        VF_CHECK(t, m().elements.size() == 1 && ed.m_box.selected == -1);
        VF_CHECK(t, ed.action_available(e, Action::BoxAdd) && !ed.action_available(e, Action::StandCheck));
        VF_CHECK(t, ed.unsaved_blocks(e).size() == 1);

        // Conditions hide boxes in the state that is looked at.
        VF_CHECK(t,
                 call(e, "box.set", R"({"elements":[{"index":0,"when":{"open":true}}]})", &error) == VF_OK);
        VF_CHECK(t, call(e, "box.show", R"({"state":{"open":"false"}})", &error) == VF_OK &&
                        e.boxes.plates.empty());
        VF_CHECK(t, call(e, "box.show", R"({"state":{}})", &error) == VF_OK && e.boxes.plates.size() == 6);
        VF_CHECK(t, call(e, "box.new", "{}", &error) != VF_OK && error.find("unsaved") != std::string::npos);
        VF_CHECK(t, call(e, "box.set", R"({"elements":[{"index":4}]})", &error) != VF_OK);
        VF_CHECK(t, call(e, "box.add", R"({"elements":[{"from":[0,0,0],"to":[99,1,1]}]})", &error) != VF_OK);
        VF_CHECK(t, m().elements.size() == 1);

        // The panels drawn with a chosen box, and a click on the picture in the palette.
        VF_CHECK(t, call(e, "box.show", "{}", &error) == VF_OK);
        ed.m_box.selected = 0;
        ed.m_box.tool = 1;
        ed.m_box.erase = false;
        std::copy(std::begin(blue), std::end(blue), ed.m_box.color);
        ImGuiIO& io = ImGui::GetIO();
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        const std::vector<u32> was = m().textures[0].image->pixels;
        for (u32 frame = 0; frame < 6; ++frame) {
            io.DeltaTime = 1.0f / 60;
            io.AddMousePosEvent(100, 200);
            io.AddMouseButtonEvent(0, frame == 3);
            ImGui::NewFrame();
            f32 x = 0;
            for (const auto draw :
                 {&Editor::box_textures, &Editor::box_properties, &Editor::box_list, &Editor::box_tools}) {
                ImGui::SetNextWindowPos({x, 0});
                ImGui::SetNextWindowSize({300, 700});
                ImGui::Begin(std::to_string(x).c_str());
                (ed.*draw)(e);
                ImGui::End();
                x += 310;
            }
            ImGui::EndFrame();
        }
        u32 changed = 0;
        for (usize i = 0; i < was.size(); ++i) {
            changed += was[i] != m().textures[0].image->pixels[i] ? 1 : 0;
        }
        VF_CHECK(t, changed == 1 && m().elements.size() == 1 && ed.m_box.selected == 0);

        // The library: kinds of files, names, the search folder without a picture of broken ones.
        ed.m_library.folder = "examples";
        ed.library_scan(e, false);
        usize models = 0, stands = 0;
        for (const LibraryUi::Entry& x : ed.m_library.entries) {
            models += x.command == "model.open" ? 1 : 0;
            stands += x.command == "bench.open" ? 1 : 0;
        }
        VF_CHECK(t, models >= 3 && stands >= 1);
    }
};
} // namespace vf::editor

namespace {
void window_tests(test::Runner& t) {
    t.begin("editor: boxes by hand");
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().DisplaySize = {1280, 720};
    {
        auto e = std::make_unique<VfEngine>();
        register_model_commands(*e);
        register_view_commands(*e);
        register_blocks_commands(*e);
        register_box_commands(*e);
        auto access = std::make_unique<editor::BoxTestAccess>(t, *e);
        access->run();
    }
    ImGui::DestroyContext();
}
} // namespace

void run_box_tests(vf::test::Runner& t) {
    pixel_tests(t);
    geometry_tests(t);
    file_tests_(t);
    import_tests(t);
    window_tests(t);
}

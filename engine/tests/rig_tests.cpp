// Native tests of the skeleton and animation (model/rig): poses, curves, clips, files, undo, export;
// and of the editor's Pose mode and Timeline, driven by synthetic input without a window.
#include "app/engine.h"
#include "command/commands.h"
#include "editor/editor.h"
#include "model/file.h"
#include "model/mesh_export.h"
#include "model/ops.h"
#include "model/session.h"
#include "test.h"

#include <cmath>
#include <format>
#include <imgui.h>
#include <memory>
#include <yyjson.h>

using namespace vf;
using namespace vf::model;

namespace {

bool near(const Vec3& a, const Vec3& b, f32 eps = 1e-3f) {
    return std::abs(a[0] - b[0]) < eps && std::abs(a[1] - b[1]) < eps && std::abs(a[2] - b[2]) < eps;
}

Key key(i32 frame, Vec3 value, Interp interp = Interp::Smooth) {
    Key k;
    k.frame = frame;
    k.value = value;
    k.interp = interp;
    return k;
}

// hips -> arm -> hand; the body follows hips, the hand part follows the arm's chain through its parent.
Model figure() {
    Model m = Model::make_default("figure");
    m.parts[0].name = "body";
    m.parts[0].volume.fill_box({{-4, 0, -2}, {3, 9, 1}}, 1);
    Part arm;
    arm.id = m.next_part_id++;
    arm.name = "arm";
    arm.parent = m.parts[0].id;
    arm.offset = {4, 6, 0};
    arm.volume.fill_box({{0, 0, 0}, {7, 1, 1}}, 2);
    m.parts.push_back(std::move(arm));
    m.rig.bones = {{1, "hips", 0, {0, 0, 0}, {0, 8, 0}}, {2, "arm", 1, {4, 7, 1}, {12, 7, 1}}};
    m.rig.next_bone_id = 3;
    m.parts[0].bone = 1;
    m.parts[1].bone = 2;
    Clip c;
    c.id = m.rig.next_clip_id++;
    c.name = "wave \"1\"";
    c.length = 20;
    c.set_key(2, Channel::Rotation, key(0, {0, 0, 0}));
    c.set_key(2, Channel::Rotation, key(10, {0, 0, 90}));
    c.set_key(2, Channel::Rotation, key(20, {0, 0, 0}));
    c.set_key(1, Channel::Location, key(0, {0, 0, 0}, Interp::Linear));
    c.set_key(1, Channel::Location, key(20, {0, 10, 0}));
    c.set_visible(m.parts[1].id, {5, false});
    c.set_visible(m.parts[1].id, {15, true});
    c.events = {{10, "hit"}};
    m.rig.clips.push_back(c);
    return m;
}

void pose_tests(test::Runner& t) {
    t.begin("rig: poses");
    const Model m = figure();
    std::vector<Affine> b;
    Pose pose;
    bone_matrices(m.rig, pose, &b);
    VF_CHECK(t, b.size() == 2 && b[0].identity() && b[1].identity());
    // The arm turns about its own joint, then the hips carry it.
    pose.set({2, {}, {0, 0, 90}, {1, 1, 1}});
    pose.set({1, {5, 0, 0}, {0, 90, 0}, {2, 2, 2}});
    bone_matrices(m.rig, pose, &b);
    VF_CHECK(t, near(b[1].point({12, 7, 1}), b[0].point({4, 15, 1})));
    VF_CHECK(t, near(b[0].point({4, 7, 1}), {5 + 2, 14, -8}));
    VF_CHECK(t, near((inverse(b[1]) * b[1]).point({3, -4, 5}), {3, -4, 5}));
    // Any order of bones in the list: the parent may come later.
    Rig swapped = m.rig;
    std::swap(swapped.bones[0], swapped.bones[1]);
    std::vector<Affine> s;
    bone_matrices(swapped, pose, &s);
    VF_CHECK(t, near(s[0].point({1, 2, 3}), b[1].point({1, 2, 3})));
    pose.set({2});
    VF_CHECK(t, pose.bones.size() == 1); // at rest: not stored
    VF_CHECK(t, part_bone(m, m.parts[1]) == 2);
    Model inherited = figure();
    inherited.parts[1].bone = 0;
    VF_CHECK(t, part_bone(inherited, inherited.parts[1]) == 1);

    // Angles -> matrix -> angles gives the same turn, near the angles it started from.
    u32 rng = 7;
    auto angle = [&](f32 range) {
        rng = rng * 1664525u + 1013904223u;
        return (static_cast<f32>(rng >> 16) / 65535.0f - 0.5f) * 2 * range;
    };
    bool same = true, close = true;
    for (i32 i = 0; i < 2000; ++i) {
        const Vec3 a{angle(400), i % 50 == 0 ? 90.0f : angle(400), angle(400)};
        const Affine r = rotation_matrix(a);
        const Vec3 near_a{a[0] + angle(3), a[1] + angle(3), a[2] + angle(3)};
        const Vec3 back = rotation_angles(r, near_a);
        const Affine q = rotation_matrix(back);
        same &= near(q.vector({1, 2, 3}), r.vector({1, 2, 3}), 0.02f);
        if (std::abs(std::cos(a[1] * 3.14159265f / 180)) > 0.1f) {
            close &= near(back, a, 0.1f);
        }
    }
    VF_CHECK(t, same);
    VF_CHECK(t, close);

    // A quarter turn about a joint maps voxels exactly, whatever side of the centre the joint is on.
    for (const i32 axis : {0, 1, 2}) {
        for (const f32 degrees : {90.0f, 180.0f, 270.0f}) {
            VolumeTransform vt;
            vt.axis = axis;
            vt.degrees = degrees;
            vt.has_center = true;
            vt.center[0] = 3, vt.center[1] = -2, vt.center[2] = 5;
            voxel::Volume in, out;
            in.set({1, 2, 3}, 1);
            in.set({7, -4, 0}, 2);
            std::string error;
            VF_CHECK(t, transform_volume(in, vt, 4096, &out, &error) && out.count() == 2);
            Vec3 deg{};
            deg[static_cast<usize>(axis)] = degrees;
            const Affine r = rotation_matrix(deg);
            for (const IVec3 p : {IVec3{1, 2, 3}, IVec3{7, -4, 0}}) {
                const Vec3 q = r.vector({static_cast<f32>(p.x) + 0.5f - 3, static_cast<f32>(p.y) + 0.5f + 2,
                                         static_cast<f32>(p.z) + 0.5f - 5});
                const IVec3 to{static_cast<i32>(std::floor(q[0] + 3)), static_cast<i32>(std::floor(q[1] - 2)),
                               static_cast<i32>(std::floor(q[2] + 5))};
                VF_CHECK(t, out.get(to) == in.get(p));
            }
        }
    }
}

void curve_tests(test::Runner& t) {
    t.begin("rig: curves and clips");
    Track tr{1,
             Channel::Location,
             {key(0, {0, 0, 0}, Interp::Linear), key(10, {10, 0, 0}, Interp::Constant), key(20, {0, 0, 0})}};
    VF_CHECK(t, near(sample(tr, 5, false, 20), {5, 0, 0}) && near(sample(tr, 19.9f, false, 20), {10, 0, 0}));
    VF_CHECK(t, near(sample(tr, -5, false, 20), {0, 0, 0}) && near(sample(tr, 99, false, 20), {0, 0, 0}));
    // Smooth passes through every key and never leaves the range of the two keys around it.
    Track s{
        1, Channel::Location, {key(0, {0, 0, 0}), key(4, {8, 1, 0}), key(9, {9, -3, 0}), key(20, {0, 5, 0})}};
    bool inside = true;
    for (usize i = 0; i + 1 < s.keys.size(); ++i) {
        const Key &a = s.keys[i], &b = s.keys[i + 1];
        VF_CHECK(t, near(sample(s, static_cast<f32>(a.frame), false, 20), a.value));
        for (f32 f = static_cast<f32>(a.frame); f < static_cast<f32>(b.frame); f += 0.1f) {
            const Vec3 v = sample(s, f, false, 20);
            for (usize c = 0; c < 3; ++c) {
                inside &= v[c] >= std::min(a.value[c], b.value[c]) - 1e-3f &&
                          v[c] <= std::max(a.value[c], b.value[c]) + 1e-3f;
            }
        }
    }
    VF_CHECK(t, inside);
    // A closed loop has the same slope on both sides of its seam.
    Track l{1,
            Channel::Location,
            {key(0, {0, 0, 0}), key(5, {5, 0, 0}), key(15, {-5, 0, 0}), key(20, {0, 0, 0})}};
    const f32 after = sample(l, 0.01f, true, 20)[0] / 0.01f, before = -sample(l, 19.99f, true, 20)[0] / 0.01f;
    VF_CHECK(t, after > 0.5f && std::abs(after - before) < 0.05f);
    // Bezier: the slopes are the key's own.
    Track z{1, Channel::Location, {key(0, {0, 0, 0}, Interp::Bezier), key(10, {0, 0, 0}, Interp::Bezier)}};
    z.keys[0].out = {2, 0, 0};
    z.keys[1].in = {-2, 0, 0};
    VF_CHECK(t, near(sample(z, 5, false, 10), {5, 0, 0}));

    Clip c;
    c.fps = 10;
    c.length = 20;
    VF_CHECK(t, std::abs(clip_frame(c, 2.5) - 5) < 1e-3f);
    c.loop = Loop::Once;
    VF_CHECK(t, clip_frame(c, 9) == 20.0f);
    c.loop = Loop::PingPong;
    VF_CHECK(t, std::abs(clip_frame(c, 2.5) - 15) < 1e-3f && std::abs(clip_frame(c, 4.5) - 5) < 1e-3f);

    const Model m = figure();
    const Clip& w = m.rig.clips[0];
    VF_CHECK(t, part_visible(m.parts[1], &w, 5) == false && part_visible(m.parts[1], &w, 15));
    VF_CHECK(t, !part_visible(m.parts[1], &w, 0)); // the first key also holds before it
    VF_CHECK(t, part_visible(m.parts[0], &w, 5) && part_visible(m.parts[1], nullptr, 5));
    Pose pose;
    apply_clip(w, 10, &pose);
    VF_CHECK(t, near(pose.get(1).location, {0, 5, 0}) && near(pose.get(2).rotation, {0, 0, 90}));
    Rig rig = m.rig;
    rig.remove_bone(1);
    VF_CHECK(t, rig.bones.size() == 1 && rig.bones[0].parent == 0 && rig.clips[0].tracks.size() == 1);
    rig.part_removed(m.parts[1].id);
    VF_CHECK(t, rig.clips[0].visible.empty());
}

void rig_file_tests(test::Runner& t) {
    t.begin("rig: files, undo, export");
    Model m = figure();
    m.parts[1].has_pivot = true;
    m.parts[1].pivot = {0.5f, 1, -2};
    m.references.push_back({1, "front", "C:/a \"b\".png", 0, {1, 2.5f, 3}, 20, 0.25f, true, false});
    m.next_reference_id = 2;
    m.rig.clips[0].tracks[0].keys[0].interp = Interp::Bezier;
    m.rig.clips[0].tracks[0].keys[0].out = {0.1f, 0, -1e-3f};
    const std::string text = model_to_toml(m, 1, "f.bin"), bin = model_to_bin(m);
    Model back;
    u32 active = 0;
    std::string error;
    VF_CHECK(t, model_from_files(text, "f.toml", bin, &back, &active, &error));
    if (!error.empty()) {
        std::printf("    %s\n", error.c_str());
    }
    VF_CHECK(t, back.rig == m.rig && back.references == m.references && back.hash() == m.hash());
    VF_CHECK(t,
             back.parts[1].bone == 2 && back.parts[1].has_pivot && back.parts[1].pivot == m.parts[1].pivot);
    VF_CHECK(t, model_to_toml(back, 1, "f.bin") == text);
    // A file of version 2 is the same without the new sections.
    const Model plain = Model::make_default("plain");
    std::string old = model_to_toml(plain, 1, "f.bin");
    VF_CHECK(t, old.find("bone") == std::string::npos && old.find("clip") == std::string::npos);
    old.replace(old.find("version = 3"), 11, "version = 2");
    VF_CHECK(t, model_from_files(old, "f.toml", model_to_bin(plain), &back, &active, &error) &&
                    back.hash() == plain.hash());
    struct Bad {
        const char *from, *to, *what;
    };
    for (const Bad& b : {Bad{"parent = 1\nhead", "parent = 9\nhead", "parent that does not exist"},
                         Bad{"parent = 0\nhead", "parent = 2\nhead", "its own ancestor"},
                         Bad{"channel = \"location\"", "channel = \"color\"", "no such bone or channel"},
                         Bad{"bone = 2\npivot", "bone = 7\npivot", "follows bone 7"},
                         Bad{"interp = \"bezier\"", "interp = \"magic\"", "'interp' must be"},
                         Bad{"loop = \"loop\"", "loop = \"twice\"", "'loop' must be"},
                         Bad{"part = 2\nkeys", "part = 5\nkeys", "part 5, which does not exist"},
                         Bad{"head = [4.0, 7.0, 1.0]", "head = [4.0, nan, 1.0]", "'head' must be"}}) {
        std::string s = text;
        const usize at = s.find(b.from);
        VF_CHECK(t, at != std::string::npos);
        if (at == std::string::npos) {
            std::printf("    not in the file: %s\n", b.from);
            continue;
        }
        s.replace(at, std::strlen(b.from), b.to);
        error.clear();
        VF_CHECK(t, !model_from_files(s, "f.toml", bin, &back, &active, &error) &&
                        error.find(b.what) != std::string::npos);
        if (error.find(b.what) == std::string::npos) {
            std::printf("    %s -> %s\n", b.what, error.c_str());
        }
    }

    // Undo restores the rig, and a pose only in the step that changed it.
    Session session;
    Document& d = session.create(figure());
    const u64 before = d.model.hash();
    d.history.begin(d, "bone", "user", "{}");
    d.model.rig.bones[1].name = "wing";
    VF_CHECK(t, d.history.end(d));
    show_clip(d, 1, 10);
    VF_CHECK(t, d.pose.bones.size() == 2);
    VF_CHECK(t, d.history.undo(d) && d.model.hash() == before && d.pose.bones.size() == 2);
    d.history.begin(d, "pose", "user", "{}");
    d.pose.set({2, {}, {1, 2, 3}, {1, 1, 1}});
    VF_CHECK(t, d.history.end(d) && d.history.undo(d) && near(d.pose.get(2).rotation, {0, 0, 90}));

    std::string glb;
    MeshStats stats;
    VF_CHECK(t, export_gltf(figure(), false, &glb, &stats, &error) && stats.bones == 2 && stats.clips == 1);
    yyjson_doc* doc = yyjson_read(glb.data(), glb.size(), 0);
    yyjson_val* root = yyjson_doc_get_root(doc);
    yyjson_val* anim = yyjson_arr_get(yyjson_obj_get(root, "animations"), 0);
    VF_CHECK(t, yyjson_arr_size(yyjson_obj_get(root, "nodes")) == 5); // 2 parts, 2 bones, a switched mesh
    VF_CHECK(t, yyjson_arr_size(yyjson_obj_get(anim, "channels")) == 3);
    VF_CHECK(t, glb.find("\"name\":\"hit\"") != std::string::npos);
    yyjson_doc_free(doc);
}

} // namespace

// Reaches into the editor: panels are driven the way a person does, frame by frame.
namespace vf::editor {
struct EditorTestAccess {
    test::Runner& t;
    VfEngine& e;
    Editor ed;
    ImVec2 size{1200, 400};

    void frame(bool timeline = true) {
        ImGui::NewFrame();
        ed.m_title_timeline = "Timeline###timeline";
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(size);
        if (timeline) {
            ed.timeline(e);
        }
        ImGui::Render();
    }
    // Screen positions on the canvas: a frame, and a row (-2 the ruler, -1 events, 0.. the tracks).
    ImVec2 at(f32 frame, i32 row) const {
        const ImGuiStyle& st = ImGui::GetStyle();
        const f32 unit = ImGui::GetFontSize();
        const f32 top = ImGui::GetFrameHeight() * 2 + st.WindowPadding.y + st.ItemSpacing.y;
        return {st.WindowPadding.x + unit * 11 + (frame - ed.m_tl_start) * ed.m_tl_zoom,
                row == -2 ? top + 4 : top + unit * 1.4f + (static_cast<f32>(row) + 1.5f) * unit * 1.35f};
    }
    void press(ImVec2 p, bool down, int button = 0) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(p.x, p.y);
        frame();
        io.AddMouseButtonEvent(button, down);
        frame();
        frame();
    }
    void drag(ImVec2 a, ImVec2 b) {
        press(a, true);
        ImGui::GetIO().AddMousePosEvent((a.x + b.x) / 2, (a.y + b.y) / 2);
        frame();
        press(b, false);
        for (int i = 0; i < 40; ++i) { // longer than a double click
            frame();
        }
    }
    platform::WindowEvents events(f32 x, f32 y) const {
        platform::WindowEvents ev;
        ev.mouse_x = x;
        ev.mouse_y = y;
        return ev;
    }
    void keys(std::initializer_list<platform::Key> list) {
        platform::WindowEvents ev = events(0, 0);
        for (const platform::Key k : list) {
            ev.keys[ev.key_count++] = {k, 0};
        }
        ed.object_input(e, ev, true);
    }

    void run() {
        Document& d = e.models.create(figure());
        ed.set_pose_mode(e, true);
        VF_CHECK(t, e.view.pose && ed.m_pose_mode);
        ed.run(e, "view.timeline", "{\"clip\":1}");
        frame();
        frame();
        const Clip& c = d.model.rig.clips[0]; // rows: hips location, arm rotation, arm visible

        drag(at(3, -2), at(7, -2));
        VF_CHECK(t, d.frame == 7.0f);
        drag(at(10, 1), at(13, 1)); // a key in time
        VF_CHECK(t, c.find_track(2, Channel::Rotation)->keys[1].frame == 13);
        VF_CHECK(t, d.history.steps().size() == 1);
        drag(at(4, 2), {at(16, 2).x, at(16, 2).y + 4}); // the drag starts beside a key: a box
        VF_CHECK(t, ed.m_keys_sel.size() == 2);
        drag(at(5, 2), at(3, 2)); // both selected keys go together
        VF_CHECK(t, c.visible[0].keys[0].frame == 3 && c.visible[0].keys[1].frame == 13);
        drag(at(10, -1), at(12, -1));
        VF_CHECK(t, c.events.size() == 1 && c.events[0].frame == 12);
        press(at(6, -1), true);
        press(at(6, -1), false);
        press(at(6, -1), true); // the second click of a double click
        press(at(6, -1), false);
        VF_CHECK(t, c.events.size() == 2 && c.events[0].frame == 6 && c.events[0].name == "event");

        // The graph: a point dragged up by a known number of pixels.
        ed.select_bone(e, 2, false);
        ed.m_tl_curves = true;
        frame();
        const Key old = c.find_track(2, Channel::Rotation)->keys[1];
        const f32 bottom = size.y - ImGui::GetStyle().WindowPadding.y;
        const f32 top = at(0, 0).y - ImGui::GetFontSize() * 1.35f / 2;
        const f32 px = (bottom - top) / (ed.m_tl_high - ed.m_tl_low);
        const ImVec2 p{at(13, 0).x, bottom - (old.value[2] - ed.m_tl_low) * px};
        drag(p, {p.x + ed.m_tl_zoom, p.y + 30 * px});
        const Key now = c.find_track(2, Channel::Rotation)->keys[1];
        VF_CHECK(t, now.frame == 14 && std::abs(now.value[2] - 60) <= 1.01f && now.value[0] == 0);
        ed.m_keys_sel = {{2, 0, Channel::Rotation, 14}};
        const usize steps = d.history.position();
        VF_CHECK(t, ed.delete_keys(e) && c.find_track(2, Channel::Rotation)->keys.size() == 2);
        ed.run(e, "model.undo", "{}");
        VF_CHECK(t, d.history.position() == steps && c.find_track(2, Channel::Rotation)->keys.size() == 3);

        // Playback and jumps between keys.
        ed.toggle_play(e);
        VF_CHECK(t, e.view.playing);
        ed.toggle_play(e);
        VF_CHECK(t, !e.view.playing);
        ed.show_frame(e, 5);
        ed.jump_key(e, 1);
        VF_CHECK(t, d.frame == 13.0f); // the visibility key; events are not keys
        ed.jump_key(e, -1);
        VF_CHECK(t, d.frame == 3.0f);

        // Modal transforms of a bone: typed, by mouse, cancelled; keyed automatically.
        ed.show_frame(e, 0);
        e.view.rect_w = 800, e.view.rect_h = 600;
        e.view.camera.set_view(render::OrbitCamera::View::Front, false);
        viewport_frame_model(e);
        ed.begin_modal(e, Editor::kModalRotate, events(500, 300));
        using platform::Key;
        keys({Key::X, Key::D4, Key::D5, Key::Enter});
        VF_CHECK(t, ed.m_modal == Editor::kModalNone && near(d.pose.get(2).rotation, {45, 0, 0}));
        const usize position = d.history.position();
        ed.begin_modal(e, Editor::kModalMove, events(400, 300));
        ed.object_input(e, events(460, 280), true);
        const Vec3 moved = d.pose.get(2).location;
        VF_CHECK(t, moved[0] > 0.5f && moved[1] > 0.1f && std::abs(moved[2]) < 0.11f);
        keys({Key::Escape});
        VF_CHECK(t, near(d.pose.get(2).location, {0, 0, 0}) && d.history.position() == position);
        ed.m_auto_key = true;
        ed.begin_modal(e, Editor::kModalMove, events(400, 300));
        keys({Key::Y, Key::D3, Key::Enter});
        VF_CHECK(t, c.find_track(2, Channel::Location) &&
                        near(c.find_track(2, Channel::Location)->keys[0].value, {0, 3, 0}));
        VF_CHECK(t, d.history.position() == position + 1); // the pose and its key: one step
        // Under a turned parent the bone still moves along the model's axes.
        ed.m_auto_key = false;
        ed.run(e, "model.pose.set", "{\"bones\":[{\"bone\":1,\"rotation\":[0,0,90],\"scale\":[2,2,2]}]}");
        ed.begin_modal(e, Editor::kModalMove, events(400, 300));
        keys({Key::X, Key::D4, Key::Enter});
        VF_CHECK(t, near(d.pose.get(2).location, {0, 3 - 2, 0}));

        // Mirror: the arm has no other side, so it reflects itself; pose and key are one step.
        ed.run(e, "model.pose.set",
               "{\"bones\":[{\"bone\":2,\"location\":[1,2,3],\"rotation\":[10,20,30]}]}");
        ed.select_bone(e, 2, false);
        ed.m_auto_key = true;
        const usize before_mirror = d.history.position();
        ed.do_action(e, Action::MirrorPose, events(0, 0));
        VF_CHECK(t, near(d.pose.get(2).location, {-1, 2, 3}) && near(d.pose.get(2).rotation, {10, -20, -30}));
        VF_CHECK(t, near(c.find_track(2, Channel::Rotation)->keys[0].value, {10, -20, -30}));
        VF_CHECK(t, d.history.position() == before_mirror + 1);
        ed.m_auto_key = false;
        // Shading goes round: solid, studio, sun, as in the game.
        for (const render::Shading want :
             {render::Shading::Studio, render::Shading::Sun, render::Shading::Game, render::Shading::Solid}) {
            ed.do_action(e, Action::CycleShading, events(0, 0));
            VF_CHECK(t, e.view.light.shading == want);
        }

        // A click selects the bone, or the part's bone; leaving the mode puts the parts at rest.
        ed.run(e, "model.pose.reset", "{}");
        const ViewProjector proj = viewport_projector(e, 800, 600);
        f32 x = 0, y = 0;
        VF_CHECK(t, proj.project({0, 4, 0}, &x, &y));
        platform::WindowEvents click = events(x, y);
        click.left_pressed = click.left = true;
        frame(false);
        ed.object_input(e, click, true);
        VF_CHECK(t, ed.active_bone(e) == 1);
        ed.set_mode(e, true);
        VF_CHECK(t, !ed.m_pose_mode && ed.m_object_mode && !e.view.pose);
        ed.set_pose_mode(e, true);
        ed.set_pose_mode(e, false);
        VF_CHECK(t, !ed.m_pose_mode && !ed.m_object_mode);
    }
};
} // namespace vf::editor

void run_rig_tests(test::Runner& t) {
    pose_tests(t);
    curve_tests(t);
    rig_file_tests(t);

    t.begin("editor: Pose mode and Timeline by hand");
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1280, 720};
    io.DeltaTime = 1.0f / 60.0f;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures; // nothing is rendered
    {
        auto e = std::make_unique<VfEngine>();
        register_model_commands(*e);
        register_rig_commands(*e);
        register_view_commands(*e);
        auto access = std::make_unique<editor::EditorTestAccess>(t, *e);
        access->run();
    }
    ImGui::DestroyContext();
}

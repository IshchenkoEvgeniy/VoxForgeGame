// Native tests of model/: history (undo/redo by brick deltas and metadata) and selection transforms.
#include "model/history.h"
#include "model/ops.h"
#include "model/selection.h"
#include "model/session.h"
#include "test.h"

#include <vector>

using namespace vf;
using namespace vf::model;

namespace {

// One recorded edit, the way recorded<> wraps a command.
template <class F> void edit(Document& d, const char* label, F&& f) {
    d.history.begin(d, label, "test");
    f();
    d.history.end(d);
}

void history_tests(test::Runner& t) {
    t.begin("model: undo/redo restore exact hashes (voxels, palette, parts)");
    {
        Session s;
        Document& d = s.create(Model::make_default("h"));
        std::vector<u64> hashes{d.model.hash()};
        Part* body = d.model.find_part(1u);
        edit(d, "fill", [&] {
            d.history.track(*body);
            fill_box(body->volume, {{-40, 0, 0}, {40, 10, 5}}, EditMode::Add, 3);
        });
        hashes.push_back(d.model.hash());
        edit(d, "palette+sphere", [&] {
            d.history.track(*body);
            const u32 c = d.model.find_or_add_rgba(1, 2, 3, 255);
            u64 changed = 0;
            std::string err;
            PrimitiveDesc pd;
            pd.shape = Shape::Ellipsoid;
            pd.box = {{-10, -10, -10}, {20, 20, 20}};
            draw_primitive(body->volume, pd, EditMode::Add, static_cast<u16>(c), &changed, &err);
        });
        hashes.push_back(d.model.hash());
        edit(d, "part.add+fill", [&] {
            Part p;
            p.id = d.model.next_part_id++;
            p.name = "arm";
            p.offset = {5, 0, 0};
            d.model.parts.push_back(std::move(p));
            Part* arm = d.model.find_part(2u);
            d.history.track(*arm);
            fill_box(arm->volume, {{0, 0, 0}, {70, 3, 3}}, EditMode::Add, 5);
        });
        hashes.push_back(d.model.hash());
        edit(d, "part.remove body", [&] {
            Part* b = d.model.find_part(1u);
            d.history.track(*b);
            for (const IVec3 bc : b->volume.sorted_bricks()) {
                b->volume.put_brick(bc, voxel::Brick{});
            }
            std::erase_if(d.model.parts, [](const Part& x) { return x.id == 1; });
            d.active_part = 2;
        });
        hashes.push_back(d.model.hash());
        // An edit that changes nothing adds no step.
        edit(d, "noop", [&] {
            Part* arm = d.model.find_part(2u);
            d.history.track(*arm);
            fill_box(arm->volume, {{0, 0, 0}, {1, 1, 1}}, EditMode::Add, 5);
        });
        VF_CHECK(t, d.history.steps().size() == 4 && d.history.position() == 4);
        VF_CHECK(t, d.history.steps()[1].has_meta && !d.history.steps()[0].has_meta);

        bool ok = true;
        for (usize i = 4; i-- > 0;) {
            ok = ok && d.history.undo(d) && d.model.hash() == hashes[i];
        }
        VF_CHECK(t, ok);
        VF_CHECK(t, !d.history.undo(d) && d.model.parts.size() == 1 && d.model.voxel_count() == 0);
        for (usize i = 1; i <= 4; ++i) {
            ok = ok && d.history.redo(d) && d.model.hash() == hashes[i];
        }
        VF_CHECK(t, ok && !d.history.redo(d));
        // A new edit after undo drops the redo tail.
        d.history.undo(d);
        d.history.undo(d);
        edit(d, "branch", [&] {
            Part* b = d.model.find_part(1u);
            d.history.track(*b);
            b->volume.set({0, 100, 0}, 7);
        });
        VF_CHECK(t, d.history.steps().size() == 3 && d.history.position() == 3 && !d.history.redo(d));
    }

    t.begin("model: history memory budget evicts the oldest steps");
    {
        Session s;
        Document& d = s.create(Model::make_default("b"));
        d.history.set_budget(16 * 1024);
        Part* body = d.model.find_part(1u);
        u32 rng = 12345;
        for (i32 i = 0; i < 20; ++i) {
            edit(d, "set", [&] {
                d.history.track(*body);
                // Deltas are zstd-compressed: pseudo-random colours keep a step at several KB.
                for (i32 k = 0; k < 4000; ++k) {
                    rng = rng * 1664525u + 1013904223u;
                    body->volume.set({k % 32, i * 32 + (k / 32) % 32, (k / 1024) % 32},
                                     static_cast<u16>(1 + (rng >> 24) % 200));
                }
            });
        }
        VF_CHECK(t, d.history.bytes() <= 16 * 1024 || d.history.steps().size() == 1);
        VF_CHECK(t, d.history.evicted() > 0 && d.history.evicted() + d.history.steps().size() == 20);
        u32 undone = 0;
        while (d.history.undo(d)) {
            ++undone;
        }
        VF_CHECK(t, undone == d.history.steps().size() && d.model.voxel_count() > 0);
    }

    t.begin("model: history deltas are compressed");
    {
        Session s;
        Document& d = s.create(Model::make_default("c"));
        Part* body = d.model.find_part(1u);
        edit(d, "fill", [&] {
            d.history.track(*body);
            for (i32 x = 0; x < 64; ++x) { // 8 bricks, a stripe pattern: 8 KB+ each uncompressed
                for (i32 y = 0; y < 64; ++y) {
                    for (i32 z = 0; z < 64; ++z) {
                        body->volume.set({x, y, z}, static_cast<u16>(1 + (x / 4) % 2));
                    }
                }
            }
        });
        VF_CHECK(t, d.history.steps().size() == 1 && d.history.steps()[0].bricks() == 8);
        VF_CHECK(t, d.history.bytes() < 4 * 1024);
        const u64 h = d.model.hash();
        VF_CHECK(t, d.history.undo(d) && d.model.voxel_count() == 0);
        VF_CHECK(t, d.history.redo(d) && d.model.hash() == h);
    }

    t.begin("model: a group of edits is one undo step and keeps its commands");
    {
        Session s;
        Document& d = s.create(Model::make_default("g"));
        Part* body = d.model.find_part(1u);
        const u64 empty = d.model.hash();
        d.history.begin_group(d, "stroke", "user");
        VF_CHECK(t, d.history.group_open() && d.history.recording());
        for (i32 i = 0; i < 3; ++i) { // three dabs of a stroke, each a command
            d.history.begin(d, "model.brush", "user", "{\"points\":[]}");
            d.history.track(*body);
            fill_box(body->volume, {{i * 4, 0, 0}, {i * 4 + 2, 2, 2}}, EditMode::Add, 2);
            d.history.end(d);
        }
        d.history.begin(d, "model.brush", "user", "{\"bad\":1}");
        d.history.discard_group_command(); // a failed command is forgotten
        d.history.end(d);
        VF_CHECK(t, d.history.steps().empty() && d.history.group_open()); // nothing until the group closes
        VF_CHECK(t, d.history.end(d) && !d.history.group_open() && !d.history.recording());
        VF_CHECK(t, d.history.steps().size() == 1);
        const HistoryStep& st = d.history.steps()[0];
        VF_CHECK(t, st.label == "stroke" && st.source == "user" && st.group.size() == 3);
        VF_CHECK(t, st.group[0].cmd == "model.brush" && st.group[2].args == "{\"points\":[]}");
        const u64 painted = d.model.hash();
        VF_CHECK(t, d.history.undo(d) && d.model.hash() == empty);
        VF_CHECK(t, d.history.redo(d) && d.model.hash() == painted);

        // An empty group adds no step; the next single command has no group.
        d.history.begin_group(d, "nothing", "user");
        VF_CHECK(t, !d.history.end(d) && d.history.steps().size() == 1);
        edit(d, "fill", [&] {
            d.history.track(*body);
            fill_box(body->volume, {{0, 8, 0}, {1, 9, 1}}, EditMode::Add, 3);
        });
        VF_CHECK(t, d.history.steps().size() == 2 && d.history.steps()[1].group.empty());
    }
}

std::vector<IVec3> selected(const Selection& s) {
    std::vector<IVec3> out;
    for_each_selected(s.mask, [&](IVec3 p) { out.push_back(p); });
    return out;
}

void selection_tests(test::Runner& t) {
    t.begin("model: selection modes and wand");
    {
        Model m = Model::make_default("s");
        Part& p = m.parts[0];
        fill_box(p.volume, {{0, 0, 0}, {9, 0, 0}}, EditMode::Add, 1);
        fill_box(p.volume, {{5, 0, 0}, {9, 0, 0}}, EditMode::Add, 2);
        p.volume.set({20, 0, 0}, 1); // not connected
        Selection sel;
        voxel::Volume c;
        candidates_wand(p, {0, 0, 0}, true, &c);
        combine(&sel, p.id, c, SelectMode::Replace);
        VF_CHECK(t, sel.count() == 5);
        candidates_wand(p, {0, 0, 0}, false, &c);
        combine(&sel, p.id, c, SelectMode::Replace);
        VF_CHECK(t, sel.count() == 10);
        candidates_box(p, {{0, 0, 0}, {30, 0, 0}}, 1, &c);
        combine(&sel, p.id, c, SelectMode::Intersect);
        VF_CHECK(t, sel.count() == 5);
        candidates_box(p, {{3, 0, 0}, {30, 0, 0}}, 0, &c);
        combine(&sel, p.id, c, SelectMode::Subtract);
        VF_CHECK(t, sel.count() == 3);
        candidates_invert(p, sel, &c);
        VF_CHECK(t, c.count() == 8);
    }

    t.begin("model: face, grow, shrink and where selections");
    {
        Model m = Model::make_default("f");
        Part& p = m.parts[0];
        fill_box(p.volume, {{0, 0, 0}, {4, 2, 4}}, EditMode::Add, 1); // 5x3x5 block
        p.volume.set({2, 3, 2}, 2);                                   // a bump on the top face
        voxel::Volume c;
        candidates_face(p, {0, 2, 0}, {0, 1, 0}, false, &c);
        VF_CHECK(t, c.count() == 24); // the top layer minus the voxel under the bump
        VF_CHECK(t, c.get({2, 2, 2}) == 0 && c.get({4, 2, 4}) == 1 && c.get({0, 1, 0}) == 0);
        candidates_face(p, {0, 0, 0}, {-1, 0, 0}, false, &c);
        VF_CHECK(t, c.count() == 15); // the -X side, 3 x 5
        candidates_face(p, {2, 1, 2}, {0, 1, 0}, false, &c);
        VF_CHECK(t, c.count() == 0); // not an exposed face

        Selection sel;
        combine(
            &sel, p.id,
            [&] {
                voxel::Volume one;
                one.set({2, 1, 2}, 1);
                return one;
            }(),
            SelectMode::Replace);
        candidates_grow(p, sel, &c);
        VF_CHECK(t, c.count() == 7); // the voxel and its 6 neighbours
        combine(&sel, p.id, c, SelectMode::Replace);
        candidates_shrink(p, sel, &c);
        VF_CHECK(t, c.count() == 1 && c.get({2, 1, 2}) == 1); // erosion undoes the grow here
        candidates_all(p, &c);
        combine(&sel, p.id, c, SelectMode::Replace);
        candidates_shrink(p, sel, &c);
        VF_CHECK(t, c.count() == sel.count()); // everything selected: no unselected neighbour

        candidates_where(p, [](IVec3 q) { return q.x == 0; }, &c);
        VF_CHECK(t, c.count() == 15);
    }

    t.begin("model: transform_volume exact turns and mirrors, resampled scale and angle");
    {
        voxel::Volume v;
        fill_box(v, {{0, 0, 0}, {5, 2, 1}}, EditMode::Add, 1); // 6 x 3 x 2, uneven on purpose
        v.set({0, 3, 0}, 2);
        const u64 h = v.hash();
        std::string err;
        voxel::Volume a, b;
        VolumeTransform turn;
        turn.degrees = 90;
        VF_CHECK(t, is_exact(turn));
        a = v;
        for (i32 i = 0; i < 4; ++i) {
            VF_CHECK(t, transform_volume(a, turn, 1000, &b, &err));
            a = b;
        }
        VF_CHECK(t, a.hash() == h); // four quarter turns: back exactly
        VF_CHECK(t, transform_volume(v, turn, 1000, &a, &err));
        VF_CHECK(t, a.count() == v.count());
        const IBox ab = a.bounds(); // 6 along X became 6 along Z
        VF_CHECK(t, ab.max.z - ab.min.z == 5 && ab.max.x - ab.min.x == 1 && ab.max.y - ab.min.y == 3);
        VolumeTransform back;
        back.degrees = -90;
        VF_CHECK(t, transform_volume(a, back, 1000, &b, &err) && b.hash() == h);
        VolumeTransform mirror;
        mirror.mirror_axis = 1;
        VF_CHECK(t, transform_volume(v, mirror, 1000, &a, &err) && a.get({0, 0, 0}) == 2 &&
                        transform_volume(a, mirror, 1000, &b, &err) && b.hash() == h);

        VolumeTransform up;
        up.scale[0] = up.scale[1] = up.scale[2] = 2;
        VF_CHECK(t, !is_exact(up));
        VF_CHECK(t, transform_volume(v, up, 1000, &a, &err) && a.count() == v.count() * 8);
        VolumeTransform down;
        down.scale[0] = down.scale[1] = down.scale[2] = 0.5f;
        VF_CHECK(t, transform_volume(a, down, 1000, &b, &err) && b.hash() == h); // nearest: exact round trip

        VolumeTransform tilt;
        tilt.axis = 2;
        tilt.degrees = 45;
        VF_CHECK(t, transform_volume(v, tilt, 1000, &a, &err) && a.count() > 0);
        VF_CHECK(t, !transform_volume(v, up, 0, &a, &err) && a.count() == 0); // brick limit
        up.scale[0] = 0;
        VF_CHECK(t, !transform_volume(v, up, 1000, &a, &err));
    }

    t.begin("model: transform_selected rotate, mirror, move, copy");
    {
        Model m = Model::make_default("r");
        Part& p = m.parts[0];
        // An L in the XZ plane: (0,0,0) (1,0,0) (2,0,0) (0,0,1).
        const IVec3 l[] = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {0, 0, 1}};
        for (const IVec3 q : l) {
            p.volume.set(q, 4);
        }
        const u64 h0 = p.volume.hash();
        Selection sel;
        voxel::Volume c;
        candidates_all(p, &c);
        combine(&sel, p.id, c, SelectMode::Replace);
        u64 changed = 0;
        std::string err;
        SelTransform rot;
        rot.rotate_axis = 1;
        rot.turns = 1;
        VF_CHECK(t, transform_selected(p, &sel, rot, &changed, &err));
        // +90° around Y maps (x, z) -> (z, -x): the 3x2 box becomes 2x3, centred.
        VF_CHECK(t, p.volume.bounds() == (IBox{{0, 0, 0}, {1, 0, 2}}) && p.volume.count() == 4 &&
                        sel.count() == 4);
        VF_CHECK(t, p.volume.get({0, 0, 2}) == 4 && p.volume.get({1, 0, 2}) == 4 &&
                        p.volume.get({0, 0, 0}) == 4);
        for (i32 k = 0; k < 3; ++k) {
            transform_selected(p, &sel, rot, &changed, &err);
        }
        VF_CHECK(t, p.volume.hash() == h0);
        SelTransform mir;
        mir.mirror_axis = 0;
        transform_selected(p, &sel, mir, &changed, &err);
        VF_CHECK(t, p.volume.get({2, 0, 1}) == 4 && p.volume.get({0, 0, 1}) == 0 && changed == 2);
        transform_selected(p, &sel, mir, &changed, &err);
        VF_CHECK(t, p.volume.hash() == h0);
        SelTransform mv;
        mv.move = {0, 5, 0};
        mv.copy = true;
        transform_selected(p, &sel, mv, &changed, &err);
        VF_CHECK(t, p.volume.count() == 8 && changed == 4 && selected(sel).front().y == 5);
        SelTransform far;
        far.move = {kModelCoordLimit, 0, 0};
        VF_CHECK(t, !transform_selected(p, &sel, far, &changed, &err) && p.volume.count() == 8);
    }

    t.begin("model: copy/paste maps colours between palettes");
    {
        Model a = Model::make_default("a");
        Model b = Model::make_default("b");
        b.palette.resize(1); // empty palette
        Part& pa = a.parts[0];
        pa.volume.set({1, 1, 1}, static_cast<u16>(a.find_color("red")));
        pa.volume.set({2, 1, 1}, static_cast<u16>(a.find_color("blue")));
        Selection sel;
        voxel::Volume c;
        candidates_all(pa, &c);
        combine(&sel, pa.id, c, SelectMode::Replace);
        Clipboard clip;
        copy_selected(a, pa, sel, &clip);
        VF_CHECK(t, clip.pos.size() == 2 && clip.colors.size() == 2 && clip.origin == (IVec3{1, 1, 1}));
        Selection sb;
        u64 changed = 0;
        std::string err;
        VF_CHECK(t, paste(b, b.parts[0], clip, {10, 0, 0}, &sb, &changed, &err));
        VF_CHECK(t, changed == 2 && b.palette.size() == 3 && sb.count() == 2);
        const u16 v = b.parts[0].volume.get({10, 0, 0});
        VF_CHECK(t, v != 0 && b.palette[v].r == a.palette[a.find_color("red")].r);
    }
}

} // namespace

void run_model_tests(test::Runner& t) {
    history_tests(t);
    selection_tests(t);
}

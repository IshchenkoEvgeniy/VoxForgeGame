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

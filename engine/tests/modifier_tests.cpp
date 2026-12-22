// Native tests of modifier stacks (model/modifiers, model/evaluate): the fast algorithms against
// naive references, thread independence, undo, files, booleans between parts, background results.
#include "jobs/pool.h"
#include "model/evaluate.h"
#include "model/file.h"
#include "model/history.h"
#include "model/ops.h"
#include "model/session.h"
#include "test.h"

#include <cstdlib>
#include <functional>
#include <map>
#include <thread>

using namespace vf;
using namespace vf::model;

namespace {

Modifier mod(ModifierType t, std::initializer_list<ParamValue> values) {
    Modifier m = make_modifier(t);
    m.id = 1;
    usize i = 0;
    for (const ParamValue& v : values) {
        m.values[i++] = v;
    }
    return m;
}

voxel::Volume applied(const voxel::Volume& in, const Modifier& m, jobs::Pool* pool = nullptr) {
    voxel::Volume out;
    std::string error;
    if (!apply_modifier(in, m, nullptr, {}, pool, &out, &error)) {
        std::fprintf(stderr, "  note: %s: %s\n", modifier_info(m.type).name, error.c_str());
    }
    return out;
}

// Blobs, thin walls, holes and single voxels across brick borders, also at negative coordinates.
voxel::Volume rough_shape() {
    voxel::Volume v;
    fill_box(v, {{-12, -9, -7}, {40, 14, 20}}, EditMode::Add, 3);
    fill_box(v, {{-2, 3, 2}, {9, 11, 12}}, EditMode::Remove, 0);
    fill_box(v, {{30, 14, 5}, {33, 36, 7}}, EditMode::Add, 5);
    u32 rng = 7;
    v.apply_box({{-16, -14, -12}, {44, 38, 26}}, false, [&](IVec3, u16 old) {
        rng = rng * 1664525u + 1013904223u;
        const u32 r = rng >> 24;
        return r < 4 ? static_cast<u16>(1 + r) : r < 8 ? u16{0} : old;
    });
    return v;
}

// Compares `got` with fn(p) on a box that holds both.
bool matches(const voxel::Volume& got, IBox box, const std::function<u16(IVec3)>& fn) {
    u64 seen = 0;
    for (i32 y = box.min.y; y <= box.max.y; ++y) {
        for (i32 z = box.min.z; z <= box.max.z; ++z) {
            for (i32 x = box.min.x; x <= box.max.x; ++x) {
                const u16 want = fn({x, y, z}), have = got.get({x, y, z});
                seen += have != 0;
                if (want != have) {
                    std::fprintf(stderr, "  note: at %d %d %d: want %u, got %u\n", x, y, z, want, have);
                    return false;
                }
            }
        }
    }
    return seen == got.count(); // nothing outside the box
}

IBox grown(IBox b, i32 r) {
    return {b.min - IVec3{r, r, r}, b.max + IVec3{r, r, r}};
}

void copy_tests(test::Runner& t) {
    const voxel::Volume in = rough_shape();
    const IBox b = in.bounds();

    t.begin("modifiers: mirror across faces and voxel centres, both and one side");
    for (const f64 at : {0.0, 0.5, 7.0, -20.5}) {
        const i32 sum = static_cast<i32>(at * 2) - 1;
        const IBox box = grown(b, 90);
        VF_CHECK(t,
                 matches(applied(in, mod(ModifierType::Mirror, {{{0}}, {{at}}, {{0}}})), box, [&](IVec3 p) {
                     const u16 own = in.get(p);
                     return own != 0 ? own : in.get({sum - p.x, p.y, p.z});
                 }));
        VF_CHECK(t,
                 matches(applied(in, mod(ModifierType::Mirror, {{{2}}, {{at}}, {{1}}})), box, [&](IVec3 p) {
                     const i32 q = sum - p.z;
                     return p.z > q ? in.get(p) : p.z < q ? in.get({p.x, p.y, q}) : in.get(p);
                 }));
    }

    t.begin("modifiers: array and radial copies, the first copy wins");
    VF_CHECK(t, matches(applied(in, mod(ModifierType::Array, {{{4}}, {{11, -3, 40}}})), grown(b, 130),
                        [&](IVec3 p) {
                            for (i32 i = 0; i < 4; ++i) {
                                if (const u16 v = in.get({p.x - 11 * i, p.y + 3 * i, p.z - 40 * i}); v != 0) {
                                    return v;
                                }
                            }
                            return u16{0};
                        }));
    // Quarter turns around the corner of voxel 0: (x, z) -> (z, -1 - x) keeps every voxel.
    VF_CHECK(t, matches(applied(in, mod(ModifierType::Radial, {{{4}}, {{1}}, {{0, 0, 0}}, {{360}}})),
                        grown(b, 40), [&](IVec3 p) {
                            for (i32 i = 0; i < 4; ++i) {
                                if (const u16 v = in.get(p); v != 0) {
                                    return v;
                                }
                                p = {-1 - p.z, p.y, p.x}; // the inverse of a right-hand turn around Y
                            }
                            return u16{0};
                        }));
    voxel::Volume rod;
    fill_box(rod, {{10, 0, -1}, {20, 0, 1}}, EditMode::Add, 2);
    const voxel::Volume six = applied(rod, mod(ModifierType::Radial, {{{6}}, {{1}}, {{0, 0, 0.5}}, {{360}}}));
    VF_CHECK(t, six.count() > 5 * rod.count() && six.count() < 7 * rod.count() && six.get({-15, 0, 0}) == 2);

    t.begin("modifiers: recolour one colour or all");
    VF_CHECK(t, matches(applied(in, mod(ModifierType::Recolor, {{{3}}, {{9}}})), b,
                        [&](IVec3 p) { return in.get(p) == 3 ? u16{9} : in.get(p); }));
    VF_CHECK(t, matches(applied(in, mod(ModifierType::Recolor, {{{0}}, {{9}}})), b,
                        [&](IVec3 p) { return in.get(p) != 0 ? u16{9} : u16{0}; }));
}

void neighbourhood_tests(test::Runner& t) {
    const voxel::Volume in = rough_shape();
    const IBox b = in.bounds();

    t.begin("modifiers: hollow equals the naive erosion, with and without an open side");
    for (const i32 open : {0, 1, 4, 5}) {
        IVec3 lo{-2, -2, -2}, hi{2, 2, 2};
        if (open == 1) {
            hi.x = 0;
        } else if (open == 4) {
            lo.y = 0;
        } else if (open == 5) {
            hi.z = 0;
        }
        const voxel::Volume out = applied(in, mod(ModifierType::Hollow, {{{2}}, {{static_cast<f64>(open)}}}));
        VF_CHECK(t, out.count() < in.count() && matches(out, b, [&](IVec3 p) {
                        bool inside = true;
                        for (i32 y = lo.y; y <= hi.y && inside; ++y) {
                            for (i32 z = lo.z; z <= hi.z && inside; ++z) {
                                for (i32 x = lo.x; x <= hi.x && inside; ++x) {
                                    inside = in.get(p + IVec3{x, y, z}) != 0;
                                }
                            }
                        }
                        return inside ? u16{0} : in.get(p);
                    }));
    }

    t.begin("modifiers: thicken and shrink equal the naive distance test");
    for (i32 shape = 0; shape < 3; ++shape) {
        const auto within = [&](IVec3 p, i32 r, bool solid) {
            for (i32 y = -r; y <= r; ++y) {
                for (i32 z = -r; z <= r; ++z) {
                    for (i32 x = -r; x <= r; ++x) {
                        const bool near = shape == 0   ? x * x + y * y + z * z <= r * r + r
                                          : shape == 1 ? true
                                                       : std::abs(x) + std::abs(y) + std::abs(z) <= r;
                        if (near && (in.get(p + IVec3{x, y, z}) != 0) == solid) {
                            return true;
                        }
                    }
                }
            }
            return false;
        };
        const f64 s = shape;
        VF_CHECK(t, matches(applied(in, mod(ModifierType::Thicken, {{{3}}, {{s}}, {{8}}})), grown(b, 4),
                            [&](IVec3 p) {
                                const u16 v = in.get(p);
                                return v != 0 ? v : within(p, 3, true) ? u16{8} : u16{0};
                            }));
        VF_CHECK(t, matches(applied(in, mod(ModifierType::Thicken, {{{-1}}, {{s}}})), b, [&](IVec3 p) {
                     const u16 v = in.get(p);
                     return v != 0 && within(p, 1, false) ? u16{0} : v;
                 }));
    }
    {
        voxel::Volume two; // new voxels take the nearest colour
        two.set({0, 0, 0}, 4);
        two.set({7, 0, 0}, 6);
        const voxel::Volume out = applied(two, mod(ModifierType::Thicken, {{{3}}, {{1}}}));
        VF_CHECK(t, out.get({3, 0, 0}) == 4 && out.get({4, 0, 0}) == 6 && out.count() == 2 * 343);
    }

    t.begin("modifiers: smooth is the majority of the neighbours");
    VF_CHECK(t, matches(applied(in, mod(ModifierType::Smooth, {{{1}}, {{1}}})), grown(b, 2), [&](IVec3 p) {
                 std::map<u16, u32> colors;
                 u32 solid = 0;
                 for (i32 y = -1; y <= 1; ++y) {
                     for (i32 z = -1; z <= 1; ++z) {
                         for (i32 x = -1; x <= 1; ++x) {
                             if (const u16 v = in.get(p + IVec3{x, y, z}); v != 0) {
                                 ++solid;
                                 ++colors[v];
                             }
                         }
                     }
                 }
                 if (solid <= 13) {
                     return u16{0};
                 }
                 if (in.get(p) != 0) {
                     return in.get(p);
                 }
                 u16 best = 0;
                 for (const auto& [c, n] : colors) {
                     best = best == 0 || n > colors[best] ? c : best;
                 }
                 return best;
             }));

    t.begin("modifiers: noise moves the surface at most by its amount and in the asked direction");
    voxel::Volume slab;
    fill_box(slab, {{0, 0, 0}, {95, 15, 95}}, EditMode::Add, 2);
    const auto noise = [&](f64 seed, f64 dir) {
        return applied(slab, mod(ModifierType::Noise, {{{4}}, {{16}}, {{seed}}, {{dir}}}));
    };
    const voxel::Volume both = noise(1, 0), out = noise(1, 1), inside = noise(1, 2);
    const IBox bb = both.bounds();
    VF_CHECK(t, bb.max.y == 19 && bb.min.y == -4 && both.hash() != noise(2, 0).hash() &&
                    both.hash() == noise(1, 0).hash());
    VF_CHECK(t, out.count() > slab.count() && inside.count() < slab.count());
    u64 lost = 0, gained = 0;
    slab.visit_box(slab.bounds(), [&](IVec3 p, u16 v) { lost += v != 0 && out.get(p) == 0; });
    inside.visit_box(inside.bounds(), [&](IVec3 p, u16 v) { gained += v != 0 && slab.get(p) == 0; });
    VF_CHECK(t, lost == 0 && gained == 0);
}

void deform_tests(test::Runner& t) {
    voxel::Volume bar; // 6 x 40 x 6
    fill_box(bar, {{-3, 0, -3}, {2, 39, 2}}, EditMode::Add, 3);

    t.begin("modifiers: twist keeps the ends, bend keeps the low end, taper makes a cone");
    const voxel::Volume tw = applied(bar, mod(ModifierType::Twist, {{{1}}, {{90}}}));
    bool ends = true;
    for (i32 x = -5; x <= 4; ++x) {
        for (i32 z = -5; z <= 4; ++z) { // a square turned by 90 degrees is the same square
            ends =
                ends && tw.get({x, 0, z}) == bar.get({x, 0, z}) && tw.get({x, 39, z}) == bar.get({x, 39, z});
        }
    }
    VF_CHECK(t, ends && tw.get({-4, 20, 0}) != 0 && tw.get({-3, 20, -3}) == 0);
    VF_CHECK(t, applied(bar, mod(ModifierType::Twist, {{{1}}, {{0}}})).hash() == bar.hash());

    const voxel::Volume bent = applied(bar, mod(ModifierType::Bend, {{{1}}, {{0}}, {{90}}}));
    const IBox bb = bent.bounds();
    const f64 keep = static_cast<f64>(bent.count()) / static_cast<f64>(bar.count());
    VF_CHECK(t, bent.get({0, 0, 0}) == 3 && bent.get({-3, 0, 2}) == 3);
    // The middle line is a quarter of a circle of radius 40 / (pi / 2) = 25.5.
    VF_CHECK(t, bb.max.x >= 24 && bb.max.x <= 26 && bb.max.y >= 27 && bb.max.y <= 29 && keep > 0.95 &&
                    keep < 1.05);
    const IBox other = applied(bar, mod(ModifierType::Bend, {{{1}}, {{1}}, {{90}}})).bounds();
    VF_CHECK(t, other.min.x == -1 - bb.max.x && other.max.y == bb.max.y);
    VF_CHECK(t, applied(bar, mod(ModifierType::Bend, {{{1}}, {{0}}, {{0}}})).hash() == bar.hash());

    const voxel::Volume cone = applied(bar, mod(ModifierType::Taper, {{{1}}, {{0}}}));
    VF_CHECK(t, cone.get({-3, 0, -3}) == 3 && cone.get({-3, 20, -3}) == 0 && cone.get({0, 20, 0}) == 3 &&
                    cone.bounds().max.y < 39);
    const IBox wide = applied(bar, mod(ModifierType::Taper, {{{1}}, {{2}}})).bounds();
    VF_CHECK(t, wide.min.x == -6 && wide.max.x == 5);

    t.begin("modifiers: results that are too large are refused with a reason");
    const Modifier bad[] = {mod(ModifierType::Array, {{{256}}, {{60000, 0, 0}}}),
                            mod(ModifierType::Bend, {{{1}}, {{2}}, {{90}}}),
                            mod(ModifierType::Mirror, {{{0}}, {{65536}}})};
    for (usize i = 0; i < 3; ++i) {
        voxel::Volume out;
        std::string error;
        const bool ok = apply_modifier(bar, bad[i], nullptr, {}, nullptr, &out, &error);
        VF_CHECK(t, i == 2 ? ok : !ok && !error.empty()); // a far mirror is only far, not large
    }
}

void thread_tests(test::Runner& t) {
    t.begin("modifiers: the result does not depend on threads");
    jobs::Pool pool;
    pool.start(4);
    const voxel::Volume in = rough_shape();
    for (u8 k = 0; k < static_cast<u8>(ModifierType::Count); ++k) {
        const ModifierType type = static_cast<ModifierType>(k);
        if (type == ModifierType::Boolean) {
            continue;
        }
        const voxel::Volume a = applied(in, make_modifier(type)), b = applied(in, make_modifier(type), &pool);
        VF_CHECK(t, a.count() > 0 && a.hash() == b.hash());
    }
    pool.stop();
}

Part& add_part(Model& m, const char* name, IVec3 offset) {
    Part p;
    p.id = m.next_part_id++;
    p.name = name;
    p.offset = offset;
    m.parts.push_back(std::move(p));
    return m.parts.back();
}

Modifier& push(Part& p, ModifierType type) {
    Modifier m = make_modifier(type);
    m.id = p.next_modifier_id++;
    p.modifiers.push_back(m);
    return p.modifiers.back();
}

void stack_tests(test::Runner& t) {
    t.begin("modifiers: a boolean follows the other part's voxels, modifiers and place");
    Model m = Model::make_default("b");
    add_part(m, "tool", {5, 0, 0});
    Part &body = m.parts[0], &tool = m.parts[1];
    fill_box(body.volume, {{0, 0, 0}, {9, 9, 9}}, EditMode::Add, 3);
    fill_box(tool.volume, {{0, 0, 0}, {1, 9, 9}}, EditMode::Add, 5);
    Modifier& cut = push(body, ModifierType::Boolean); // difference
    set_modifier_operand(cut, tool.id);
    const u64 source = body.volume.hash();
    evaluate(m, nullptr);
    VF_CHECK(t, body.shown().count() == 800 && body.shown().get({5, 0, 0}) == 0 &&
                    body.shown().get({7, 0, 0}) == 3);
    VF_CHECK(t, body.volume.hash() == source && m.voxel_count() == 800 + 200);
    tool.offset = {8, 0, 0};
    evaluate(m, nullptr);
    VF_CHECK(t, body.shown().get({5, 0, 0}) == 3 && body.shown().get({8, 0, 0}) == 0);
    push(tool, ModifierType::Array).values[1] = {{-4, 0, 0}};
    evaluate(m, nullptr);
    VF_CHECK(t, body.shown().count() == 400); // three copies of the tool
    const u64 key = body.result.key;
    evaluate(m, nullptr);
    VF_CHECK(t, body.result.key == key);
    cut.values[1].v[0] = 0; // union
    evaluate(m, nullptr);
    VF_CHECK(t, body.shown().count() == 1000 && body.shown().get({0, 0, 0}) == 3);
    cut.values[1].v[0] = 2; // intersection
    evaluate(m, nullptr);
    VF_CHECK(t, body.shown().count() == 600);

    t.begin("modifiers: cycles are refused, removed operands are reported");
    VF_CHECK(t, !operand_allowed(m, tool.id, body.id) && !operand_allowed(m, body.id, body.id) &&
                    operand_allowed(m, body.id, tool.id));
    replace_operand(m, tool.id, 0);
    evaluate(m, nullptr);
    VF_CHECK(t, modifier_error(body, cut.id) && body.shown().hash() == source);
    cut.enabled = false;
    evaluate(m, nullptr);
    VF_CHECK(t, &body.shown() == &body.volume && body.result.key == 0);

    t.begin("modifiers: undo and redo bring back stacks and their results");
    Session s;
    Document& d = s.create(Model::make_default("u"));
    fill_box(d.model.parts[0].volume, {{0, 0, 0}, {5, 5, 5}}, EditMode::Add, 3);
    const u64 h0 = d.model.hash();
    d.history.begin(d, "add", "test");
    push(d.model.parts[0], ModifierType::Array);
    d.history.end(d);
    const u64 h1 = d.model.hash();
    d.history.begin(d, "fill", "test");
    d.history.track(d.model.parts[0]);
    fill_box(d.model.parts[0].volume, {{0, 0, 0}, {5, 0, 5}}, EditMode::Remove, 0);
    d.history.end(d);
    evaluate(d.model, nullptr);
    VF_CHECK(t, h0 != h1 && d.model.voxel_count() == 3 * 180);
    VF_CHECK(t, d.history.undo(d) && d.model.hash() == h1);
    evaluate(d.model, nullptr);
    VF_CHECK(t, d.model.voxel_count() == 3 * 216);
    VF_CHECK(t, d.history.undo(d) && d.model.hash() == h0 && d.model.voxel_count() == 216);
    VF_CHECK(t, d.history.redo(d) && d.model.hash() == h1);
}

void file_tests(test::Runner& t) {
    t.begin("modifiers: every type survives a file, version 1 files still open");
    Model m = Model::make_default("f");
    add_part(m, "tool", {1, 2, 3});
    fill_box(m.parts[0].volume, {{0, 0, 0}, {9, 9, 9}}, EditMode::Add, 3);
    for (u8 k = 0; k < static_cast<u8>(ModifierType::Count); ++k) {
        push(m.parts[0], static_cast<ModifierType>(k)).enabled = k % 3 != 0;
    }
    m.parts[0].modifiers[2].values[2] = {{0.5, -7.25, 1e-3}};
    m.parts[0].modifiers.erase(m.parts[0].modifiers.begin() + 4);
    set_modifier_operand(m.parts[0].modifiers[3], 2);
    const std::string text = model_to_toml(m, 1, "f.vfmodel.bin"), bin = model_to_bin(m);
    const auto open = [&](const std::string& toml, Model* out, std::string* error) {
        u32 active = 0;
        return model_from_files(toml, "f.vfmodel.toml", bin, out, &active, error);
    };
    Model back;
    std::string error;
    const bool ok = open(text, &back, &error);
    if (!ok) {
        std::fprintf(stderr, "  note: %s\n", error.c_str());
    }
    VF_CHECK(t, ok && back.hash() == m.hash() && back.parts[0].modifiers == m.parts[0].modifiers &&
                    model_to_toml(back, 1, "f.vfmodel.bin") == text);

    Model plain = Model::make_default("old");
    fill_box(plain.parts[0].volume, {{0, 0, 0}, {9, 9, 9}}, EditMode::Add, 3);
    std::string old_text = model_to_toml(plain, 1, "f.vfmodel.bin"), old_bin = model_to_bin(plain);
    old_text.replace(old_text.find("version = 2"), 11, "version = 1");
    old_bin[4] = 1;
    u32 active = 0;
    VF_CHECK(t, model_from_files(old_text, "f.vfmodel.toml", old_bin, &back, &active, &error) &&
                    back.hash() == plain.hash());

    t.begin("modifiers: damaged stacks give errors with a reason");
    const std::pair<const char*, const char*> cases[][2] = {
        {{"type = \"array\"", "type = \"arrray\""}, {"unknown modifier type", ""}},
        {{"count = 3", "count = 0"}, {"'count' must be", ""}},
        {{"count = 3", "cuont = 3"}, {"has no parameter 'cuont'", ""}},
        {{"axis = \"x\"", "axis = \"w\""}, {"'axis' has a wrong type", ""}},
        {{"part = 2", "part = 9"}, {"does not exist or depends on", ""}},
        {{"part = 2", "part = 1"}, {"does not exist or depends on", ""}},
        {{"to = 1", "to = 60000"}, {"not in the palette", ""}},
        {{"id = 3\ntype", "id = 2\ntype"}, {"used twice", ""}},
    };
    for (const auto& c : cases) {
        std::string bad = text;
        const usize at = bad.find(c[0].first);
        VF_CHECK(t, at != std::string::npos);
        if (at == std::string::npos) {
            continue;
        }
        bad.replace(at, std::string_view(c[0].first).size(), c[0].second);
        const bool opened = open(bad, &back, &error);
        VF_CHECK(t, !opened && error.find(c[1].first) != std::string::npos);
        if (opened || error.find(c[1].first) == std::string::npos) {
            std::fprintf(stderr, "  note: %s -> %s\n", c[0].second, error.c_str());
        }
    }
}

void background_tests(test::Runner& t) {
    t.begin("modifiers: background results equal direct ones and only changed bricks are touched");
    jobs::Pool pool;
    pool.start(4);
    Model m = Model::make_default("bg");
    add_part(m, "tool", {70, 0, 0});
    fill_box(m.parts[0].volume, {{0, 0, 0}, {99, 39, 39}}, EditMode::Add, 3);
    fill_box(m.parts[1].volume, {{0, 0, 0}, {9, 9, 9}}, EditMode::Add, 5);
    push(m.parts[0], ModifierType::Hollow);
    set_modifier_operand(push(m.parts[0], ModifierType::Boolean), 2);
    push(m.parts[1], ModifierType::Smooth);
    BackgroundEvaluator bg;
    const auto settle = [&] {
        for (u32 i = 0; i < 20000; ++i) {
            bg.update(&m, 1, pool);
            if (!bg.busy()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        return false;
    };
    VF_CHECK(t, settle());
    const u64 shown = m.parts[0].shown().hash(), key = m.parts[0].result.key;
    m.parts[0].result = PartResult{};
    evaluate(m, &pool);
    VF_CHECK(t, m.parts[0].shown().hash() == shown && m.parts[0].result.key == key);
    m.parts[0].result.volume.track_changes(true);
    std::vector<u64> changed;
    m.parts[0].result.volume.take_changes(&changed);
    m.parts[0].volume.set({2, 40, 2}, 7);
    VF_CHECK(t, settle() && m.parts[0].shown().get({2, 40, 2}) == 7);
    m.parts[0].result.volume.take_changes(&changed);
    VF_CHECK(t, changed.size() == 1); // the brick of the new voxel, not the whole part
    m.parts[0].volume.set({3, 40, 2}, 7);
    bg.update(&m, 1, pool); // the document goes away while a job may run
    bg.update(nullptr, 0, pool);
    pool.stop();
}

} // namespace

void run_modifier_tests(test::Runner& t) {
    copy_tests(t);
    neighbourhood_tests(t);
    deform_tests(t);
    thread_tests(t);
    stack_tests(t);
    file_tests(t);
    background_tests(t);
}

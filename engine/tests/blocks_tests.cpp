// Block families, neighbour rules and the stand (phase 3 E6a, ADR-051).
#include "app/engine.h"
#include "app/stand.h"
#include "blocks/bench.h"
#include "command/commands.h"
#include "editor/editor.h"
#include "model/file.h"
#include "platform/platform.h"
#include "test.h"
#include "world/voxel_content.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <memory>

using namespace vf;
using namespace vf::blocks;

// The stand by hand: what the mouse and the keys do in the window.
namespace vf::editor {
struct StandTestAccess {
    test::Runner& t;
    VfEngine& e;
    Editor ed;

    // A click on the middle of the top (or of the floor) of a block, as seen by the camera.
    void click(IVec3 block, bool floor, bool ctrl = false) {
        const IVec3 o = stand_origin(e);
        const auto mid = [](i32 a, i32 b) {
            return static_cast<f32>(a + b * blocks::kCell + blocks::kCell / 2);
        };
        const render::Vec3 p{mid(o.x, block.x), static_cast<f32>((block.y + (floor ? 0 : 1)) * blocks::kCell),
                             mid(o.z, block.z)};
        platform::WindowEvents ev;
        const ViewProjector proj = viewport_projector(e, e.view.rect_w, e.view.rect_h);
        VF_CHECK(t, proj.project(p, &ev.mouse_x, &ev.mouse_y));
        ev.left = ev.left_pressed = true;
        ev.ctrl = ctrl;
        ed.stand_input(e, ev, true);
    }
    // A model of 3 x 5 x 2 voxels with a bone: exact at rest and turned, posed by a clip.
    template <class F> void models(F&& name) {
        const std::string dir = "target/vf-test-logs/blocks", path = dir + "/doll.vfmodel.toml";
        std::string error;
        model::Model m = model::Model::make_default("doll");
        m.parts[0].volume.fill_box({{-1, 0, 0}, {1, 4, 1}}, 2);
        m.parts[0].volume.set({1, 4, 1}, 3); // its left hand, in front
        m.parts[0].bone = 1;
        m.rig.bones.push_back({1, "root", 0, {0, 0, 0}, {0, 8, 0}});
        m.rig.next_bone_id = 2;
        model::Clip c;
        c.id = m.rig.next_clip_id++;
        c.name = "jump";
        c.length = 10;
        c.set_key(1, model::Channel::Location, {0, {0, 0, 0}, model::Interp::Linear, {}, {}});
        c.set_key(1, model::Channel::Location, {10, {0, 10, 0}, model::Interp::Linear, {}, {}});
        m.rig.clips.push_back(c);
        usize a = 0, b = 0;
        VF_CHECK(t, platform::dir_create_all(dir) && model::save_model(m, 1, path, &a, &b, &error));

        const std::string file = platform::path_absolute(path);
        PosedModel posed;
        VF_CHECK(t, pose_model(e, {file, {}, blocks::South, "", 0}, &posed, &error));
        VF_CHECK(t, posed.volume.count() == 30 && posed.volume.get({1, 4, 1}) == 3);
        VF_CHECK(t, pose_model(e, {file, {}, blocks::East, "", 0}, &posed, &error)); // its front goes to +X
        VF_CHECK(t, posed.volume.count() == 30 && posed.volume.get({1, 4, -2}) == 3);
        VF_CHECK(t, pose_model(e, {file, {}, blocks::North, "", 0}, &posed, &error));
        VF_CHECK(t, posed.volume.count() == 30 && posed.volume.get({-2, 4, -2}) == 3);
        VF_CHECK(t, pose_model(e, {file, {}, blocks::South, "jump", 5}, &posed, &error));
        VF_CHECK(t, posed.volume.count() == 30 && posed.volume.get({1, 9, 1}) == 3);
        VF_CHECK(t, !pose_model(e, {file, {}, blocks::South, "jump", 11}, &posed, &error) &&
                        error.find("jump (0..10)") != std::string::npos);

        blocks::Bench& s = e.blocks.bench;
        const u64 before = s.hash();
        const usize voxels = e.models.active()->model.voxel_count();
        ed.m_stand_model = file;
        ed.m_stand_tool = 0;
        click({16, 0, 13}, true); // seen from the south: it faces the camera
        ed.m_stand_model.clear();
        VF_CHECK(t, s.models().size() == 1 && s.models()[0].facing == blocks::South);
        VF_CHECK(t, s.hash() != before && name({16, 0, 13}).empty());
        const model::Model& shown = e.models.active()->model;
        VF_CHECK(t, shown.voxel_count() == voxels + 30 && shown.parts.size() == 2 &&
                        shown.parts[1].name == "doll");
        const u16 hand = shown.parts[1].volume.get({1, 4, 1});
        VF_CHECK(t, hand < shown.palette.size() && shown.palette[hand].r == m.palette[3].r &&
                        shown.palette[hand].g == m.palette[3].g);
        blocks::Bench back(&e.blocks.library);
        VF_CHECK(t, back.from_toml(s.to_toml(), "x.vfbench.toml", &error));
        back.resolve_models([](const std::string& p) { return platform::path_absolute(p); });
        VF_CHECK(t, back.models() == s.models() && back.hash() == s.hash());
        VF_CHECK(t, ed.run(e, "bench.show", R"({"mannequin":true})") && shown.parts.size() == 3);
        ed.undo(e, false);
        VF_CHECK(t, s.models().empty() && s.hash() == before && shown.parts.size() == 2); // the figure
        VF_CHECK(t, ed.run(e, "bench.show", R"({"mannequin":false})") && shown.voxel_count() == voxels);
        ed.undo(e, true);
        VF_CHECK(t, ed.run(e, "bench.model.remove", R"({"index":0})") && s.hash() == before);
    }
    void run() {
        VF_CHECK(t, ed.run(e, "family.new", R"({"name":"oak","shapes":["block","fence","stairs","gate"]})"));
        VF_CHECK(t, ed.run(e, "bench.new", "{}") && stand_active(e));
        e.view.rect_w = 1000;
        e.view.rect_h = 800;
        e.view.camera.yaw = 0; // from the south, looking north
        e.view.camera.pitch = 0.9f;
        e.view.camera.distance = 500;
        blocks::Bench& s = e.blocks.bench;
        const auto name = [&](IVec3 p) { return s.name(s.id(p)); };

        ed.m_stand_block = "oak:oak_fence";
        click({10, 0, 12}, true);
        click({11, 0, 12}, true);
        VF_CHECK(t, name({10, 0, 12}) == "oak:oak_fence[east=true,north=false,south=false,west=false]");
        ed.m_stand_block = "oak:oak_block";
        click({14, 0, 12}, true);
        ed.m_stand_block = "oak:oak_stairs";
        click({14, 0, 12}, false); // on top of the block, rising away from the camera
        VF_CHECK(t, name({14, 1, 12}) == "oak:oak_stairs[facing=north,half=bottom,shape=straight]");
        ed.stand_action(e, Action::StandRotate);
        ed.stand_action(e, Action::StandRotate);
        ed.stand_action(e, Action::StandNextState);
        ed.stand_action(e, Action::StandNextState);
        VF_CHECK(t, ed.stand_block_name(e) == "oak:oak_stairs[facing=east,half=top]");
        click({8, 0, 12}, true);
        VF_CHECK(t, name({8, 0, 12}) == "oak:oak_stairs[facing=east,half=top,shape=straight]");
        ed.m_stand_state.clear();
        ed.m_stand_block = "oak:oak_block";
        click({8, 0, 12}, false, true); // Ctrl: picks it with its state
        VF_CHECK(t, ed.stand_block_name(e) == "oak:oak_stairs[facing=east,half=top]");
        ed.stand_action(e, Action::StandErase);
        click({8, 0, 12}, false);
        VF_CHECK(t, s.id({8, 0, 12}) == 0);
        ed.undo(e, false);
        VF_CHECK(t, s.id({8, 0, 12}) != 0);
        ed.undo(e, true);
        VF_CHECK(t, s.id({8, 0, 12}) == 0);

        ed.m_stand_state.clear();
        ed.m_stand_block = "oak:oak_gate";
        ed.stand_action(e, Action::StandPlace);
        click({5, 0, 12}, true);
        VF_CHECK(t, ed.run(e, "bench.interact", R"({"pos":[5,0,12]})"));
        VF_CHECK(t, name({5, 0, 12}) == "oak:oak_gate[facing=north,in_wall=false,open=true]");
        VF_CHECK(t, ed.unsaved_blocks(e).size() == 2); // the family and the stand
        models(name);
        // Closing the tab hides the stand, it does not lose it.
        VF_CHECK(t, ed.run(e, "model.close", "{}") && !stand_active(e));
        VF_CHECK(t, ed.run(e, "bench.show", "{}") && stand_active(e) && s.id({5, 0, 12}) != 0);
        VF_CHECK(t, e.models.active()->model.voxel_count() > 0 && !e.models.active()->dirty);
    }
};
} // namespace vf::editor

namespace {

Family planks(std::vector<std::string> shapes) {
    Family f;
    f.name = "oak";
    f.material.push_back({"main", "planks", "#b08650", "", ""});
    f.material.push_back({"accent", "solid", "#5a5c64", "", ""});
    for (std::string& s : shapes) {
        Member m;
        m.shape = std::move(s);
        f.members.push_back(std::move(m));
    }
    return f;
}

struct Stand {
    Library lib;
    Bench bench{&lib};
    std::string error;

    explicit Stand(vf::test::Runner& t, std::vector<std::string> shapes) {
        VF_CHECK(t, lib.init(&error));
        VF_CHECK(t, lib.put_family(planks(std::move(shapes)), false, &error));
    }
    bool put(IVec3 p, std::string_view name, bool raw = false) {
        const LoadedFamily* f = nullptr;
        Cell c;
        bench.begin();
        if (!lib.resolve(name, &f, &c, &error) || !bench.place(p, *f, c, &error)) {
            bench.rollback();
            return false;
        }
        bench.commit(raw);
        return true;
    }
    std::string value(IVec3 p, std::string_view prop) {
        const Cell c = bench.at(p);
        const i32 i = c.type ? find_property(c.type->props(), prop) : -1;
        return i < 0 ? "?" : c.type->value(c.state, i);
    }
};

void shapes_tests(vf::test::Runner& t) {
    t.begin("blocks: shapes");
    std::string error;
    std::vector<Shape> shapes;
    VF_CHECK(t, preset_shapes(&shapes, &error));
    VF_CHECK(t, shapes.size() == 17);
    VF_CHECK(t, std::is_sorted(shapes.begin(), shapes.end(),
                               [](const Shape& a, const Shape& b) { return a.name < b.name; }));

    // North turns to east, a flip mirrors vertically, axes put the drawing's Y along X and Z.
    Orientation o;
    o.quarters = 1;
    VF_CHECK(t, (o.apply({3, 5, 0}) == IVec3{15, 5, 3}));
    o = {};
    o.flip = true;
    VF_CHECK(t, (o.apply({3, 0, 4}) == IVec3{3, 15, 4}));
    o = {};
    o.axis = 0;
    VF_CHECK(t, o.apply({3, 9, 4}).x == 9);
    o.axis = 2;
    VF_CHECK(t, o.apply({3, 9, 4}).z == 9);

    // The numbering of states is the one of the voxel registry.
    const std::vector<Property> props{{"axis", {"x", "y", "z"}, 1}, {"lit", {"false", "true"}, 0}};
    VF_CHECK(t, state_count(props) == 6 && default_state(props) == 2);
    VF_CHECK(t, state_value(props, 5, 0) == 2 && state_value(props, 5, 1) == 1);
    VF_CHECK(t, with_value(props, 5, 0, 0) == 1 && with_value(props, 1, 0, 2) == 5);
    VF_CHECK(t, state_text(props, 3) == "axis=y,lit=true");

    // Errors name the file and the line.
    Shape s;
    const auto fails = [&](std::string_view text, std::string_view what) {
        const bool failed = !parse_shape(text, "x.vfshape.toml", &s, &error);
        VF_CHECK(t, failed && error.find(what) != std::string::npos);
    };
    const std::string head = "format = 1\nname = \"x\"\n";
    const std::string body = "[[element]]\nname = \"a\"\nfrom = [0, 0, 0]\nto = [16, 16, 16]\n";
    VF_CHECK(t, parse_shape(head + body, "x.vfshape.toml", &s, &error));
    fails(body, "missing 'format = 1'");
    fails(head, "needs 1..");
    fails(head + "colour = 1\n" + body, "x.vfshape.toml:3: unknown key 'colour'");
    fails(head + "[[element]]\nfrom = [0, 0, 0]\nto = [16, 17, 16]\n", "y 0..17 is outside 0..16");
    fails(head + "[params]\nw = 3\n[[element]]\nfrom = [0, 0, 0]\nto = [\"=w / 2\", 1, 1]\n", "whole voxels");
    fails(head + body + "when = { lit = true }\n", "unknown property 'lit'");
    fails(head + "rotate = \"facing\"\n" + body, "'rotate' names a property");
    fails(head + body + "[[rule]]\ntype = \"grow\"\n", "unknown rule 'grow'");
    fails(head + body + "[[rule]]\ntype = \"connect_sides\"\n", "needs the properties north");
}

void family_tests(vf::test::Runner& t) {
    t.begin("blocks: families");
    std::string error;
    std::vector<Shape> shapes;
    VF_CHECK(t, preset_shapes(&shapes, &error));
    std::vector<std::string> all;
    for (const Shape& s : shapes) {
        all.push_back(s.name);
    }
    Family f = planks(all);
    f.params = {{"post", 6}};
    BlockSet set;
    VF_CHECK(t, build_family(f, shapes, &set, &error));
    VF_CHECK(t, set.types.size() == 17 && set.warnings.empty());

    // The shape is cut out of the material: a voxel has the colour of the full block there.
    const std::vector<u16>& cube = set.find("oak_block")->states[0].voxels;
    const BlockType& stairs = *set.find("oak_stairs");
    VF_CHECK(t, stairs.count() == 40);
    bool cut = true;
    for (const StateGeometry& g : stairs.states) {
        for (usize i = 0; i < kCellVoxels; ++i) {
            cut = cut && (g.voxels[i] == 0 || g.voxels[i] == cube[i]);
        }
    }
    VF_CHECK(t, cut);
    // Straight stairs facing north: the lower half, and the upper half at the back.
    u32 state = 0;
    VF_CHECK(t, stairs.parse_state("facing=north,half=bottom,shape=straight", &state, &error));
    const StateGeometry& g = stairs.states[state];
    VF_CHECK(t, g.voxels[cell_index({0, 7, 15})] != 0 && g.voxels[cell_index({0, 8, 15})] == 0 &&
                    g.voxels[cell_index({15, 15, 7})] != 0 && g.voxels[cell_index({0, 8, 8})] == 0);
    VF_CHECK(t, g.full_faces == ((1u << North) | (1u << Down)));
    // Family parameters reach the shapes that have them; a member's own come after.
    const StateGeometry& post = set.find("oak_fence")->states[0];
    VF_CHECK(t, post.boxes.size() == 1 && (post.boxes[0].from == IVec3{5, 0, 5}));

    // A log lying along X shows its rings at the east side.
    const BlockType& column = *set.find("oak_column");
    u32 lying = 0, standing = 0;
    VF_CHECK(t,
             column.parse_state("axis=x", &lying, &error) && column.parse_state("axis=y", &standing, &error));
    VF_CHECK(t, column.states[lying].voxels[cell_index({15, 6, 3})] ==
                    column.states[standing].voxels[cell_index({9, 15, 3})]);

    // A door is two blocks of one drawing.
    const BlockType& door = *set.find("oak_door");
    u32 low = 0, high = 0;
    VF_CHECK(t,
             door.parse_state("half=lower", &low, &error) && door.parse_state("half=upper", &high, &error));
    VF_CHECK(t, door.states[low].voxels[cell_index({13, 14, 12})] != 0 &&
                    door.states[high].voxels[cell_index({13, 0, 12})] != 0 &&
                    door.states[high].voxels[cell_index({13, 1, 12})] == 0);
    VF_CHECK(t, !door.parse_state("half=middle", &low, &error) &&
                    error.find("half = [\"lower\"") != std::string::npos);

    // The baked boxes give the geometry of every state, and the types load as content.
    for (const auto& type : set.types) {
        const std::vector<BakedElement> elements = bake_elements(*type);
        bool same = true;
        for (u32 s = 0; s < type->count(); ++s) {
            std::vector<bool> solid(kCellVoxels, false);
            for (const BakedElement& e : elements) {
                const bool shown = std::all_of(e.when.begin(), e.when.end(), [&](const Condition& c) {
                    const std::string& v = type->value(s, find_property(type->props(), c.property));
                    return std::find(c.values.begin(), c.values.end(), v) != c.values.end();
                });
                for (i32 y = e.from.y; shown && y < e.to.y; ++y) {
                    for (i32 z = e.from.z; z < e.to.z; ++z) {
                        for (i32 x = e.from.x; x < e.to.x; ++x) {
                            solid[cell_index({x, y, z})] = true;
                        }
                    }
                }
            }
            for (usize i = 0; i < kCellVoxels; ++i) {
                same = same && solid[i] == (type->states[s].voxels[i] != 0);
            }
        }
        VF_CHECK(t, same);
    }
    VF_CHECK(t, bake_elements(*set.find("oak_fence")).size() == 9); // post and two rails to four sides
    const std::vector<BakedFile> files = bake_family(f, set);
    // The types, a model for every type that is no plain cube, a picture or two of every material.
    const auto count = [&](std::string_view dir) {
        return std::count_if(files.begin(), files.end(),
                             [&](const BakedFile& b) { return b.path.starts_with(dir); });
    };
    const auto cubes = std::count_if(set.types.begin(), set.types.end(), [](const auto& type) {
        return std::all_of(type->states.begin(), type->states.end(), [](const StateGeometry& g) {
            return g.full_faces == 0x3F && g.boxes.size() == 1;
        });
    });
    VF_CHECK(t, files[0].path == "voxels/oak.toml" && count("voxels/") == 1 && cubes >= 1);
    VF_CHECK(t, count("models/") == static_cast<i64>(set.types.size()) - cubes && count("textures/") >= 1);
    world::ContentPack pack;
    for (const BakedFile& b : files) {
        if (b.path.starts_with("textures/")) {
            pack.textures.push_back(b.path.substr(9, b.path.size() - 13));
        }
    }
    pack.manifest = {"pack.toml", "name = \"base\"\n"};
    pack.voxels.push_back({files[0].path, files[0].text});
    world::VoxelRegistry registry;
    std::vector<std::string> errors;
    VF_CHECK(t, world::load_voxel_types(std::span(&pack, 1), &registry, &errors));
    const world::VoxelType* loaded = registry.find_type("base:oak_stairs");
    VF_CHECK(t, loaded && loaded->state_count == 40 &&
                    static_cast<u32>(loaded->default_state - loaded->first_state) ==
                        default_state(stairs.props()) &&
                    registry.state_name(loaded->first_state + 7u) ==
                        "base:oak_stairs[" + state_text(stairs.props(), 7) + "]");
    VF_CHECK(t, (registry.find_type("base:oak_block")->flags & world::kVoxelOccludes) != 0 &&
                    (loaded->flags & world::kVoxelOccludes) == 0);

    // Files come back the same; members may drop values and replace rules.
    Member& slab =
        *std::find_if(f.members.begin(), f.members.end(), [](const Member& m) { return m.shape == "slab"; });
    slab.name = "half_oak";
    slab.params = {{"height", 4}};
    slab.values = {{"half", {"bottom", "top"}, 0}};
    slab.own_rules = slab.own_tags = true;
    slab.tags = {"low"};
    slab.rules.push_back({});
    slab.rules[0].kind = Rule::Kind::Orient;
    slab.rules[0].half = "hit";
    const std::string text = family_to_toml(f);
    Family back;
    VF_CHECK(t, parse_family(text, "oak.vfblocks.toml", &back, &error) && family_to_toml(back) == text);
    VF_CHECK(t, build_family(back, shapes, &set, &error));
    VF_CHECK(t, set.find("half_oak")->count() == 2 && set.find("half_oak")->states[0].height == 4);
    VF_CHECK(t, set.find("half_oak")->shape.tags == std::vector<std::string>{"low"});

    back.members[0].params = {{"nope", 1}};
    VF_CHECK(t, !build_family(back, shapes, &set, &error) &&
                    error.find("no parameter 'nope'") != std::string::npos);
    back = planks({"door"});
    back.material.pop_back();
    VF_CHECK(t, build_family(back, shapes, &set, &error) && set.warnings.size() == 1); // no accent
    back.material[0].color = "brown";
    VF_CHECK(t, !build_family(back, shapes, &set, &error));
}

void drawn_tests(vf::test::Runner& t) {
    t.begin("blocks: drawn shapes and materials");
    const std::string dir = "target/vf-test-logs/blocks";
    std::string error;
    VF_CHECK(t, platform::dir_create_all(dir));
    model::Model m = model::Model::make_default("ell");
    m.palette.resize(1);
    for (const char* name : {"main", "accent"}) {
        model::PaletteEntry e;
        e.name = name;
        m.palette.push_back(e);
    }
    m.parts[0].volume.fill_box({{0, 0, 0}, {15, 3, 15}}, 1); // an L, and a knob of another slot
    m.parts[0].volume.fill_box({{0, 4, 0}, {3, 15, 15}}, 1);
    m.parts[0].volume.fill_box({{4, 4, 4}, {5, 5, 5}}, 2);
    usize a = 0, b = 0;
    VF_CHECK(t, model::save_model(m, 1, dir + "/ell.vfmodel.toml", &a, &b, &error));
    const std::string text = "format = 1\nname = \"ell\"\nrotate = \"facing\"\nmodel = \"ell.vfmodel.toml\"\n"
                             "properties = { facing = [\"north\", \"east\", \"south\", \"west\"] }\n";
    Shape s;
    VF_CHECK(t, parse_shape(text, dir + "/ell.vfshape.toml", &s, &error));
    VF_CHECK(t, s.elements.size() == 3); // two boxes of the L and the knob
    VF_CHECK(t, !parse_shape(text + "[part.nope]\n", dir + "/ell.vfshape.toml", &s, &error) &&
                    error.find("no part 'nope'") != std::string::npos);
    VF_CHECK(t, parse_shape(text, dir + "/ell.vfshape.toml", &s, &error));

    // A drawn material: a 16³ cube; anything else is refused.
    model::Model cube = model::Model::make_default("cube");
    cube.parts[0].volume.fill_box({{0, 0, 0}, {15, 15, 15}}, 3);
    VF_CHECK(t, model::save_model(cube, 1, dir + "/cube.vfmodel.toml", &a, &b, &error));
    Family f = planks({"ell"});
    f.path = dir + "/oak.vfblocks.toml";
    f.material[0].model = "cube.vfmodel.toml";
    BlockSet set;
    VF_CHECK(t, build_family(f, std::span(&s, 1), &set, &error));
    VF_CHECK(t, set.palette.size() == 3); // the cube's colour and the accent
    const std::vector<u16>& east = set.types[0]->states[1].voxels;
    VF_CHECK(t, east[cell_index({8, 15, 0})] != 0 &&
                    east[cell_index({8, 15, 15})] == 0); // the wall of the L, west -> north
    f.material[0].model = "ell.vfmodel.toml";
    VF_CHECK(t, !build_family(f, std::span(&s, 1), &set, &error) && error.find("holes") != std::string::npos);
}

void rules_tests(vf::test::Runner& t) {
    t.begin("blocks: neighbour rules");
    Stand s(t, {"block", "slab", "stairs", "fence", "gate", "wall", "pane", "door", "ladder", "column",
                "trapdoor"});

    // Fences join fences, full faces and the sides of a gate, not its front.
    VF_CHECK(t, s.put({5, 0, 5}, "oak_fence") && s.value({5, 0, 5}, "east") == "false");
    VF_CHECK(t, s.put({6, 0, 5}, "oak_fence"));
    VF_CHECK(t, s.value({5, 0, 5}, "east") == "true" && s.value({6, 0, 5}, "west") == "true");
    VF_CHECK(t, s.put({5, 0, 4}, "oak_block") && s.value({5, 0, 5}, "north") == "true");
    VF_CHECK(t, s.put({5, 0, 6}, "oak_slab") && s.value({5, 0, 5}, "south") == "false");
    VF_CHECK(t, s.put({7, 0, 5}, "oak_gate[facing=north]") && s.value({6, 0, 5}, "east") == "true");
    VF_CHECK(t, s.put({7, 0, 5}, "oak_gate[facing=east]") && s.value({6, 0, 5}, "east") == "false");
    s.bench.begin();
    s.bench.erase({6, 0, 5});
    s.bench.commit(false);
    VF_CHECK(t, s.value({5, 0, 5}, "east") == "false");

    // A gate goes down between walls. A straight wall has no post, a turn has one, a block above lifts it.
    s.bench.reset(kBenchSize);
    for (i32 x = 0; x < 3; ++x) {
        VF_CHECK(t, s.put({x, 0, 0}, "oak_wall"));
    }
    VF_CHECK(t, s.value({1, 0, 0}, "up") == "false" && s.value({1, 0, 0}, "east") == "low" &&
                    s.value({0, 0, 0}, "up") == "true");
    VF_CHECK(t, s.put({1, 1, 0}, "oak_block") && s.value({1, 0, 0}, "east") == "tall" &&
                    s.value({1, 0, 0}, "up") == "false");
    VF_CHECK(t, s.put({1, 0, 1}, "oak_wall") && s.value({1, 0, 0}, "up") == "true");
    VF_CHECK(t, s.put({3, 0, 0}, "oak_gate[facing=south]") && s.value({3, 0, 0}, "in_wall") == "true" &&
                    s.value({2, 0, 0}, "east") == "low");

    // Stairs turn where stairs of the same half meet at a right angle.
    s.bench.reset(kBenchSize);
    VF_CHECK(t, s.put({5, 0, 5}, "oak_stairs[facing=north]") && s.put({5, 0, 4}, "oak_stairs[facing=west]"));
    VF_CHECK(t, s.value({5, 0, 5}, "shape") == "outer_l" && s.value({5, 0, 4}, "shape") == "straight");
    VF_CHECK(t, s.put({5, 0, 4}, "oak_stairs[facing=east]") && s.value({5, 0, 5}, "shape") == "outer_r");
    VF_CHECK(t, s.put({5, 0, 4}, "oak_stairs[facing=east,half=top]") &&
                    s.value({5, 0, 5}, "shape") == "straight");
    VF_CHECK(t, s.put({5, 0, 6}, "oak_stairs[facing=west]") && s.value({5, 0, 5}, "shape") == "inner_l");
    VF_CHECK(t, s.put({4, 0, 5}, "oak_stairs[facing=north]"));
    VF_CHECK(t, s.value({5, 0, 5}, "shape") == "straight"); // the row goes on to the west: no corner

    // Both halves of a door come and go together, and open together.
    s.bench.reset(kBenchSize);
    VF_CHECK(t, s.put({2, 0, 2}, "oak_door[facing=east,hinge=right]"));
    VF_CHECK(t, s.value({2, 1, 2}, "half") == "upper" && s.value({2, 1, 2}, "hinge") == "right");
    s.bench.begin();
    VF_CHECK(t, s.bench.interact({2, 1, 2}, &s.error));
    s.bench.commit(false);
    VF_CHECK(t, s.value({2, 0, 2}, "open") == "true" && s.value({2, 1, 2}, "open") == "true");
    s.bench.begin();
    s.bench.erase({2, 1, 2});
    VF_CHECK(t, s.bench.commit(false) == 2 && s.bench.id({2, 0, 2}) == 0);
    VF_CHECK(t, !s.put({2, 11, 2}, "oak_door") && s.error.find("no room") != std::string::npos);
    VF_CHECK(t, s.put({2, 1, 2}, "oak_block") && !s.put({2, 0, 2}, "oak_door") && s.bench.id({2, 0, 2}) == 0);

    // Placed the way a person does; named properties stay.
    const auto placed = [&](std::string_view name, Placement p, std::vector<std::string> fixed) {
        const LoadedFamily* f = nullptr;
        Cell c;
        VF_CHECK(t, s.lib.resolve(name, &f, &c, &s.error));
        orient(*c.type, p, fixed, &c.state);
        return state_text(c.type->props(), c.state);
    };
    VF_CHECK(t, placed("oak_stairs", {East, Up, 0}, {}) == "facing=east,half=bottom,shape=straight");
    VF_CHECK(t, placed("oak_stairs", {East, West, 0.8f}, {}) == "facing=east,half=top,shape=straight");
    VF_CHECK(t, placed("oak_stairs[half=bottom]", {East, Down, 0}, {"half"}) ==
                    "facing=east,half=bottom,shape=straight");
    VF_CHECK(t, placed("oak_ladder", {North, South, 0}, {}) == "facing=south");
    VF_CHECK(t, placed("oak_column", {North, East, 0}, {}) == "axis=x");
    VF_CHECK(t, placed("oak_trapdoor", {West, Down, 0}, {}) == "facing=east,half=top,open=false");
}

void bench_tests(vf::test::Runner& t) {
    t.begin("blocks: the stand");
    Stand s(t, {"block", "slab", "stairs", "fence", "gate", "wall", "tile"});
    const std::vector<const LoadedFamily*> families{s.lib.families()[0].get()};
    VF_CHECK(t, s.bench.layout(families, &s.error));
    const CheckReport good = s.bench.check(nullptr);
    VF_CHECK(t, good.issues.empty() && good.blocks == 7 && good.states == 239 && good.cells > 100);
    for (const CheckReport::Coverage& c : good.coverage) {
        VF_CHECK(t, c.shown > 0 && (c.block != "oak:oak_stairs" || c.shown == 40));
    }
    // Equal commands give equal stands; the geometry is part of the hash.
    Stand twin(t, {"block", "slab", "stairs", "fence", "gate", "wall", "tile"});
    const std::vector<const LoadedFamily*> twins{twin.lib.families()[0].get()};
    VF_CHECK(t, twin.bench.layout(twins, &twin.error) && twin.bench.hash() == s.bench.hash());
    Family thick = twin.lib.families()[0]->source;
    thick.params = {{"post", 6}};
    VF_CHECK(t, twin.lib.put_family(thick, true, &twin.error) && twin.bench.hash() != s.bench.hash());
    VF_CHECK(t, twin.bench.check(nullptr).issues.empty());

    // A file and back.
    const u64 hash = s.bench.hash();
    const std::string text = s.bench.to_toml();
    Bench back(&s.lib);
    VF_CHECK(t, back.from_toml(text, "x.vfbench.toml", &s.error) && back.hash() == hash &&
                    back.to_toml() == text);
    VF_CHECK(t, !back.from_toml("format = 1\nsize = [99, 1, 1]\n", "x.vfbench.toml", &s.error) &&
                    back.hash() == hash);

    // Undo and redo, also across a layout that changed the size.
    VF_CHECK(t, s.put({1, 5, 1}, "oak_block") && s.bench.hash() != hash);
    VF_CHECK(t, s.bench.undo() && s.bench.hash() == hash);
    VF_CHECK(t, s.bench.undo() && (s.bench.size() == kBenchSize) && !s.bench.undo());
    VF_CHECK(t, s.bench.redo() && s.bench.hash() == hash && s.bench.redo() && s.bench.id({1, 5, 1}) != 0);

    // What the check finds: a one-sided join, a state against the rules, a lost block.
    s.bench.reset(kBenchSize);
    VF_CHECK(t, s.put({0, 0, 0}, "oak_fence[east=true]", true) && s.put({1, 0, 0}, "oak_fence", true));
    const CheckReport bad = s.bench.check(nullptr);
    const auto has = [&](const CheckReport& r, std::string_view code) {
        return std::any_of(r.issues.begin(), r.issues.end(), [&](const Issue& i) { return i.code == code; });
    };
    VF_CHECK(t, has(bad, "one_sided") && has(bad, "raw_state") && bad.issues[0].error);
    VF_CHECK(t, s.lib.remove_family("oak") && has(s.bench.check(nullptr), "unknown_block"));

    // Mistakes of shapes: nothing drawn, slots that share voxels, a collision box that is too low.
    Shape broken;
    const std::string shape =
        "format = 1\nname = \"bad\"\ncollision_height = 4\nproperties = { on = [false, true] }\n"
        "[[element]]\nname = \"a\"\nfrom = [0, 0, 0]\nto = [8, 8, 8]\nwhen = { on = true }\n"
        "[[element]]\nname = \"b\"\nslot = \"accent\"\nfrom = [4, 4, 4]\nto = [9, 9, 9]\nwhen = { on = true "
        "}\n";
    VF_CHECK(t,
             parse_shape(shape, "bad.vfshape.toml", &broken, &s.error) && s.lib.add_shape(broken, &s.error));
    VF_CHECK(t, s.lib.put_family(planks({"bad"}), false, &s.error));
    const CheckReport shapes = s.bench.check(s.lib.find_family("oak"));
    VF_CHECK(t, has(shapes, "no_geometry") && has(shapes, "slot_overlap") && has(shapes, "low_collision"));
}

void window_tests(vf::test::Runner& t) {
    t.begin("editor: the stand by hand");
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().DisplaySize = {1280, 720};
    {
        auto e = std::make_unique<VfEngine>();
        std::string error;
        VF_CHECK(t, e->blocks.library.init(&error));
        register_model_commands(*e);
        register_view_commands(*e);
        register_blocks_commands(*e);
        auto access = std::make_unique<editor::StandTestAccess>(t, *e);
        access->run();
    }
    ImGui::DestroyContext();
}

} // namespace

void run_blocks_tests(vf::test::Runner& t) {
    shapes_tests(t);
    family_tests(t);
    drawn_tests(t);
    rules_tests(t);
    bench_tests(t);
    window_tests(t);
}

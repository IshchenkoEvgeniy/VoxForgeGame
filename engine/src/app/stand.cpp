#include "app/stand.h"

#include "app/engine.h"
#include "core/log.h"
#include "model/evaluate.h"
#include "model/file.h"
#include "platform/platform.h"

#include <algorithm>
#include <cmath>

namespace vf {
namespace {

constexpr usize kMaxBlockUndo = 256;
constexpr usize kMaxFamilyFile = 1u << 20;
constexpr u16 kMissing = 1, kFigure = 2, kFirstBlockColor = 3;

struct FamilyColors {
    const blocks::LoadedFamily* family;
    u32 base; // model palette index of the family's colour 1
};

void add_color(model::Model& m, u8 r, u8 g, u8 b, const char* name) {
    model::PaletteEntry c;
    c.r = r;
    c.g = g;
    c.b = b;
    c.name = name;
    m.palette.push_back(c);
}

void build_figure(voxel::Volume& v) { // 29 voxels, 1.8 m
    const IBox boxes[] = {{{-4, 0, -2}, {-1, 11, 1}},  {{1, 0, -2}, {4, 11, 1}},  {{-4, 12, -2}, {4, 21, 1}},
                          {{-7, 11, -1}, {-5, 21, 1}}, {{5, 11, -1}, {7, 21, 1}}, {{-3, 22, -3}, {3, 28, 3}}};
    for (const IBox& b : boxes) {
        v.fill_box(b, kFigure);
    }
}

} // namespace

bool load_block_content(VfEngine& e, std::span<const std::string> packs) {
    BlocksRuntime& b = e.blocks;
    std::string error;
    if (!b.library.init(&error)) {
        VF_ERROR("content", "{}", error);
        return false;
    }
    bool ok = true;
    const auto files = [&](const std::string& dir, std::string_view ext) {
        std::vector<std::string> names = platform::dir_list(dir);
        std::erase_if(names, [&](const std::string& n) { return !n.ends_with(ext); });
        std::sort(names.begin(), names.end());
        return names;
    };
    for (const std::string& pack : packs) {
        for (const std::string& name : files(pack + "/shapes", blocks::kShapeExt)) {
            blocks::Shape s;
            if (!blocks::load_shape(pack + "/shapes/" + name, &s, &error) ||
                !b.library.add_shape(std::move(s), &error)) {
                VF_ERROR("content", "{}", error);
                ok = false;
            }
        }
    }
    for (const std::string& pack : packs) {
        for (const std::string& name : files(pack + "/blocks", blocks::kFamilyExt)) {
            const std::string path = pack + "/blocks/" + name;
            std::string text;
            blocks::Family f;
            if (!platform::file_read_all(path, &text, kMaxFamilyFile, &error) ||
                !blocks::parse_family(text, path, &f, &error) ||
                !b.library.put_family(std::move(f), false, &error)) {
                VF_ERROR("content", "{}: {}", path, error);
                ok = false;
            }
        }
    }
    return ok;
}

void push_block_edit(BlocksRuntime& b, std::optional<blocks::Family> family) {
    b.redo.clear();
    b.undo.push_back({std::move(family)});
    if (b.undo.size() > kMaxBlockUndo) {
        b.undo.pop_front();
    }
}

bool undo_block_edit(BlocksRuntime& b, bool forward, std::string* error) {
    std::deque<BlocksRuntime::Edit>& from = forward ? b.redo : b.undo;
    std::deque<BlocksRuntime::Edit>& to = forward ? b.undo : b.redo;
    if (from.empty()) {
        *error = forward ? "nothing to redo" : "nothing to undo";
        return false;
    }
    BlocksRuntime::Edit edit = std::move(from.back());
    from.pop_back();
    if (!edit.family) {
        if (!(forward ? b.bench.redo() : b.bench.undo())) {
            *error = "the history of the stand is gone";
            return false;
        }
        to.push_back({});
        return true;
    }
    const blocks::LoadedFamily* now = b.library.find_family(edit.family->name);
    if (!now) {
        *error = std::format("family '{}' was closed", edit.family->name);
        return false;
    }
    blocks::Family other = now->source;
    edit.family->path = other.path; // saving is not an edit
    if (!b.library.put_family(std::move(*edit.family), true, error)) {
        return false;
    }
    to.push_back({std::move(other)});
    return true;
}

bool stand_active(const VfEngine& e) {
    return e.blocks.open && e.blocks.doc != 0 && e.models.active_id() == e.blocks.doc;
}

bool pose_model(VfEngine& e, const blocks::StandModel& s, PosedModel* out, std::string* error) {
    constexpr f32 kMaxSide = 256; // 16 blocks
    model::Model m;
    u32 active = 0;
    if (!model::load_model(s.path, &m, &active, error)) {
        return false;
    }
    const model::Clip* clip = nullptr;
    if (!s.clip.empty()) {
        clip = m.rig.find_clip(s.clip);
        if (!clip || s.frame > clip->length) {
            std::string have;
            for (const model::Clip& c : m.rig.clips) {
                have += std::format("{}{} (0..{})", have.empty() ? "" : ", ", c.name, c.length);
            }
            *error = std::format("{} has no frame {} of clip '{}'; clips: {}", s.path, s.frame, s.clip,
                                 have.empty() ? "none" : have);
            return false;
        }
    }
    model::evaluate(m, &e.jobs);
    model::Pose pose;
    if (clip) {
        model::apply_clip(*clip, static_cast<f32>(s.frame), &pose);
    }
    std::vector<model::Affine> bones;
    model::bone_matrices(m.rig, pose, &bones);
    constexpr f32 kDegrees[4] = {180, 90, 0, -90}; // north, east, south, west; drawn facing south
    const model::Affine turn = model::rotation_matrix({0, kDegrees[s.facing], 0});
    out->name = m.name;
    out->volume.clear();
    for (const model::Part& p : m.parts) {
        const voxel::Volume& v = p.shown();
        if (!model::part_visible(p, clip, static_cast<f32>(s.frame)) || v.count() == 0) {
            continue;
        }
        model::Affine to = turn;
        const u32 bone = model::part_bone(m, p);
        for (usize i = 0; i < bones.size(); ++i) {
            if (m.rig.bones[i].id == bone) {
                to = turn * bones[i];
            }
        }
        const IBox b = v.bounds();
        model::Vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
        for (u32 i = 0; i < 8; ++i) {
            const IVec3 c{(i & 1 ? b.max.x + 1 : b.min.x) + p.offset.x,
                          (i & 2 ? b.max.y + 1 : b.min.y) + p.offset.y,
                          (i & 4 ? b.max.z + 1 : b.min.z) + p.offset.z};
            const model::Vec3 q =
                to.point({static_cast<f32>(c.x), static_cast<f32>(c.y), static_cast<f32>(c.z)});
            for (usize a = 0; a < 3; ++a) {
                lo[a] = std::min(lo[a], q[a]);
                hi[a] = std::max(hi[a], q[a]);
            }
        }
        for (usize a = 0; a < 3; ++a) {
            if (!(lo[a] >= -kMaxSide && hi[a] <= kMaxSide)) {
                *error = std::format("{} is too large for the stand: {} voxels from its middle at most",
                                     s.path, static_cast<i32>(kMaxSide));
                return false;
            }
        }
        // Every voxel of the result looks up its centre in the part at rest.
        const model::Affine back = model::inverse(to);
        const auto low = [](f32 x) { return static_cast<i32>(std::floor(x + 1e-3f)); };
        const IBox box{{low(lo[0]), low(lo[1]), low(lo[2])},
                       {static_cast<i32>(std::ceil(hi[0] - 1e-3f)) - 1,
                        static_cast<i32>(std::ceil(hi[1] - 1e-3f)) - 1,
                        static_cast<i32>(std::ceil(hi[2] - 1e-3f)) - 1}};
        out->volume.apply_box(box, false, [&](IVec3 at, u16 old) -> u16 {
            const model::Vec3 q = back.point({static_cast<f32>(at.x) + 0.5f, static_cast<f32>(at.y) + 0.5f,
                                              static_cast<f32>(at.z) + 0.5f});
            const IVec3 from{static_cast<i32>(std::floor(q[0])) - p.offset.x,
                             static_cast<i32>(std::floor(q[1])) - p.offset.y,
                             static_cast<i32>(std::floor(q[2])) - p.offset.z};
            const u16 value = v.get(from);
            return value != 0 ? value : old;
        });
    }
    out->palette = std::move(m.palette);
    return true;
}

IVec3 stand_origin(const VfEngine& e) {
    const IVec3 s = e.blocks.bench.size();
    return {-s.x * blocks::kCell / 2, 0, -s.z * blocks::kCell / 2};
}

void sync_stand(VfEngine& e, bool activate) {
    BlocksRuntime& b = e.blocks;
    if (!b.open) {
        return;
    }
    model::Document* d = e.models.find(b.doc);
    bool all = b.shown_revision != b.library.revision() || !(b.shown_size == b.bench.size()) ||
               b.shown_models != b.bench.models();
    if (!d) { // the first time, or its tab was closed
        const u32 active = e.models.active_id();
        model::Model m = model::Model::make_default("stand");
        m.parts[0].name = "blocks";
        d = &e.models.create(std::move(m));
        d->model.parts[0].locked = true;
        b.doc = d->id;
        all = true;
        if (!activate && active != 0) {
            e.models.activate(active);
        }
    }
    if (activate) {
        e.models.activate(b.doc);
    }
    model::Model& m = d->model;
    std::vector<FamilyColors> colors;
    u32 next = kFirstBlockColor;
    for (const auto& f : b.library.families()) {
        colors.push_back({f.get(), next});
        next += static_cast<u32>(f->blocks.palette.size()) - 1;
    }
    if (all) {
        m.palette.assign(1, {});
        add_color(m, 255, 0, 200, "missing");
        add_color(m, 170, 175, 190, "figure");
        for (const auto& f : b.library.families()) {
            m.palette.insert(m.palette.end(), f->blocks.palette.begin() + 1, f->blocks.palette.end());
        }
        m.parts.resize(1); // the models and the figure come again
        b.shown_mannequin = false;
        for (const blocks::StandModel& s : b.bench.models()) {
            PosedModel posed;
            std::string error;
            if (!pose_model(e, s, &posed, &error)) { // the file is gone or changed: a box in its place
                VF_WARN("blocks", "model on the stand: {}", error);
                posed.name = "missing";
                posed.volume.clear();
                posed.volume.fill_box({{-8, 0, -8}, {7, 15, 7}}, 1);
                posed.palette.assign(2, m.palette[kMissing]);
            }
            const u32 base = static_cast<u32>(m.palette.size());
            m.palette.insert(m.palette.end(), posed.palette.begin() + 1, posed.palette.end());
            for (usize i = base; i < m.palette.size(); ++i) {
                m.palette[i].name.clear(); // two models may both have a "skin"
            }
            model::Part part;
            part.id = m.next_part_id++;
            part.name = posed.name;
            part.locked = true;
            const IVec3 o = stand_origin(e);
            part.offset = {o.x + s.pos.x * blocks::kCell + blocks::kCell / 2, s.pos.y * blocks::kCell,
                           o.z + s.pos.z * blocks::kCell + blocks::kCell / 2};
            if (const IBox box = posed.volume.bounds(); !box.empty()) {
                posed.volume.apply_box(box, true, [&](IVec3, u16 v) -> u16 {
                    const u32 color = base + v - 1u;
                    return v == 0 ? u16{0} : color < model::kMaxPalette ? static_cast<u16>(color) : kMissing;
                });
            }
            part.volume = std::move(posed.volume);
            m.parts.push_back(std::move(part));
        }
        b.shown_models = b.bench.models();
        if (m.palette.size() > model::kMaxPalette) {
            m.palette.resize(model::kMaxPalette);
        }
    }
    model::Part& part = m.parts[0];
    const IVec3 origin = stand_origin(e);
    if (all) {
        part.volume.clear();
        part.offset = origin;
        b.shown.assign(b.bench.cells().size(), 0);
        b.shown_size = b.bench.size();
        b.shown_revision = b.library.revision();
    }
    for (usize i = 0; i < b.shown.size(); ++i) {
        const u16 id = b.bench.cells()[i];
        if (b.shown[i] == id) {
            continue;
        }
        b.shown[i] = id;
        const IVec3 p = b.bench.pos(i);
        const IVec3 lo{p.x * blocks::kCell, p.y * blocks::kCell, p.z * blocks::kCell};
        const IBox box{lo, lo + IVec3{blocks::kCell - 1, blocks::kCell - 1, blocks::kCell - 1}};
        const blocks::Cell c = b.bench.cell(id);
        if (!c.type) {
            part.volume.fill_box(box, id == 0 ? u16{0} : kMissing);
            continue;
        }
        const blocks::LoadedFamily* family = b.bench.family(id);
        const u32 base = std::find_if(colors.begin(), colors.end(), [&](const FamilyColors& f) {
                             return f.family == family;
                         })->base;
        const u16* src = c.type->states[c.state].voxels.data();
        part.volume.apply_box(box, false, [&](IVec3 v, u16) -> u16 {
            const u16 value = src[blocks::cell_index(v - lo)];
            const u32 color = base + value - 1;
            return value == 0 ? u16{0} : color < m.palette.size() ? static_cast<u16>(color) : kMissing;
        });
    }
    if (b.mannequin != b.shown_mannequin) {
        if (!b.mannequin) {
            m.parts.pop_back(); // the figure is always last
        }
        if (b.mannequin) {
            model::Part f;
            f.id = m.next_part_id++;
            f.name = "figure";
            f.locked = true;
            build_figure(f.volume);
            f.offset = {origin.x - blocks::kCell, 0, 0};
            m.parts.push_back(std::move(f));
        }
        b.shown_mannequin = b.mannequin;
    }
    d->dirty = false; // its file is the stand's, not a model's
}

StandHit stand_pick(const VfEngine& e, render::Vec3 o, render::Vec3 dir) {
    StandHit out;
    const IVec3 origin = stand_origin(e);
    const auto block_of = [&](IVec3 v) {
        const IVec3 p = v - origin;
        return IVec3{p.x >> 4, p.y >> 4, p.z >> 4};
    };
    const model::Document* d = e.models.find(e.blocks.doc);
    const ViewportHit h = viewport_pick(e, o, dir, d ? d->model.parts[0].id : 0);
    const render::Vec3 n = render::normalize(dir);
    if (h.hit) {
        out.hit = true;
        out.block = block_of(h.voxel);
        for (u8 f = 0; f < 6; ++f) {
            if (blocks::kDirVec[f] == h.normal) {
                out.face = f;
            }
        }
        const f32 y = o.y + n.y * h.t;
        out.hit_y =
            std::clamp(y / static_cast<f32>(blocks::kCell) - static_cast<f32>(out.block.y), 0.0f, 1.0f);
        return out;
    }
    if (n.y < -1e-6f && o.y > 0) {
        const f32 t = -o.y / n.y;
        const f32 x = o.x + n.x * t, z = o.z + n.z * t;
        if (std::abs(x) < 1e6f && std::abs(z) < 1e6f) {
            out.block = block_of({static_cast<i32>(std::floor(x)), 0, static_cast<i32>(std::floor(z))});
            out.hit = out.floor = e.blocks.bench.inside(out.block);
        }
    }
    return out;
}

} // namespace vf

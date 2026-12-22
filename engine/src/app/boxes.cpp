#include "app/boxes.h"

#include "app/engine.h"
#include "platform/platform.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <unordered_map>

namespace vf {
namespace {

using model::Affine;
using model::Vec3;

constexpr usize kMaxUndo = 256;
constexpr f32 kPlate = 0.02f; // thickness of a face, 1/16 of a block

Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
f32 length(const Vec3& v) {
    return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

// Cells of the face -> the viewport; false for a side of a plane that has no area.
bool plate_matrix(const blocks::BoxElement& e, u8 face, i32 w, i32 h, Affine* out) {
    const blocks::FaceFrame f = blocks::face_frame(e, face);
    const Vec3 in = cross(f.right, f.down);
    const f32 area = length(in);
    if (area <= 0) {
        return false;
    }
    bool flat = false;
    for (usize a = 0; a < 3; ++a) {
        flat = flat || e.from[a] == e.to[a];
    }
    Affine place;
    for (usize a = 0; a < 3; ++a) {
        const f32 n = in[a] / area;
        place.m[a][0] = f.right[a] / static_cast<f32>(w);
        place.m[a][1] = f.down[a] / static_cast<f32>(h);
        place.m[a][2] = n * kPlate;
        // Both sides of a plane lie in one place: each goes out by its thickness.
        place.m[a][3] = f.corner[a] - (flat ? n * kPlate : 0.0f);
    }
    Affine shift;
    for (usize a = 0; a < 3; ++a) {
        shift.m[a][3] = kBoxShift[a];
    }
    *out = shift * blocks::element_matrix(e) * place;
    return true;
}

} // namespace

void push_box_edit(BoxRuntime& b, blocks::BoxModel before, std::string paint, bool more) {
    b.dirty = true;
    b.redo.clear();
    if (more && !paint.empty() && !b.undo.empty() && b.undo.back().painted == paint) {
        return; // the stroke goes on: undo still leads to its beginning
    }
    b.undo.push_back({std::move(before), std::move(paint)});
    if (b.undo.size() > kMaxUndo) {
        b.undo.pop_front();
    }
}

bool undo_box_edit(BoxRuntime& b, bool forward) {
    auto& from = forward ? b.redo : b.undo;
    auto& to = forward ? b.undo : b.redo;
    if (from.empty()) {
        return false;
    }
    BoxRuntime::Step s = std::move(from.back());
    from.pop_back();
    // Files stay what they are: a picture that differs from its file must be written again.
    for (blocks::BoxTexture& t : s.model.textures) {
        if (const blocks::BoxTexture* now = b.model.texture(t.slot)) {
            t.dirty = t.dirty || now->dirty || now->image != t.image;
            t.path = t.path.empty() ? now->path : t.path;
        }
    }
    std::swap(s.model, b.model);
    s.painted.clear();
    to.push_back(std::move(s));
    b.dirty = true;
    return true;
}

bool boxes_active(const VfEngine& e) {
    return e.boxes.open && e.boxes.doc != 0 && e.models.active_id() == e.boxes.doc;
}

void sync_boxes(VfEngine& e, bool activate) {
    BoxRuntime& b = e.boxes;
    if (!b.open) {
        return;
    }
    model::Document* d = e.models.find(b.doc);
    if (!d) {
        const u32 active = e.models.active_id();
        model::Model m = model::Model::make_default("boxes");
        m.parts[0].name = "block"; // empty: keeps the model from being without parts
        m.parts[0].locked = true;
        m.palette.resize(1);
        d = &e.models.create(std::move(m));
        b.doc = d->id;
        b.plates.clear();
        if (!activate && active != 0) {
            e.models.activate(active);
        }
    }
    if (activate) {
        e.models.activate(b.doc);
    }
    model::Model& m = d->model;
    m.name = b.model.name;
    if (m.palette.size() > model::kMaxPalette / 2) { // many colours went by: start again
        m.palette.resize(1);
        m.parts.resize(1);
        b.plates.clear();
    }
    std::unordered_map<u32, u16> colors;
    for (usize i = 1; i < m.palette.size(); ++i) {
        const model::PaletteEntry& c = m.palette[i];
        colors.emplace(model::pack_rgba(c.r, c.g, c.b, c.a), static_cast<u16>(i));
    }
    const auto color = [&](u32 rgba) -> u16 {
        if (rgba >> 24 < 16 || m.palette.size() >= model::kMaxPalette) {
            return 0; // see-through
        }
        const auto [it, added] = colors.emplace(rgba, static_cast<u16>(m.palette.size()));
        if (added) {
            model::PaletteEntry c;
            c.r = static_cast<u8>(rgba);
            c.g = static_cast<u8>(rgba >> 8);
            c.b = static_cast<u8>(rgba >> 16);
            c.a = static_cast<u8>(rgba >> 24);
            c.material = c.a < 250 ? model::Material::Glass : model::Material::Diffuse;
            m.palette.push_back(c);
        }
        return it->second;
    };
    std::vector<BoxRuntime::Plate> plates;
    std::vector<u16> cells;
    for (u32 i = 0; i < b.model.elements.size(); ++i) {
        const blocks::BoxElement& x = b.model.elements[i];
        for (u8 face = 0; face < 6; ++face) {
            if (!x.faces[face].on || !blocks::shown_in(x, b.state)) {
                continue;
            }
            const blocks::BoxTexture* t = b.model.texture(x.faces[face].texture);
            const model::Image* image = t ? t->image.get() : nullptr;
            const i32 tw = image ? image->width : 16, th = image ? image->height : 16;
            const blocks::FaceGrid g = blocks::face_grid(x, face, tw, th);
            Affine place;
            if (!plate_matrix(x, face, g.width, g.height, &place)) {
                continue;
            }
            cells.clear();
            u64 key = 0xcbf29ce484222325ull;
            for (const i32 c : g.cells) {
                // Without a picture: a checker of 4 x 4, so the UV is still visible.
                const u32 rgba = c < 0                         ? 0
                                 : image                       ? image->pixels[static_cast<usize>(c)]
                                 : ((c % 16 / 4 + c / 64) & 1) ? 0xFFB8B0A8
                                                               : 0xFF988E86;
                cells.push_back(color(rgba));
                key = (key ^ cells.back()) * 0x100000001b3ull;
            }
            const auto old = std::find_if(b.plates.begin(), b.plates.end(), [&](const BoxRuntime::Plate& p) {
                return p.element == i && p.face == face;
            });
            BoxRuntime::Plate p{0, i, face, g.width, g.height, key};
            model::Part* part = old != b.plates.end() ? m.find_part(old->part) : nullptr;
            if (!part) {
                model::Part fresh;
                fresh.id = m.next_part_id++;
                fresh.locked = true;
                m.parts.push_back(std::move(fresh));
                part = &m.parts.back();
            }
            p.part = part->id;
            part->name = std::format("{} {}", x.name, blocks::kDirName[face]);
            part->placed = place;
            if (old == b.plates.end() || old->key != key || old->width != g.width ||
                old->height != g.height) {
                part->volume.clear();
                part->volume.apply_box(
                    {{0, 0, 0}, {g.width - 1, g.height - 1, 0}}, false,
                    [&](IVec3 v, u16) -> u16 { return cells[static_cast<usize>(v.y * g.width + v.x)]; });
            }
            plates.push_back(p);
        }
    }
    std::erase_if(m.parts, [&](const model::Part& p) {
        return p.id != m.parts[0].id &&
               std::none_of(plates.begin(), plates.end(), [&](const auto& x) { return x.part == p.id; });
    });
    b.plates = std::move(plates);
    d->dirty = false; // its file is the box model's
}

BoxHit box_pick(const VfEngine& e, const Vec3& o, const Vec3& dir) {
    BoxHit out;
    const BoxRuntime& b = e.boxes;
    const f32 speed = length(dir);
    // The planes of the faces, not the voxels: see-through pixels can be hit and painted too.
    for (const BoxRuntime::Plate& p : b.plates) {
        const blocks::BoxElement& x = b.model.elements[p.element];
        Affine place;
        if (!plate_matrix(x, p.face, p.width, p.height, &place)) {
            continue;
        }
        const Affine back = model::inverse(place);
        const Vec3 q = back.point(o), v = back.vector(dir);
        if (v[2] <= 1e-9f) { // seen from behind, or from the side
            continue;
        }
        const f32 t = -q[2] / v[2];
        const f32 cx = q[0] + v[0] * t, cy = q[1] + v[1] * t;
        if (t < 0 || cx < 0 || cy < 0 || cx >= static_cast<f32>(p.width) ||
            cy >= static_cast<f32>(p.height) || (out.hit && t * speed >= out.t)) {
            continue;
        }
        const blocks::BoxTexture* tex = b.model.texture(x.faces[p.face].texture);
        const model::Image* image = tex ? tex->image.get() : nullptr;
        const i32 tw = image ? image->width : 16, th = image ? image->height : 16;
        const i32 cell =
            blocks::face_grid(x, p.face, tw, th)
                .cells[static_cast<usize>(static_cast<i32>(cy) * p.width + static_cast<i32>(cx))];
        out = {true,
               p.element,
               p.face,
               image != nullptr && cell >= 0,
               cell < 0 ? 0 : cell % tw,
               cell < 0 ? 0 : cell / tw,
               t * speed};
    }
    return out;
}

bool save_boxes(BoxRuntime& b, const std::string& path, std::vector<std::string>* written,
                std::string* error) {
    const std::string dir = platform::path_parent(path);
    const usize slash = path.find_last_of("/\\") + 1;
    const std::string name = path.substr(slash, path.find('.', slash) - slash);
    const std::string above = platform::path_parent(dir);
    const bool in_pack =
        dir.substr(dir.find_last_of("/\\") + 1) == "models" && platform::file_exists(above + "/pack.toml");
    blocks::BoxModel next = b.model;
    struct File {
        std::string path, data;
    };
    std::vector<File> files;
    for (blocks::BoxTexture& t : next.textures) {
        if (!t.image || (!t.dirty && !t.path.empty())) {
            continue;
        }
        if (t.path.empty()) {
            t.path = platform::path_absolute(std::format("{}/{}{}_{}.png", in_pack ? above : dir,
                                                         in_pack ? "textures/" : "", name, t.slot));
            if (platform::file_exists(t.path)) {
                *error =
                    std::format("the picture of '{}' would replace {}: rename the texture or move the file",
                                t.slot, t.path);
                return false;
            }
        }
        files.push_back({t.path, model::encode_png(*t.image)});
        t.dirty = false;
        if (files.back().data.empty()) {
            *error = std::format("texture '{}' could not be written as PNG", t.slot);
            return false;
        }
    }
    files.push_back({path, blocks::box_model_to_toml(next, path)}); // last: it names the pictures
    for (const File& f : files) {
        if (!platform::dir_create_all(platform::path_parent(f.path)) ||
            !platform::file_write_atomic(f.path, f.data, error)) {
            *error = std::format("{}: {}", f.path, error->empty() ? "cannot write" : *error);
            return false;
        }
        written->push_back(f.path);
    }
    next.name = name;
    b.model = std::move(next);
    b.path = path;
    b.dirty = false;
    return true;
}

} // namespace vf

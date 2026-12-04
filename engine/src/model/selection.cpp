#include "model/selection.h"

#include <algorithm>
#include <format>

namespace vf::model {
namespace {

constexpr IVec3 kDirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};

i32& comp(IVec3& p, i32 axis) {
    return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
}

// a / 2 rounded toward zero: a turn and its inverse shift by opposite amounts, so rotations never drift.
constexpr i32 half_trunc(i32 a) {
    return a / 2;
}

bool in_model_range(IVec3 p) {
    return p.x >= -kModelCoordLimit && p.x < kModelCoordLimit && p.y >= -kModelCoordLimit &&
           p.y < kModelCoordLimit && p.z >= -kModelCoordLimit && p.z < kModelCoordLimit;
}

} // namespace

bool parse_select_mode(std::string_view s, SelectMode* out) {
    if (s == "replace") {
        *out = SelectMode::Replace;
    } else if (s == "add") {
        *out = SelectMode::Add;
    } else if (s == "subtract") {
        *out = SelectMode::Subtract;
    } else if (s == "intersect") {
        *out = SelectMode::Intersect;
    } else {
        return false;
    }
    return true;
}

void candidates_box(const Part& part, const IBox& box, u16 color, voxel::Volume* out) {
    out->clear();
    // Read-only pass over the part; writes go to `out`, never to the part.
    part.volume.visit_box(box, [&](IVec3 p, u16 v) {
        if (v != 0 && (color == 0 || v == color)) {
            out->set(p, 1);
        }
    });
}

void candidates_all(const Part& part, voxel::Volume* out) {
    candidates_box(part, part.volume.bounds(), 0, out);
}

void candidates_wand(const Part& part, IVec3 start, bool same_color, voxel::Volume* out) {
    out->clear();
    const u16 c = part.volume.get(start);
    if (c == 0) {
        return;
    }
    std::vector<IVec3> stack{start};
    out->set(start, 1);
    while (!stack.empty()) {
        const IVec3 p = stack.back();
        stack.pop_back();
        for (const IVec3 d : kDirs) {
            const IVec3 n = p + d;
            if (!voxel::in_range(n) || out->get(n) != 0) {
                continue;
            }
            const u16 v = part.volume.get(n);
            if (v != 0 && (!same_color || v == c)) {
                out->set(n, 1);
                stack.push_back(n);
            }
        }
    }
}

void candidates_invert(const Part& part, const Selection& sel, voxel::Volume* out) {
    candidates_all(part, out);
    if (sel.part != part.id) {
        return;
    }
    for_each_selected(sel.mask, [&](IVec3 p) { out->set(p, 0); });
}

void candidates_face(const Part& part, IVec3 start, IVec3 normal, bool same_color, voxel::Volume* out) {
    out->clear();
    const u16 c = part.volume.get(start);
    auto exposed = [&](IVec3 p) {
        const u16 v = part.volume.get(p);
        return v != 0 && (!same_color || v == c) && part.volume.get(p + normal) == 0;
    };
    if (!exposed(start)) {
        return;
    }
    std::vector<IVec3> stack{start};
    out->set(start, 1);
    while (!stack.empty()) {
        const IVec3 p = stack.back();
        stack.pop_back();
        for (const IVec3 d : kDirs) {
            if (d.x * normal.x + d.y * normal.y + d.z * normal.z != 0) {
                continue; // stays in the layer
            }
            const IVec3 n = p + d;
            if (voxel::in_range(n) && out->get(n) == 0 && exposed(n)) {
                out->set(n, 1);
                stack.push_back(n);
            }
        }
    }
}

void candidates_grow(const Part& part, const Selection& sel, voxel::Volume* out) {
    out->clear();
    if (sel.part != part.id) {
        return;
    }
    for_each_selected(sel.mask, [&](IVec3 p) {
        out->set(p, 1);
        for (const IVec3 d : kDirs) {
            const IVec3 n = p + d;
            if (voxel::in_range(n) && part.volume.get(n) != 0) {
                out->set(n, 1);
            }
        }
    });
}

void candidates_shrink(const Part& part, const Selection& sel, voxel::Volume* out) {
    out->clear();
    if (sel.part != part.id) {
        return;
    }
    for_each_selected(sel.mask, [&](IVec3 p) {
        for (const IVec3 d : kDirs) {
            const IVec3 n = p + d;
            if (voxel::in_range(n) && part.volume.get(n) != 0 && sel.mask.get(n) == 0) {
                return; // touches an unselected voxel
            }
        }
        out->set(p, 1);
    });
}

void combine(Selection* sel, u32 part, const voxel::Volume& cand, SelectMode mode) {
    if (sel->part != part) {
        // Another part: the old selection does not apply to it.
        sel->mask.clear();
        sel->part = part;
    }
    switch (mode) {
    case SelectMode::Replace:
        sel->mask.clear();
        [[fallthrough]];
    case SelectMode::Add:
        for_each_selected(cand, [&](IVec3 p) { sel->mask.set(p, 1); });
        break;
    case SelectMode::Subtract:
        for_each_selected(cand, [&](IVec3 p) { sel->mask.set(p, 0); });
        break;
    case SelectMode::Intersect: {
        std::vector<IVec3> drop;
        for_each_selected(sel->mask, [&](IVec3 p) {
            if (cand.get(p) == 0) {
                drop.push_back(p);
            }
        });
        for (const IVec3 p : drop) {
            sel->mask.set(p, 0);
        }
        break;
    }
    }
}

u64 delete_selected(Part& part, const Selection& sel) {
    u64 n = 0;
    for_each_selected(sel.mask, [&](IVec3 p) { n += part.volume.set(p, 0) != 0; });
    return n;
}

u64 paint_selected(Part& part, const Selection& sel, u16 color) {
    u64 n = 0;
    for_each_selected(sel.mask, [&](IVec3 p) {
        const u16 old = part.volume.get(p);
        if (old != 0 && old != color) {
            part.volume.set(p, color);
            ++n;
        }
    });
    return n;
}

bool transform_selected(Part& part, Selection* sel, const SelTransform& t, u64* changed, std::string* error) {
    *changed = 0;
    std::vector<IVec3> pos;
    std::vector<u16> val;
    IBox bounds = IBox::none();
    for_each_selected(sel->mask, [&](IVec3 p) {
        const u16 v = part.volume.get(p);
        if (v != 0) {
            pos.push_back(p);
            val.push_back(v);
            bounds.extend(p);
        }
    });
    if (pos.empty()) {
        return true;
    }
    IVec3 size = bounds.size();
    std::vector<IVec3> q(pos.size()); // relative to bounds.min
    for (usize i = 0; i < pos.size(); ++i) {
        q[i] = pos[i] - bounds.min;
    }
    if (t.mirror_axis >= 0) {
        for (IVec3& r : q) {
            comp(r, t.mirror_axis) = comp(size, t.mirror_axis) - 1 - comp(r, t.mirror_axis);
        }
    }
    if (t.rotate_axis >= 0) {
        const i32 turns = ((t.turns % 4) + 4) % 4;
        for (i32 k = 0; k < turns; ++k) {
            // +90° around the axis (right-hand rule) in the box [0, size).
            for (IVec3& r : q) {
                const IVec3 o = r;
                if (t.rotate_axis == 1) { // (x, z) -> (z, -x)
                    r = {o.z, o.y, size.x - 1 - o.x};
                } else if (t.rotate_axis == 0) { // (y, z) -> (-z, y)
                    r = {o.x, size.z - 1 - o.z, o.y};
                } else { // (x, y) -> (-y, x)
                    r = {size.y - 1 - o.y, o.x, o.z};
                }
            }
            size = t.rotate_axis == 1   ? IVec3{size.z, size.y, size.x}
                   : t.rotate_axis == 0 ? IVec3{size.x, size.z, size.y}
                                        : IVec3{size.y, size.x, size.z};
        }
    }
    const IVec3 old_size = bounds.size();
    const IVec3 new_min = bounds.min +
                          IVec3{half_trunc(old_size.x - size.x), half_trunc(old_size.y - size.y),
                                half_trunc(old_size.z - size.z)} +
                          t.move;
    for (IVec3& r : q) {
        r = r + new_min;
        if (!in_model_range(r)) {
            *error = std::format("the transformed selection would leave the coordinate range ±{}",
                                 kModelCoordLimit);
            return false;
        }
    }
    // Every position the transform may change, with its value before.
    std::vector<IVec3> touched = pos;
    touched.insert(touched.end(), q.begin(), q.end());
    std::sort(touched.begin(), touched.end(), [](IVec3 a, IVec3 b) {
        return a.y != b.y ? a.y < b.y : a.z != b.z ? a.z < b.z : a.x < b.x;
    });
    touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
    std::vector<u16> before(touched.size());
    for (usize i = 0; i < touched.size(); ++i) {
        before[i] = part.volume.get(touched[i]);
    }
    if (!t.copy) {
        for (const IVec3 p : pos) {
            part.volume.set(p, 0);
        }
    }
    sel->mask.clear();
    for (usize i = 0; i < q.size(); ++i) {
        part.volume.set(q[i], val[i]);
        sel->mask.set(q[i], 1);
    }
    for (usize i = 0; i < touched.size(); ++i) {
        *changed += part.volume.get(touched[i]) != before[i];
    }
    return true;
}

void copy_selected(const Model& m, const Part& part, const Selection& sel, Clipboard* out) {
    *out = Clipboard{};
    IBox bounds = IBox::none();
    std::vector<IVec3> pos;
    std::vector<u16> raw;
    for_each_selected(sel.mask, [&](IVec3 p) {
        const u16 v = part.volume.get(p);
        if (v != 0) {
            pos.push_back(p);
            raw.push_back(v);
            bounds.extend(p);
        }
    });
    if (pos.empty()) {
        return;
    }
    std::vector<u32> remap(m.palette.size(), 0); // palette index -> clipboard colour + 1
    for (usize i = 0; i < pos.size(); ++i) {
        u32& slot = remap[raw[i]];
        if (slot == 0) {
            out->colors.push_back(m.palette[raw[i]]);
            slot = static_cast<u32>(out->colors.size());
        }
        out->pos.push_back(pos[i] - bounds.min);
        out->value.push_back(static_cast<u16>(slot - 1));
    }
    out->origin = bounds.min + part.offset;
}

bool paste(Model& m, Part& part, const Clipboard& clip, IVec3 at, Selection* sel, u64* changed,
           std::string* error) {
    *changed = 0;
    for (const IVec3 r : clip.pos) {
        if (!in_model_range(at + r)) {
            *error = std::format("paste: voxels would leave the coordinate range ±{}", kModelCoordLimit);
            return false;
        }
    }
    std::vector<u16> map(clip.colors.size(), 0);
    for (usize i = 0; i < clip.colors.size(); ++i) {
        const PaletteEntry& c = clip.colors[i];
        u32 idx = m.find_color(c.name);
        if (idx != 0) {
            const PaletteEntry& e = m.palette[idx];
            if (e.r != c.r || e.g != c.g || e.b != c.b || e.a != c.a) {
                idx = 0; // same name, other colour: match by colour instead
            }
        }
        if (idx == 0) {
            idx = m.find_or_add_rgba(c.r, c.g, c.b, c.a);
        }
        if (idx == 0) {
            *error = "paste: the target palette is full";
            return false;
        }
        map[i] = static_cast<u16>(idx);
    }
    sel->mask.clear();
    sel->part = part.id;
    for (usize i = 0; i < clip.pos.size(); ++i) {
        const IVec3 p = at + clip.pos[i];
        *changed += part.volume.set(p, map[clip.value[i]]) != map[clip.value[i]];
        sel->mask.set(p, 1);
    }
    return true;
}

} // namespace vf::model

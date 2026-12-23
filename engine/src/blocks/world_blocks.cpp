#include "blocks/world_blocks.h"

#include "blocks/toml_read.h"
#include "voxel/volume.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace vf::blocks {
namespace {

using model::Vec3;

constexpr u32 kMaxQuads = 1u << 20;
constexpr u8 kFaceOfDir[6] = {5, 0, 4, 1, 2, 3}; // Dir -> mesh::Face (+X -X +Y -Y +Z -Z)

Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

// Which sides of the block the boxes cover completely, on the 1/16 grid.
u8 covered_faces(const std::vector<const BoxElement*>& shown) {
    u8 out = 0;
    for (u8 d = 0; d < 6; ++d) {
        const u32 axis = kFaceOfDir[d] >> 1, u = axis == 0 ? 1 : 0, v = axis == 2 ? 1 : 2;
        const f32 side = (kFaceOfDir[d] & 1) == 0 ? 16.0f : 0.0f;
        bool grid[256] = {};
        for (const BoxElement* e : shown) {
            if (e->angles[0] != 0 || e->angles[1] != 0 || e->angles[2] != 0) {
                continue;
            }
            if (side == 0 ? e->from[axis] > 0 : e->to[axis] < 16) {
                continue;
            }
            for (i32 y = 0; y < 16; ++y) {
                for (i32 x = 0; x < 16; ++x) {
                    const f32 px = static_cast<f32>(x), py = static_cast<f32>(y);
                    grid[y * 16 + x] |=
                        e->from[u] <= px && e->to[u] >= px + 1 && e->from[v] <= py && e->to[v] >= py + 1;
                }
            }
        }
        out |= static_cast<u8>(std::all_of(grid, grid + 256, [](bool b) { return b; }) ? 1u << d : 0u);
    }
    return out;
}

bool upright(const BoxElement& e) {
    return e.angles[0] == 0 && e.angles[1] == 0 && e.angles[2] == 0;
}

// Nothing is seen through the box: every side has a picture without holes.
bool is_massive(const BoxElement& e, const BoxModel& model) {
    if (!upright(e)) {
        return false;
    }
    return std::all_of(std::begin(e.faces), std::end(e.faces), [&](const BoxFace& f) {
        const BoxTexture* t = f.on ? model.texture(f.texture) : nullptr;
        return t && t->image && std::all_of(t->image->pixels.begin(), t->image->pixels.end(), [](u32 p) {
                   return p >> 24 == 255;
               });
    });
}

// The face lies inside the other boxes: nobody ever sees it.
bool buried(const BoxElement& e, u8 dir, const std::vector<const BoxElement*>& massive) {
    const usize axis = kFaceOfDir[dir] >> 1, u = axis == 0 ? 1 : 0, v = axis == 2 ? 1 : 2;
    const bool up = (kFaceOfDir[dir] & 1) == 0;
    const f32 at = up ? e.to[axis] : e.from[axis];
    std::vector<const BoxElement*> over;
    std::vector<f32> us{e.from[u], e.to[u]}, vs{e.from[v], e.to[v]};
    for (const BoxElement* b : massive) {
        const bool in_front =
            up ? b->from[axis] <= at && b->to[axis] > at : b->from[axis] < at && b->to[axis] >= at;
        if (b == &e || !in_front || b->from[u] >= e.to[u] || b->to[u] <= e.from[u] || b->from[v] >= e.to[v] ||
            b->to[v] <= e.from[v]) {
            continue;
        }
        over.push_back(b);
        for (const f32 x : {b->from[u], b->to[u]}) {
            us.push_back(std::clamp(x, e.from[u], e.to[u]));
        }
        for (const f32 y : {b->from[v], b->to[v]}) {
            vs.push_back(std::clamp(y, e.from[v], e.to[v]));
        }
    }
    if (over.empty()) {
        return false;
    }
    std::sort(us.begin(), us.end());
    std::sort(vs.begin(), vs.end());
    for (usize i = 1; i < us.size(); ++i) {
        for (usize j = 1; j < vs.size(); ++j) {
            const f32 x = (us[i - 1] + us[i]) / 2, y = (vs[j - 1] + vs[j]) / 2;
            if (us[i] > us[i - 1] && vs[j] > vs[j - 1] &&
                std::none_of(over.begin(), over.end(), [&](const BoxElement* b) {
                    return b->from[u] < x && b->to[u] > x && b->from[v] < y && b->to[v] > y;
                })) {
                return false;
            }
        }
    }
    return true;
}

// The face lies in a side of the block, so a cube behind that side hides it.
bool on_side(const BoxElement& e, u8 dir) {
    const usize axis = kFaceOfDir[dir] >> 1;
    if ((kFaceOfDir[dir] & 1) == 0 ? e.to[axis] != 16 : e.from[axis] != 0) {
        return false;
    }
    for (usize a = 0; a < 3; ++a) {
        if (a != axis && (e.from[a] < 0 || e.to[a] > 16)) {
            return false;
        }
    }
    return true;
}

// The box of an element in blocks; turned ones get the upright box around them.
world::ShapeBox shape_box(const BoxElement& e) {
    const model::Affine turn = element_matrix(e);
    world::ShapeBox b{{1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}};
    for (u32 i = 0; i < 8; ++i) {
        const Vec3 p = turn.point({(i & 1) != 0 ? e.to[0] : e.from[0], (i & 2) != 0 ? e.to[1] : e.from[1],
                                   (i & 4) != 0 ? e.to[2] : e.from[2]});
        for (usize a = 0; a < 3; ++a) {
            b.lo[a] = std::min(b.lo[a], p[a] / 16);
            b.hi[a] = std::max(b.hi[a], p[a] / 16);
        }
    }
    return b;
}

// The rule of the pack in terms of rules.h; the checks of check_shape apply.
bool convert_rule(const world::VoxelRule& in, Rule* out, std::string* error) {
    bool known = false;
    for (u32 k = 0; k <= static_cast<u32>(Rule::Kind::Orient); ++k) {
        if (in.type == rule_name(static_cast<Rule::Kind>(k))) {
            out->kind = static_cast<Rule::Kind>(k);
            known = true;
        }
    }
    if (!known) {
        *error =
            std::format("unknown rule '{}' (connect_sides, stair_corner, in_line, pair, orient)", in.type);
        return false;
    }
    if ((!in.facing.empty() && in.facing != "look" && in.facing != "look_opposite" && in.facing != "face") ||
        (!in.half.empty() && in.half != "hit") || (!in.axis.empty() && in.axis != "face")) {
        *error = "rule orient: 'facing' is look, look_opposite or face, 'half' is hit, 'axis' is face";
        return false;
    }
    out->tags = in.tags;
    out->full_face = in.full_face;
    out->property = in.property;
    out->facing = in.facing;
    out->half = in.half;
    out->axis = in.axis;
    return true;
}

} // namespace

bool WorldBlocks::load(std::span<const world::ContentPack> packs, const world::VoxelRegistry& registry,
                       std::vector<std::string>* errors, const model::ImageFiles* images) {
    const usize errors_before = errors->size();
    *this = WorldBlocks();
    std::map<std::string, BoxModel> models; // by full type name
    for (const world::ContentPack& p : packs) {
        std::string name; // the manifest is valid: the types have been loaded
        if (const toml::parse_result m = toml::parse(p.manifest.text); m) {
            name = m.table()["name"].value_or(std::string());
        }
        for (const world::ContentFile& f : p.models) {
            std::string error;
            BoxModel model;
            if (!parse_box_model(f.text, f.path, &model, &m_warnings, &error, images)) {
                errors->push_back(error);
                continue;
            }
            const usize slash = f.path.find_last_of('/') + 1;
            const std::string type = name + ":" + f.path.substr(slash, f.path.size() - slash - 5);
            if (!registry.find_type(type)) {
                errors->push_back(std::format("{}: there is no voxel type '{}'", f.path, type));
                continue;
            }
            models.emplace(type, std::move(model));
        }
    }

    const u32 states = registry.state_count();
    m_type_of.resize(states);
    m_models.resize(states);
    m_ruled.resize(states / 64 + 1);
    m_collision.build(registry);
    std::vector<world::ShapeBox> boxes;
    std::vector<BoxElement> turned;
    std::vector<const BoxElement*> massive;
    std::map<const model::Image*, i32> pictures;
    for (const world::VoxelType& vt : registry.types()) {
        auto t = std::make_unique<BlockType>();
        t->name = vt.name;
        Shape& s = t->shape;
        for (const world::VoxelProperty& p : vt.properties) {
            s.properties.push_back({p.name, p.values, p.default_index});
        }
        s.tags = vt.behavior.tags;
        s.tag_sides = vt.behavior.tag_sides;
        s.tall = vt.behavior.tall;
        s.interact = vt.behavior.interact;
        for (const world::VoxelRule& r : vt.behavior.rules) {
            Rule rule;
            std::string error;
            if (!convert_rule(r, &rule, &error)) {
                errors->push_back(std::format("{}: {}", vt.name, error));
                continue;
            }
            s.rules.push_back(std::move(rule));
        }
        const auto it = models.find(vt.name);
        const BoxModel* model = it == models.end() ? nullptr : &it->second;
        for (const BoxElement& e : model ? model->elements : std::vector<BoxElement>{}) {
            Element x;
            x.name = e.name;
            x.when = e.when;
            s.elements.push_back(std::move(x)); // for the checks only
        }
        std::string error;
        TomlReader reader(vt.name, &error);
        if (!check_shape(reader, toml::table{}, s)) {
            errors->push_back(error);
            continue;
        }
        bind_rules(t.get());
        bool ruled = false;
        for (const BlockType::BoundRule& r : t->rules) {
            ruled = ruled || r.kind != Rule::Kind::Orient;
        }
        m_has_rules = m_has_rules || ruled;
        const i32 turns = model && !model->turns.empty() ? find_property(s.properties, model->turns) : -1;
        if (model && !model->turns.empty() && turns < 0) {
            errors->push_back(std::format("{}: 'turns' of the model names an unknown property '{}'", vt.name,
                                          model->turns));
            continue;
        }
        t->states.resize(vt.state_count);
        const u32 type_index = static_cast<u32>(m_types.size());
        m_first.push_back(vt.first_state);
        for (u32 i = 0; i < vt.state_count; ++i) {
            const u32 state = vt.first_state + i;
            m_type_of[state] = static_cast<u16>(type_index);
            m_ruled[state >> 6] |= u64{ruled} << (state & 63);
            StateGeometry& g = t->states[i];
            if (!model) {
                g.full_faces = state != 0 && (vt.flags & world::kVoxelFullCube) != 0 ? 0x3F : 0;
                continue;
            }
            std::vector<std::pair<std::string, std::string>> values;
            for (u32 p = 0; p < s.properties.size(); ++p) {
                values.emplace_back(s.properties[p].name,
                                    s.properties[p].values[state_value(s.properties, i, p)]);
            }
            std::vector<const BoxElement*> shown;
            for (const BoxElement& e : model->elements) {
                if (shown_in(e, values)) {
                    shown.push_back(&e);
                }
            }
            if (turns >= 0) {
                turned.clear();
                turned.reserve(shown.size());
                for (const BoxElement*& e : shown) {
                    e = &turned.emplace_back(turned_to(*e, values[static_cast<usize>(turns)].second));
                }
            }
            g.full_faces = covered_faces(shown);
            boxes.clear();
            const bool own = std::any_of(shown.begin(), shown.end(), [](const auto* e) { return e->solid; });
            for (const BoxElement* e : shown) {
                if (e->solid || !own) {
                    boxes.push_back(shape_box(*e));
                }
            }
            m_collision.set_model(state, vt.flags, boxes, static_cast<f32>(model->collision_height) / 16);
            ModelRange& range = m_models[state];
            range = {static_cast<u32>(m_quads.size()), 0, true};
            massive.clear();
            for (const BoxElement* e : shown) {
                if (is_massive(*e, *model)) {
                    massive.push_back(e);
                }
            }
            for (const BoxElement* e : shown) {
                const model::Affine turn = element_matrix(*e);
                const bool turned_box = !upright(*e);
                for (u8 d = 0; d < 6; ++d) {
                    const BoxFace& face = e->faces[d];
                    const FaceFrame f = face_frame(*e, d);
                    const auto flat = [](const Vec3& v) { return v[0] == 0 && v[1] == 0 && v[2] == 0; };
                    if (!face.on || flat(f.right) || flat(f.down) ||
                        (!turned_box && buried(*e, d, massive))) {
                        continue;
                    }
                    WorldQuad q;
                    const Vec3 corner = turn.point(f.corner), right = turn.vector(f.right),
                               down = turn.vector(f.down);
                    for (usize a = 0; a < 3; ++a) {
                        q.corner[a] = corner[a] / 16;
                        q.right[a] = right[a] / 16;
                        q.down[a] = down[a] / 16;
                    }
                    f32 uv[4];
                    face_uv(*e, d, uv);
                    // The picture turned clockwise: its left edge comes to the top.
                    const f32 l = uv[0] / 16, top = uv[1] / 16, r = uv[2] / 16, b = uv[3] / 16;
                    const f32 start[4][2] = {{l, top}, {l, b}, {r, b}, {r, top}};
                    const u32 k = static_cast<u32>(face.rotation / 90) & 3;
                    const f32(&c0)[2] = start[k];
                    const f32(&c1)[2] = start[(k + 3) & 3];
                    const f32(&c2)[2] = start[(k + 1) & 3];
                    for (usize a = 0; a < 2; ++a) {
                        q.uv[a] = c0[a];
                        q.uv_right[a] = c1[a] - c0[a];
                        q.uv_down[a] = c2[a] - c0[a];
                    }
                    const BoxTexture* tex = model->texture(face.texture);
                    if (tex && tex->image) {
                        const auto [p, inserted] =
                            pictures.try_emplace(tex->image.get(), static_cast<i32>(m_pictures.size()));
                        if (inserted) {
                            m_pictures.push_back(tex->image);
                        }
                        q.picture = p->second;
                    }
                    const Vec3 n = cross(q.down, q.right);
                    usize best = 0;
                    for (usize a = 1; a < 3; ++a) {
                        best = std::abs(n[a]) > std::abs(n[best]) + 1e-5f ? a : best;
                    }
                    q.face = static_cast<u8>(best * 2 + (n[best] < 0 ? 1 : 0));
                    q.cull = !turned_box && (face.cull || on_side(*e, d)) ? kFaceOfDir[d] : u8{6};
                    q.side = turned_box ? u8{6} : kFaceOfDir[d];
                    if (m_quads.size() >= kMaxQuads) {
                        errors->push_back(std::format("{}: the models of all states have more than {} faces",
                                                      vt.name, kMaxQuads));
                        return false;
                    }
                    m_quads.push_back(q);
                    ++range.count;
                }
            }
        }
        m_types.push_back(std::move(t));
    }
    return errors->size() == errors_before;
}

Cell WorldBlocks::cell(u32 state) const {
    if (state == 0) {
        return {};
    }
    const u32 t = m_type_of[state];
    return {m_types[t].get(), state - m_first[t]};
}

void WorldBlocks::settle(const world::VoxelWorld& w, const world::ChangeLog& log, world::EditBuffer* out) {
    const auto brick_at = [&](IVec3 chunk) -> const voxel::Brick* {
        const world::Chunk* c = w.resolve(w.find_chunk(chunk));
        const world::ChannelData* d = c ? c->channel(world::kBlocks) : nullptr;
        return d ? d->brick() : nullptr;
    };
    const auto ruled = [&](u32 s) { return (m_ruled[s >> 6] >> (s & 63) & 1) != 0; };
    const auto may_have_rules = [&](IVec3 chunk) {
        const voxel::Brick* b = brick_at(chunk);
        u16 v = 0;
        if (!b || (b->mode() == voxel::Brick::Mode::Uniform && b->uniform_value(&v) && !ruled(v))) {
            return false;
        }
        return b->mode() != voxel::Brick::Mode::Paletted ||
               std::any_of(b->palette().begin(), b->palette().end(), [&](u16 s) { return ruled(s); });
    };
    constexpr IVec3 kSelf{0, 0, 0};
    m_cells.clear();
    log.deliver_where(
        w, u64{1} << world::kBlocks,
        [&](u64 key) {
            const IVec3 c = voxel::brick_from_key(key);
            return may_have_rules(c) || std::any_of(std::begin(kDirVec), std::end(kDirVec),
                                                    [&](IVec3 d) { return may_have_rules(c + d); });
        },
        [&](const world::VoxelChange* changes, u32 n) {
            for (u32 i = 0; i < n; ++i) {
                for (u32 d = 0; d < 7; ++d) {
                    const IVec3 p = changes[i].pos + (d < 6 ? kDirVec[d] : kSelf);
                    u32 s = 0;
                    if (w.get(p, world::kBlocks, &s) && ruled(s)) {
                        m_cells.push_back(p);
                    }
                }
            }
            return true;
        });
    const auto before = [](IVec3 a, IVec3 b) {
        return a.y != b.y ? a.y < b.y : a.z != b.z ? a.z < b.z : a.x < b.x;
    };
    std::sort(m_cells.begin(), m_cells.end(), before);
    m_cells.erase(std::unique(m_cells.begin(), m_cells.end()), m_cells.end());
    for (const IVec3 p : m_cells) {
        u32 s = 0;
        Cell near[6];
        bool loaded = w.get(p, world::kBlocks, &s);
        for (u32 d = 0; d < 6 && loaded; ++d) {
            u32 n = 0;
            const IVec3 q = p + kDirVec[d];
            loaded = w.get(q, world::kBlocks, &n) || !w.in_world(q); // outside of the world is air
            near[d] = cell(n);
        }
        if (!loaded) {
            continue;
        }
        const Cell self = cell(s);
        u32 state = 0;
        const Outcome r = apply_rules(self, near, &state);
        if (r != Outcome::Same) {
            const world::VoxelEdit edit{p, world::kBlocks,
                                        r == Outcome::Remove ? u32{world::kAir} : s - self.state + state};
            out->add(&edit, 1);
        }
    }
}

} // namespace vf::blocks

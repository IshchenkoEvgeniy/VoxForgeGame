#include "model/voxelize.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <set>

namespace vf::model {
namespace {

constexpr i64 kMaxGrid = 1 << 25;         // voxels of one object's box
constexpr usize kMaxCrossings = 1u << 26; // of all rays of one object along one axis
constexpr usize kMaxParts = 256;
constexpr i64 kFixed = 1024; // fixed point of the ray tests: exact, no gaps between triangles

struct D3 {
    f64 v[3];
};

struct Crossing {
    u32 column;
    f32 t;    // along the axis, from the grid's corner
    i32 sign; // +1: the ray enters, -1: it leaves
};

struct Grid {
    IVec3 origin;
    i32 size[3];
    std::vector<u8> votes; // low 4 bits: axes that say inside; high 4 bits: axes without an answer
    std::vector<u8> solid;
    std::vector<f32> best;  // squared distance of the colour sample
    std::vector<u32> color; // packed RGBA, 0 = none yet

    usize index(i32 x, i32 y, i32 z) const {
        return static_cast<usize>(x) +
               static_cast<usize>(size[0]) *
                   (static_cast<usize>(z) + static_cast<usize>(size[2]) * static_cast<usize>(y));
    }
    usize stride(i32 axis) const {
        return axis == 0   ? 1
               : axis == 1 ? static_cast<usize>(size[0]) * static_cast<usize>(size[2])
                           : static_cast<usize>(size[0]);
    }
};

struct Voxelizer {
    const TriMesh& mesh;
    const std::vector<MeshTriangle>& tris;
    std::vector<std::array<D3, 3>> pos; // vertices relative to the grid's corner, voxels
    Grid g;

    // Crossings of the rays along `axis`. The 2D test runs in fixed point with the top-left rule: a
    // ray through a shared edge hits exactly one of the two triangles.
    bool crossings(i32 axis, std::vector<Crossing>* out, std::string* error) {
        out->clear();
        const usize u = static_cast<usize>((axis + 1) % 3), v = static_cast<usize>((axis + 2) % 3);
        const usize a = static_cast<usize>(axis);
        const i32 nu = g.size[u], nv = g.size[v];
        for (usize ti = 0; ti < pos.size(); ++ti) {
            i64 x[3], y[3];
            for (usize k = 0; k < 3; ++k) {
                x[k] = std::llround(pos[ti][k].v[u] * static_cast<f64>(kFixed));
                y[k] = std::llround(pos[ti][k].v[v] * static_cast<f64>(kFixed));
            }
            i64 area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
            if (area == 0) {
                continue; // edge-on: other axes see it
            }
            // The normal along the axis has the sign of the area: a ray going up enters through a
            // face that looks down.
            const i32 sign = area > 0 ? -1 : 1;
            usize i1 = 1, i2 = 2;
            if (area < 0) {
                std::swap(i1, i2);
                area = -area;
            }
            const usize id[3] = {0, i1, i2};
            const auto [xlo, xhi] = std::minmax({x[0], x[1], x[2]});
            const auto [ylo, yhi] = std::minmax({y[0], y[1], y[2]});
            const i32 c0 = std::max<i32>(0, static_cast<i32>((xlo - kFixed / 2) / kFixed));
            const i32 c1 = std::min<i32>(nu - 1, static_cast<i32>(xhi / kFixed));
            const i32 r0 = std::max<i32>(0, static_cast<i32>((ylo - kFixed / 2) / kFixed));
            const i32 r1 = std::min<i32>(nv - 1, static_cast<i32>(yhi / kFixed));
            for (i32 r = r0; r <= r1; ++r) {
                const i64 py = r * kFixed + kFixed / 2;
                for (i32 c = c0; c <= c1; ++c) {
                    const i64 px = c * kFixed + kFixed / 2;
                    i64 w[3];
                    bool in = true;
                    for (usize k = 0; k < 3 && in; ++k) { // w[k]: opposite to vertex id[k]
                        const usize p = id[(k + 1) % 3], q = id[(k + 2) % 3];
                        const i64 dx = x[q] - x[p], dy = y[q] - y[p];
                        w[k] = dx * (py - y[p]) - dy * (px - x[p]);
                        in = w[k] > 0 || (w[k] == 0 && (dy > 0 || (dy == 0 && dx < 0)));
                    }
                    if (!in) {
                        continue;
                    }
                    f64 bary[3];
                    f64 t = 0;
                    for (usize k = 0; k < 3; ++k) {
                        bary[id[k]] = static_cast<f64>(w[k]) / static_cast<f64>(area);
                        t += bary[id[k]] * pos[ti][id[k]].v[a];
                    }
                    const MeshMaterial& m = mesh.materials[tris[ti].material];
                    if (m.cutoff > 0) {
                        const f32 b[3] = {static_cast<f32>(bary[0]), static_cast<f32>(bary[1]),
                                          static_cast<f32>(bary[2])};
                        if (static_cast<f32>(mesh.sample(tris[ti], b) >> 24) < m.cutoff * 255.0f) {
                            continue; // a hole cut out by the texture
                        }
                    }
                    if (out->size() >= kMaxCrossings) {
                        *error = "the mesh is too dense for this size: choose a lower resolution";
                        return false;
                    }
                    out->push_back({static_cast<u32>(c) + static_cast<u32>(nu) * static_cast<u32>(r),
                                    static_cast<f32>(t), sign});
                }
            }
        }
        std::sort(out->begin(), out->end(), [](const Crossing& p, const Crossing& q) {
            return p.column != q.column ? p.column < q.column : p.t != q.t ? p.t < q.t : p.sign > q.sign;
        });
        return true;
    }

    // Votes of one axis. Returns the number of columns the mesh crosses and how many are not closed.
    void vote(i32 axis, const std::vector<Crossing>& list, bool surface, u64* columns, u64* open) {
        const i32 u = (axis + 1) % 3, v = (axis + 2) % 3;
        const usize st = g.stride(axis), su = g.stride(u), sv = g.stride(v);
        const i32 len = g.size[axis];
        for (usize i = 0; i < list.size();) {
            const u32 column = list[i].column;
            const usize base =
                column % static_cast<u32>(g.size[u]) * su + column / static_cast<u32>(g.size[u]) * sv;
            usize e = i;
            i32 sum = 0;
            for (; e < list.size() && list[e].column == column; ++e) {
                sum += list[e].sign;
            }
            const usize n = e - i;
            ++*columns;
            // Consistent faces: count windings, so overlapping bodies stay filled. Faces turned the
            // wrong way: every second crossing leaves.
            const bool winding = sum == 0, valid = winding || n % 2 == 0;
            *open += !winding && n % 2 != 0;
            if (surface) {
                for (usize k = i; k < e; ++k) {
                    // A face between two voxels belongs to the one behind it.
                    const f32 t = list[k].t;
                    i32 c = static_cast<i32>(std::floor(t));
                    c -= static_cast<f32>(c) == t && list[k].sign < 0;
                    if (c >= 0 && c < len) {
                        g.solid[base + st * static_cast<usize>(c)] = 1;
                    }
                }
            }
            if (!valid) {
                for (i32 c = 0; c < len; ++c) {
                    g.votes[base + st * static_cast<usize>(c)] += 16;
                }
            } else {
                i32 depth = 0;
                for (usize k = i; k + 1 < e; ++k) {
                    depth += winding ? list[k].sign : 1;
                    if (winding ? depth == 0 : depth % 2 == 0) {
                        continue;
                    }
                    const f32 t0 = list[k].t, t1 = list[k + 1].t; // centres in (t0, t1]
                    const i32 c0 = std::max(0, static_cast<i32>(std::floor(t0 + 0.5f)));
                    const i32 c1 = std::min(len - 1, static_cast<i32>(std::floor(t1 - 0.5f)));
                    for (i32 c = c0; c <= c1; ++c) {
                        ++g.votes[base + st * static_cast<usize>(c)];
                    }
                    if (c0 > c1) { // thinner than a voxel: keep the voxel it lies in
                        const i32 c = static_cast<i32>(std::floor((t0 + t1) * 0.5f));
                        if (c >= 0 && c < len && n == 2) {
                            g.solid[base + st * static_cast<usize>(c)] = 1;
                        }
                    }
                }
            }
            i = e;
        }
    }

    // Each solid voxel near the surface takes the colour of the closest point of the mesh.
    void paint_surface() {
        for (usize ti = 0; ti < pos.size(); ++ti) {
            const D3 &a = pos[ti][0], &b = pos[ti][1], &c = pos[ti][2];
            f64 ab[3], ac[3], n[3];
            for (usize k = 0; k < 3; ++k) {
                ab[k] = b.v[k] - a.v[k];
                ac[k] = c.v[k] - a.v[k];
            }
            n[0] = ab[1] * ac[2] - ab[2] * ac[1];
            n[1] = ab[2] * ac[0] - ab[0] * ac[2];
            n[2] = ab[0] * ac[1] - ab[1] * ac[0];
            usize d = std::abs(n[0]) >= std::abs(n[1]) ? 0 : 1;
            d = std::abs(n[2]) > std::abs(n[d]) ? 2 : d;
            if (n[d] == 0) {
                continue;
            }
            const usize u = (d + 1) % 3, v = (d + 2) % 3;
            i32 lo[3], hi[3];
            for (usize k = 0; k < 3; ++k) {
                lo[k] = std::max(0, static_cast<i32>(std::floor(std::min({a.v[k], b.v[k], c.v[k]}))) - 1);
                hi[k] = std::min(g.size[k] - 1,
                                 static_cast<i32>(std::floor(std::max({a.v[k], b.v[k], c.v[k]}))) + 1);
            }
            for (i32 q = lo[v]; q <= hi[v]; ++q) {
                for (i32 p = lo[u]; p <= hi[u]; ++p) {
                    // Height of the plane over this cell, then the layers that can be close to it.
                    const f64 du = p + 0.5 - a.v[u], dv = q + 0.5 - a.v[v];
                    const f64 h = a.v[d] - (n[u] * du + n[v] * dv) / n[d];
                    const i32 l0 = std::max(lo[d], static_cast<i32>(std::floor(std::max(h, -4.0))) - 2);
                    const i32 l1 = static_cast<i32>(
                        std::min<f64>(hi[d], std::floor(std::min(h, static_cast<f64>(hi[d]))) + 2));
                    for (i32 l = l0; l <= l1; ++l) {
                        i32 cell[3];
                        cell[d] = l;
                        cell[u] = p;
                        cell[v] = q;
                        const usize i = g.index(cell[0], cell[1], cell[2]);
                        if (!g.solid[i]) {
                            continue;
                        }
                        const D3 centre{{cell[0] + 0.5, cell[1] + 0.5, cell[2] + 0.5}};
                        f32 w[3];
                        const f32 dist = closest(a, b, c, centre, w);
                        if (dist < g.best[i]) {
                            g.best[i] = dist;
                            g.color[i] = mesh.sample(tris[ti], w) | 0xFF000000u;
                        }
                    }
                }
            }
        }
    }

    // Squared distance to the triangle and the weights of its closest point (Ericson, 5.1.5).
    static f32 closest(const D3& a, const D3& b, const D3& c, const D3& p, f32 w[3]) {
        auto dot = [](const D3& x, const D3& y) {
            return x.v[0] * y.v[0] + x.v[1] * y.v[1] + x.v[2] * y.v[2];
        };
        auto sub = [](const D3& x, const D3& y) {
            return D3{{x.v[0] - y.v[0], x.v[1] - y.v[1], x.v[2] - y.v[2]}};
        };
        const D3 ab = sub(b, a), ac = sub(c, a), ap = sub(p, a), bp = sub(p, b), cp = sub(p, c);
        const f64 d1 = dot(ab, ap), d2 = dot(ac, ap), d3 = dot(ab, bp), d4 = dot(ac, bp), d5 = dot(ab, cp),
                  d6 = dot(ac, cp);
        const f64 vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
        f64 u = 0, v = 0; // weights of b and c
        if (d1 <= 0 && d2 <= 0) {
        } else if (d3 >= 0 && d4 <= d3) {
            u = 1;
        } else if (vc <= 0 && d1 >= 0 && d3 <= 0) {
            u = d1 / (d1 - d3);
        } else if (d6 >= 0 && d5 <= d6) {
            v = 1;
        } else if (vb <= 0 && d2 >= 0 && d6 <= 0) {
            v = d2 / (d2 - d6);
        } else if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) {
            v = (d4 - d3) / ((d4 - d3) + (d5 - d6));
            u = 1 - v;
        } else {
            const f64 k = 1.0 / (va + vb + vc);
            u = vb * k;
            v = vc * k;
        }
        w[0] = static_cast<f32>(1 - u - v);
        w[1] = static_cast<f32>(u);
        w[2] = static_cast<f32>(v);
        f64 r = 0;
        for (usize k = 0; k < 3; ++k) {
            const f64 e = ap.v[k] - ab.v[k] * u - ac.v[k] * v;
            r += e * e;
        }
        return static_cast<f32>(r);
    }

    // Inner voxels take the colour of the nearest coloured one (cutting the model open looks right).
    void paint_inside() {
        std::vector<u32> queue, next;
        for (usize i = 0; i < g.solid.size(); ++i) {
            if (g.solid[i] && g.color[i] != 0) {
                queue.push_back(static_cast<u32>(i));
            }
        }
        const u32 sx = static_cast<u32>(g.size[0]), sz = static_cast<u32>(g.size[2]);
        while (!queue.empty()) {
            next.clear();
            for (const u32 i : queue) {
                const u32 x = i % sx, z = i / sx % sz, y = i / sx / sz;
                auto spread = [&](bool inside, u32 j) {
                    if (inside && g.solid[j] && g.color[j] == 0) {
                        g.color[j] = g.color[i];
                        next.push_back(j);
                    }
                };
                spread(x > 0, i - 1);
                spread(x + 1 < sx, i + 1);
                spread(z > 0, i - sx);
                spread(z + 1 < sz, i + sx);
                spread(y > 0, i - sx * sz);
                spread(y + 1 < static_cast<u32>(g.size[1]), i + sx * sz);
            }
            queue.swap(next);
        }
    }

    bool run(VoxelFill fill, bool* is_open, std::string* error) {
        const usize count =
            static_cast<usize>(g.size[0]) * static_cast<usize>(g.size[1]) * static_cast<usize>(g.size[2]);
        g.votes.assign(count, 0);
        g.solid.assign(count, 0);
        std::vector<Crossing> lists[3];
        u64 columns = 0, open = 0;
        for (i32 axis = 0; axis < 3; ++axis) {
            if (!crossings(axis, &lists[axis], error)) {
                return false;
            }
            const std::vector<Crossing>& l = lists[axis];
            for (usize i = 0; i < l.size();) {
                i32 sum = 0;
                usize e = i;
                for (; e < l.size() && l[e].column == l[i].column; ++e) {
                    sum += l[e].sign;
                }
                ++columns;
                open += sum != 0 && (e - i) % 2 != 0;
                i = e;
            }
        }
        *is_open = open * 100 > columns;
        const bool surface = fill == VoxelFill::Surface || (fill == VoxelFill::Auto && *is_open);
        columns = open = 0;
        for (i32 axis = 0; axis < 3; ++axis) {
            vote(axis, lists[axis], surface, &columns, &open);
            lists[axis] = {};
        }
        if (fill != VoxelFill::Surface) {
            for (usize i = 0; i < count; ++i) {
                const u32 inside = g.votes[i] & 15, unknown = g.votes[i] >> 4;
                g.solid[i] |= inside * 2 > 3 - unknown ? 1 : 0;
            }
        }
        g.votes = {};
        g.best.assign(count, 4.0f);
        g.color.assign(count, 0);
        paint_surface();
        paint_inside();
        return true;
    }
};

} // namespace

bool voxelize(const TriMesh& mesh, const VoxelizeDesc& desc, Model* out, VoxelizeStats* stats,
              std::string* error) {
    *stats = {};
    stats->triangles = mesh.triangle_count();
    f64 lo[3] = {1e300, 1e300, 1e300}, hi[3] = {-1e300, -1e300, -1e300};
    auto extend = [](const MeshObject& o, f64* l, f64* h) {
        for (const MeshTriangle& t : o.triangles) {
            for (const MeshVertex& v : t.v) {
                for (usize k = 0; k < 3; ++k) {
                    l[k] = std::min(l[k], v.p[k]);
                    h[k] = std::max(h[k], v.p[k]);
                }
            }
        }
    };
    for (const MeshObject& o : mesh.objects) {
        extend(o, lo, hi);
    }
    const f64 longest = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]});
    if (!(longest > 0)) {
        *error = "the mesh has no size";
        return false;
    }
    const f64 size = desc.voxel_size > 0 ? desc.voxel_size : longest / desc.resolution;
    if (longest / size > kMaxVoxelizeSide) {
        *error = std::format("the model would be {:.0f} voxels long, the limit is {}: use bigger voxels",
                             longest / size, kMaxVoxelizeSide);
        return false;
    }
    f64 shift[3]; // file coordinates / size + shift = model voxels
    for (usize k = 0; k < 3; ++k) {
        // By resolution the model starts exactly on a voxel; by voxel size it stays where it is.
        const f64 at = lo[k] / size;
        shift[k] = desc.voxel_size > 0 ? 0.0 : std::round(at) - at;
        if (std::abs(at) + kMaxVoxelizeSide * 2 > kModelCoordLimit) {
            *error = "the model lies too far from the origin for this voxel size";
            return false;
        }
    }

    *out = Model{};
    out->name = mesh.name.empty() ? "import" : mesh.name;
    out->voxel_size = static_cast<f32>(size);
    out->palette.push_back({0, 0, 0, 0, Material::Diffuse, 0.8f, 0.0f, ""});

    // One group of triangles per part.
    const bool split = desc.split && mesh.objects.size() <= kMaxParts;
    std::vector<MeshObject> joined;
    if (!split) {
        joined.push_back({"body", {}});
        for (const MeshObject& o : mesh.objects) {
            joined[0].triangles.insert(joined[0].triangles.end(), o.triangles.begin(), o.triangles.end());
        }
    }
    struct Colored {
        IBox box;
        std::vector<u32> pixels; // 0 = empty
    };
    std::vector<Colored> parts;
    std::vector<u32> used; // colours of all solid voxels, for one palette
    std::set<std::string> names;
    for (const MeshObject& o : split ? mesh.objects : joined) {
        Voxelizer vx{mesh, o.triangles, {}, {}};
        f64 l[3] = {1e300, 1e300, 1e300}, h[3] = {-1e300, -1e300, -1e300};
        extend(o, l, h);
        i32 origin[3];
        i64 volume = 1;
        for (usize k = 0; k < 3; ++k) {
            origin[k] = static_cast<i32>(std::floor(l[k] / size + shift[k])) - 1;
            vx.g.size[k] = static_cast<i32>(std::ceil(h[k] / size + shift[k])) + 1 - origin[k];
            volume *= vx.g.size[k];
        }
        if (volume > kMaxGrid) {
            *error = std::format("object '{}' needs a grid of {} voxels, the limit is {}: use bigger voxels",
                                 o.name, volume, kMaxGrid);
            return false;
        }
        vx.g.origin = {origin[0], origin[1], origin[2]};
        vx.pos.resize(o.triangles.size());
        for (usize i = 0; i < o.triangles.size(); ++i) {
            for (usize c = 0; c < 3; ++c) {
                for (usize k = 0; k < 3; ++k) {
                    // Rounded to the same grid as the ray tests: 3.0000001 is the face at 3.
                    const f64 x = o.triangles[i].v[c].p[k] / size + shift[k] - origin[k];
                    vx.pos[i][c].v[k] = std::round(x * static_cast<f64>(kFixed)) / static_cast<f64>(kFixed);
                }
            }
        }
        bool open = false;
        if (!vx.run(desc.fill, &open, error)) {
            return false;
        }
        stats->open_objects += open;
        Colored part;
        part.box = {vx.g.origin, vx.g.origin + IVec3{vx.g.size[0] - 1, vx.g.size[1] - 1, vx.g.size[2] - 1}};
        u64 voxels = 0;
        for (usize i = 0; i < vx.g.solid.size(); ++i) {
            if (vx.g.solid[i]) {
                // A thin sliver may lie further from the surface samples than they reach.
                vx.g.color[i] = vx.g.color[i] != 0 ? vx.g.color[i] : 0xFF808080u;
                used.push_back(vx.g.color[i]);
                ++voxels;
            } else {
                vx.g.color[i] = 0;
            }
        }
        if (voxels == 0) {
            ++stats->empty_objects;
            continue;
        }
        stats->voxels += voxels;
        part.pixels = std::move(vx.g.color);
        parts.push_back(std::move(part));
        Part p;
        p.id = out->next_part_id++;
        p.name = o.name.empty() ? "part" : o.name;
        for (u32 k = 1; !names.insert(p.name).second; ++k) {
            p.name = std::format("{}.{:03}", o.name.empty() ? "part" : o.name, k);
        }
        out->parts.push_back(std::move(p));
    }
    if (parts.empty()) {
        *error = "nothing is left at this size: use smaller voxels";
        return false;
    }
    std::vector<u16> index;
    if (!quantize_to_palette(*out, used, std::max(1u, desc.max_colors), &index, error)) {
        return false;
    }
    usize next = 0;
    for (usize i = 0; i < parts.size(); ++i) {
        const Colored& c = parts[i];
        std::vector<u16> voxels(c.pixels.size());
        for (usize k = 0; k < voxels.size(); ++k) {
            voxels[k] = c.pixels[k] != 0 ? index[next++] : u16{0};
        }
        const IVec3 s = c.box.size();
        out->parts[i].volume.apply_box(c.box, false, [&](IVec3 p, u16) {
            const IVec3 q = p - c.box.min;
            return voxels[static_cast<usize>(q.x) +
                          static_cast<usize>(s.x) *
                              (static_cast<usize>(q.z) + static_cast<usize>(s.z) * static_cast<usize>(q.y))];
        });
        out->parts[i].volume.compact();
    }
    return true;
}

} // namespace vf::model

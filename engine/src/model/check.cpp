#include "model/check.h"

#include "model/model.h"
#include "model/rig.h"
#include "voxel/brick.h"

#include <algorithm>

namespace vf::model {
namespace {

// Are both parts visible at rest or at some frame of a clip? Visibility only changes at its keys.
bool shown_together(const Model& m, const Part& a, const Part& b) {
    if (a.visible && b.visible) {
        return true;
    }
    for (const Clip& c : m.rig.clips) {
        for (const VisibleTrack& t : c.visible) {
            if (t.part != a.id && t.part != b.id) {
                continue;
            }
            for (const VisibleKey& k : t.keys) {
                const f32 f = static_cast<f32>(k.frame);
                if (part_visible(a, &c, f) && part_visible(b, &c, f)) {
                    return true;
                }
            }
        }
    }
    return false;
}

} // namespace

std::vector<Overlap> find_overlaps(const Model& m) {
    constexpr IVec3 kDirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    std::vector<Overlap> out;
    for (usize i = 0; i < m.parts.size(); ++i) {
        for (usize j = i + 1; j < m.parts.size(); ++j) {
            const Part &a = m.parts[i], &b = m.parts[j];
            const voxel::Volume &va = a.shown(), &vb = b.shown();
            if (va.count() == 0 || vb.count() == 0 || !shown_together(m, a, b)) {
                continue;
            }
            IBox box = va.bounds(), other = vb.bounds();
            box = {max3(box.min + a.offset, other.min + b.offset),
                   min3(box.max + a.offset, other.max + b.offset)};
            if (box.empty()) {
                continue;
            }
            Overlap o{a.id, b.id};
            // Only where part a has bricks (its own coordinates).
            const IVec3 lo = box.min - a.offset, hi = box.max - a.offset;
            const IVec3 b0 = voxel::brick_of(lo), b1 = voxel::brick_of(hi);
            for (i32 by = b0.y; by <= b1.y; ++by) {
                for (i32 bz = b0.z; bz <= b1.z; ++bz) {
                    for (i32 bx = b0.x; bx <= b1.x; ++bx) {
                        if (!va.find_brick({bx, by, bz})) {
                            continue;
                        }
                        const IVec3 org{bx * voxel::kBrickSize, by * voxel::kBrickSize,
                                        bz * voxel::kBrickSize};
                        const IVec3 v0 = max3(org, lo);
                        const IVec3 v1 = min3(org + IVec3{31, 31, 31}, hi);
                        for (i32 y = v0.y; y <= v1.y; ++y) {
                            for (i32 z = v0.z; z <= v1.z; ++z) {
                                for (i32 x = v0.x; x <= v1.x; ++x) {
                                    const IVec3 at = IVec3{x, y, z} + a.offset;
                                    const u16 ca = va.get({x, y, z}),
                                              cb = ca != 0 ? vb.get(at - b.offset) : u16{0};
                                    if (cb == 0 || ca == cb) {
                                        continue;
                                    }
                                    const bool seen = std::any_of(kDirs, kDirs + 6, [&](IVec3 d) {
                                        // A face of both, not covered by any visible part.
                                        return va.get(at + d - a.offset) == 0 &&
                                               vb.get(at + d - b.offset) == 0 &&
                                               std::none_of(m.parts.begin(), m.parts.end(),
                                                            [&](const Part& p) {
                                                                return p.visible &&
                                                                       p.shown().get(at + d - p.offset) != 0;
                                                            });
                                    });
                                    if (seen) {
                                        if (o.voxels == 0) {
                                            o.sample = at;
                                        }
                                        ++o.voxels;
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (o.voxels != 0) {
                out.push_back(o);
            }
        }
    }
    return out;
}

} // namespace vf::model

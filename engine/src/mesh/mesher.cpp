#include "mesh/mesher.h"

#include "voxel/brick.h"
#include "voxel/volume.h"

#include <bit>
#include <cstring>

namespace vf::mesh {
namespace {

constexpr u64 kInterior = 0xFFFFFFFFull; // bits 0..31 after dropping the padding bit 0

// Colour of the voxel behind a face cell: layer = coordinate along the face axis, (u, v) the
// tangents (see Face). All in interior coordinates 0..31.
template <u32 Axis> u16 color_at(const u16* vox, u32 layer, u32 u, u32 v) {
    if constexpr (Axis == 0) { // x = layer, y = u, z = v
        return vox[padded_index(layer + 1, u + 1, v + 1)];
    } else if constexpr (Axis == 1) { // y = layer, x = u, z = v
        return vox[padded_index(u + 1, layer + 1, v + 1)];
    } else { // z = layer, x = u, y = v
        return vox[padded_index(u + 1, v + 1, layer + 1)];
    }
}

template <u32 Axis> Quad quad_at(u32 layer, u32 u, u32 v, u32 w, u32 h, u32 face, u16 color) {
    if constexpr (Axis == 0) {
        return make_quad(layer, u, v, w, h, face, color);
    } else if constexpr (Axis == 1) {
        return make_quad(u, layer, v, w, h, face, color);
    } else {
        return make_quad(u, v, layer, w, h, face, color);
    }
}

// Greedy merge of the 32 face planes of one direction: rectangles of equal colour.
template <u32 Axis> void merge_planes(const u16* vox, u32* planes, u32 face, std::vector<Quad>& out) {
    for (u32 layer = 0; layer < 32; ++layer) {
        u32* rows = planes + layer * 32;
        for (u32 v = 0; v < 32; ++v) {
            while (rows[v] != 0) {
                const u32 u0 = static_cast<u32>(std::countr_zero(rows[v]));
                const u16 color = color_at<Axis>(vox, layer, u0, v);
                u32 w = 1;
                while (u0 + w < 32 && ((rows[v] >> (u0 + w)) & 1u) != 0 &&
                       color_at<Axis>(vox, layer, u0 + w, v) == color) {
                    ++w;
                }
                const u32 mask = static_cast<u32>(((u64{1} << w) - 1) << u0);
                rows[v] &= ~mask;
                u32 h = 1;
                for (; v + h < 32; ++h) {
                    if ((rows[v + h] & mask) != mask) {
                        break;
                    }
                    bool same = true;
                    for (u32 k = 0; k < w && same; ++k) {
                        same = color_at<Axis>(vox, layer, u0 + k, v + h) == color;
                    }
                    if (!same) {
                        break;
                    }
                    rows[v + h] &= ~mask;
                }
                out.push_back(quad_at<Axis>(layer, u0, v, w, h, face, color));
            }
        }
    }
}

} // namespace

void gather(const voxel::Volume& volume, IVec3 brick, Scratch* s) {
    // The 27 bricks around (absent = empty), looked up once.
    const voxel::Brick* around[27];
    for (i32 dy = -1; dy <= 1; ++dy) {
        for (i32 dz = -1; dz <= 1; ++dz) {
            for (i32 dx = -1; dx <= 1; ++dx) {
                around[(dy + 1) * 9 + (dz + 1) * 3 + (dx + 1)] = volume.find_brick(brick + IVec3{dx, dy, dz});
            }
        }
    }
    gather(around, s);
}

void gather(const voxel::Brick* const (&around)[27], Scratch* s) {
    u16* vox = s->voxels;
    // Interior: one bulk decode, copied row by row (both layouts are X, then Z, then Y).
    if (const voxel::Brick* center = around[13]) {
        center->decode(s->brick);
        for (u32 y = 0; y < 32; ++y) {
            for (u32 z = 0; z < 32; ++z) {
                std::memcpy(vox + padded_index(1, y + 1, z + 1), s->brick + voxel::local_index(0, y, z),
                            32 * sizeof(u16));
            }
        }
    } else {
        for (u32 y = 0; y < 32; ++y) {
            for (u32 z = 0; z < 32; ++z) {
                std::memset(vox + padded_index(1, y + 1, z + 1), 0, 32 * sizeof(u16));
            }
        }
    }
    // Border: the 6536 cells of the 1-voxel shell, from the neighbours.
    auto cell = [&](u32 px, u32 py, u32 pz) {
        // padded 0 -> neighbour -1 at local 31; 1..32 -> centre 0..31; 33 -> neighbour +1 at local 0
        const u32 bx = px == 0    ? 0
                       : px == 33 ? 2
                                  : 1,
                  by = py == 0    ? 0
                       : py == 33 ? 2
                                  : 1,
                  bz = pz == 0    ? 0
                       : pz == 33 ? 2
                                  : 1;
        const voxel::Brick* b = around[by * 9 + bz * 3 + bx];
        vox[padded_index(px, py, pz)] =
            b ? b->get(voxel::local_index((px + 31) & 31, (py + 31) & 31, (pz + 31) & 31)) : u16{0};
    };
    for (u32 py = 0; py < kPadded; ++py) {
        const bool y_edge = py == 0 || py == 33;
        for (u32 pz = 0; pz < kPadded; ++pz) {
            if (y_edge || pz == 0 || pz == 33) {
                for (u32 px = 0; px < kPadded; ++px) {
                    cell(px, py, pz);
                }
            } else {
                cell(0, py, pz);
                cell(33, py, pz);
            }
        }
    }
}

void mesh_brick(Scratch* s, BrickMesh* out, const u64* glass) {
    out->quads.clear();
    std::memset(out->occupancy, 0, sizeof(out->occupancy));

    // Opacity rows along X (34 bits each, [y][z]) and the occupancy bits for AO.
    const u16* vox = s->voxels;
    u64* rows = s->rows;
    bool any_glass = false;
    for (u32 yz = 0, i = 0; yz < kPadded * kPadded; ++yz, i += kPadded) {
        u64 row = 0;
        const u16* p = vox + i;
        for (u32 x = 0; x < kPadded; ++x) {
            row |= static_cast<u64>(p[x] != 0) << x;
        }
        rows[yz] = row;
        if (glass) {
            for (u64 bits = row; bits != 0;) { // runs of one colour are looked up once
                const u32 x = static_cast<u32>(std::countr_zero(bits));
                u32 end = x + 1;
                while (end < kPadded && p[end] == p[x]) {
                    ++end;
                }
                const u64 run = (u64{1} << end) - (u64{1} << x);
                if ((glass[p[x] >> 6] >> (p[x] & 63) & 1) != 0) {
                    row &= ~run;
                    any_glass = true;
                }
                bits &= ~run;
            }
            s->solid[yz] = row;
        }
        if (row != 0) { // 34 bits at bit offset i: spans up to 3 words
            const u32 word = i >> 5, shift = i & 31;
            const u64 lo = row << shift;
            out->occupancy[word] |= static_cast<u32>(lo);
            out->occupancy[word + 1] |= static_cast<u32>(lo >> 32);
            if (shift > 30 && word + 2 < kOccupancyWords) {
                out->occupancy[word + 2] |= static_cast<u32>(row >> (64 - shift));
            }
        }
    }
    const u64* solid = any_glass ? s->solid : rows;
    auto row_at = [&](u32 py, u32 pz) { return rows[py * kPadded + pz]; };
    auto solid_at = [&](u32 py, u32 pz) { return solid[py * kPadded + pz]; };
    // Faces of the row c (its opaque voxels o) against the neighbour row n (opaque: no).
    auto exposed = [](u64 c, u64 o, u64 n, u64 no) { return (o & ~no) | (c & ~o & ~n); };

    for (u32 face = 0; face < 6; ++face) {
        const bool positive = (face & 1u) == 0;
        const u32 axis = face >> 1;
        u32* planes = s->planes;
        std::memset(planes, 0, sizeof(s->planes));
        for (u32 py = 1; py <= 32; ++py) {
            for (u32 pz = 1; pz <= 32; ++pz) {
                const u64 c = row_at(py, pz);
                if (c == 0) {
                    continue;
                }
                const u64 o = solid_at(py, pz);
                if (axis == 0) {
                    // Faces along the row: bits = layer x; scattered to plane x, row v = z, bit u = y.
                    const u64 f = positive ? exposed(c, o, c >> 1, o >> 1) : exposed(c, o, c << 1, o << 1);
                    for (u64 bits = (f >> 1) & kInterior; bits != 0; bits &= bits - 1) {
                        const u32 x = static_cast<u32>(std::countr_zero(bits));
                        planes[x * 32 + (pz - 1)] |= 1u << (py - 1);
                    }
                } else if (axis == 1) {
                    // Compared with the row above/below: plane y, row v = z, bits u = x.
                    const u32 ny = positive ? py + 1 : py - 1;
                    const u64 f = exposed(c, o, row_at(ny, pz), solid_at(ny, pz));
                    planes[(py - 1) * 32 + (pz - 1)] = static_cast<u32>((f >> 1) & kInterior);
                } else {
                    // Compared with the row in front/behind: plane z, row v = y, bits u = x.
                    const u32 nz = positive ? pz + 1 : pz - 1;
                    const u64 f = exposed(c, o, row_at(py, nz), solid_at(py, nz));
                    planes[(pz - 1) * 32 + (py - 1)] = static_cast<u32>((f >> 1) & kInterior);
                }
            }
        }
        out->face_start[face] = static_cast<u32>(out->quads.size());
        if (axis == 0) {
            merge_planes<0>(vox, planes, face, out->quads);
        } else if (axis == 1) {
            merge_planes<1>(vox, planes, face, out->quads);
        } else {
            merge_planes<2>(vox, planes, face, out->quads);
        }
        out->face_count[face] = static_cast<u32>(out->quads.size()) - out->face_start[face];
    }
}

void find_passages(const Scratch& s, u8 (&open)[6]) {
    u32 air[32 * 32], seen[32 * 32] = {}; // [y][z]: bits over x
    u32 any = 0, all = ~0u;
    for (u32 y = 0; y < 32; ++y) {
        for (u32 z = 0; z < 32; ++z) {
            const u32 a = ~static_cast<u32>(s.solid[(y + 1) * kPadded + z + 1] >> 1);
            air[y * 32 + z] = a;
            any |= a;
            all &= a;
        }
    }
    std::memset(open, all == ~0u ? 0x3F : 0, sizeof(open));
    if (any == 0 || all == ~0u) {
        return;
    }
    struct Part {
        u16 row;
        u32 bits;
    };
    std::vector<Part> stack;
    for (u32 start = 0; start < 32 * 32; ++start) {
        const u32 sy = start >> 5, sz = start & 31;
        const bool edge = sy == 0 || sy == 31 || sz == 0 || sz == 31;
        for (;;) { // every open space that touches a face
            const u32 seeds = air[start] & ~seen[start] & (edge ? ~0u : 0x80000001u);
            if (seeds == 0) {
                break;
            }
            u8 faces = 0;
            stack.push_back({static_cast<u16>(start), seeds & (~seeds + 1)});
            while (!stack.empty()) {
                const Part p = stack.back();
                stack.pop_back();
                const u32 a = air[p.row];
                u32 bits = p.bits & ~seen[p.row];
                if (bits == 0) {
                    continue;
                }
                for (u32 before = 0; before != bits;) {
                    before = bits;
                    bits |= (bits << 1 | bits >> 1) & a;
                }
                seen[p.row] |= bits;
                const u32 y = p.row >> 5u, z = p.row & 31u;
                faces |= static_cast<u8>((bits >> 31) << kPosX | (bits & 1) << kNegX);
                const auto go = [&](bool inside, u32 row, u32 face) {
                    if (!inside) {
                        faces |= static_cast<u8>(1u << face);
                    } else if (const u32 next = bits & air[row] & ~seen[row]; next != 0) {
                        stack.push_back({static_cast<u16>(row), next});
                    }
                };
                go(y < 31, p.row + 32u, kPosY);
                go(y > 0, p.row - 32u, kNegY);
                go(z < 31, p.row + 1u, kPosZ);
                go(z > 0, p.row - 1u, kNegZ);
            }
            for (u32 f = 0; f < 6; ++f) {
                open[f] |= (faces >> f & 1) != 0 ? faces : u8{0};
            }
        }
    }
}

} // namespace vf::mesh

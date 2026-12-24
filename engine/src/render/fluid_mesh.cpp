#include "render/fluid_mesh.h"

#include "world/voxel_registry.h"

#include <algorithm>

namespace vf::render {
namespace {

constexpr u32 kFlat = kFluidSurface * 0x1111u;
constexpr i32 kStep[6] = {1, -1, 34 * 34, -34 * 34, 34, -34}; // mesh::Face

} // namespace

std::vector<FluidLook> fluid_looks(const world::VoxelRegistry& registry) {
    std::vector<FluidLook> out(registry.state_count());
    u8 number = 0;
    for (const world::VoxelType& t : registry.types()) {
        if ((t.flags & world::kVoxelFluid) == 0 || number == 255) {
            continue;
        }
        ++number;
        for (u32 i = 0; i < t.state_count; ++i) {
            FluidLook& l = out[t.first_state + i];
            l.fluid = number;
            l.source = t.flow.reach == 0 || i == 0;
            const f32 h = world::fluid_height(registry, t.first_state + i, false);
            l.height = h >= 1 ? kFluidFull : static_cast<u8>(h * 16);
        }
    }
    return out;
}

void mesh_fluids(u16* vox, const std::vector<FluidLook>& looks, const u64* glass,
                 std::vector<mesh::Quad>* out) {
    const auto look = [&](i32 at) { return looks[vox[at]]; };
    const auto hides = [&](i32 at) {
        const u16 v = vox[at];
        return v != 0 && (glass[v >> 6] >> (v & 63) & 1) == 0;
    };
    // The corner towards -x and -z of the cell at `at`.
    const auto corner = [&](i32 at, u8 fluid) -> u32 {
        u32 sum = 0, weight = 0;
        for (const i32 c : {at, at - 1, at - 34, at - 35}) {
            const FluidLook l = look(c);
            if (l.fluid == fluid) {
                if (l.height == kFluidFull || look(c + kStep[mesh::kPosY]).fluid == fluid) {
                    return kFluidFull;
                }
                const u32 w = l.source ? 10 : 1; // standing water stays flat up to its edge
                sum += l.height * w;
                weight += w;
            } else if (!hides(c)) {
                ++weight;
            }
        }
        return std::max(1u, (sum + weight / 2) / std::max(weight, 1u));
    };
    u32 flat[32][32]; // the state of a flat top that is not in a face yet
    for (u32 y = 1; y <= 32; ++y) {
        bool tops = false;
        for (u32 z = 1; z <= 32; ++z) {
            for (u32 x = 1; x <= 32; ++x) {
                const i32 at = static_cast<i32>(x + 34 * (z + 34 * y));
                flat[z - 1][x - 1] = 0;
                const FluidLook self = look(at);
                if (self.fluid == 0) {
                    continue;
                }
                const bool covered = look(at + kStep[mesh::kPosY]).fluid == self.fluid;
                u32 heights = 0xFFFF;
                if (!covered) {
                    heights = corner(at, self.fluid) | corner(at + 1, self.fluid) << 4 |
                              corner(at + 34, self.fluid) << 8 | corner(at + 35, self.fluid) << 12;
                }
                const u32 state = vox[at];
                for (u32 f = 0; f < 6; ++f) {
                    const i32 n = at + kStep[f];
                    if (look(n).fluid == self.fluid) {
                        continue;
                    }
                    if (f == mesh::kPosY) {
                        if (heights == kFlat) {
                            flat[z - 1][x - 1] = state;
                            tops = true;
                            continue;
                        }
                        if (heights == 0xFFFF && hides(n)) {
                            continue;
                        }
                    } else if (hides(n)) {
                        continue;
                    }
                    mesh::Quad q = mesh::make_quad(x - 1, y - 1, z - 1, 1, 1, f, state);
                    q.b |= heights << 16;
                    out->push_back(q);
                }
            }
        }
        for (u32 z = 0; tops && z < 32; ++z) {
            for (u32 x = 0; x < 32; ++x) {
                const u32 state = flat[z][x];
                if (state == 0) {
                    continue;
                }
                u32 w = 1, h = 1;
                while (x + w < 32 && flat[z][x + w] == state) {
                    ++w;
                }
                const auto same = [&](u32 row) {
                    return std::all_of(flat[row] + x, flat[row] + x + w, [&](u32 v) { return v == state; });
                };
                while (z + h < 32 && same(z + h)) {
                    ++h;
                }
                for (u32 i = 0; i < h; ++i) {
                    std::fill_n(flat[z + i] + x, w, 0u);
                }
                mesh::Quad q = mesh::make_quad(x, y - 1, z, w, h, mesh::kPosY, state);
                q.b |= kFlat << 16;
                out->push_back(q);
            }
        }
    }
    // The padding as well: blocks at the edge show their faces through the water of the next chunk.
    for (u32 i = 0; i < mesh::kPaddedVolume; ++i) {
        vox[i] = looks[vox[i]].fluid != 0 ? u16{0} : vox[i];
    }
}

} // namespace vf::render

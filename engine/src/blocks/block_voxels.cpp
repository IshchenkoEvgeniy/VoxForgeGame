#include "blocks/block_voxels.h"

#include "blocks/world_blocks.h"
#include "world/voxel_registry.h"

#include <algorithm>
#include <cmath>

namespace vf::blocks {
namespace {

constexpr i32 kSide = 16;

u32 pixel(const model::Image& img, f32 u, f32 v) {
    const auto at = [](f32 t, i32 size) {
        return std::clamp(static_cast<i32>(std::floor(t * static_cast<f32>(size))), 0, size - 1);
    };
    return img.at(at(u, img.width), at(v, img.height));
}

} // namespace

model::Model block_voxels(const world::VoxelType& type, const WorldBlocks& blocks,
                          std::map<std::string, model::Image>* images) {
    model::Model m;
    m.name = type.name;
    m.voxel_size = 1.0f / static_cast<f32>(kSide);
    m.palette.resize(1);
    model::Part& part = m.parts.emplace_back();
    part.id = m.next_part_id++;
    part.name = "block";
    part.offset = {-kSide / 2, 0, -kSide / 2};
    const u32 flat = model::pack_rgba(type.look.color[0], type.look.color[1], type.look.color[2], 255);
    const auto put = [&](IVec3 at, u32 rgba) {
        if (rgba >> 24 < 128) {
            return; // see-through
        }
        const u32 c = m.find_or_add_rgba(static_cast<u8>(rgba & 255), static_cast<u8>(rgba >> 8 & 255),
                                         static_cast<u8>(rgba >> 16 & 255), 255);
        part.volume.set(at, static_cast<u16>(c));
    };

    if (blocks.has_model(type.default_state)) {
        for (const WorldQuad& q : blocks.quads(type.default_state)) {
            const model::Image* img =
                q.picture < 0 ? nullptr : blocks.pictures()[static_cast<usize>(q.picture)].get();
            const f32 w = std::hypot(q.right[0], q.right[1], q.right[2]),
                      h = std::hypot(q.down[0], q.down[1], q.down[2]);
            if (w <= 0 || h <= 0) {
                continue;
            }
            // down x right points into the block: half a voxel deep lies the one the face belongs to.
            const f32 n[3] = {(q.down[1] * q.right[2] - q.down[2] * q.right[1]) / (w * h),
                              (q.down[2] * q.right[0] - q.down[0] * q.right[2]) / (w * h),
                              (q.down[0] * q.right[1] - q.down[1] * q.right[0]) / (w * h)};
            constexpr f32 kStep = 0.5f / static_cast<f32>(kSide); // half a voxel, for turned faces
            const i32 cols = std::max(1, static_cast<i32>(std::ceil(w / kStep - 0.01f))),
                      rows = std::max(1, static_cast<i32>(std::ceil(h / kStep - 0.01f)));
            for (i32 y = 0; y < rows; ++y) {
                for (i32 x = 0; x < cols; ++x) {
                    const f32 s = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(cols),
                              t = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(rows);
                    const auto cell = [&](usize i) {
                        const f32 p = q.corner[i] + q.right[i] * s + q.down[i] * t + n[i] * kStep * 0.5f;
                        return static_cast<i32>(std::floor(p * static_cast<f32>(kSide)));
                    };
                    put({cell(0), cell(1), cell(2)},
                        img ? pixel(*img, q.uv[0] + q.uv_right[0] * s + q.uv_down[0] * t,
                                    q.uv[1] + q.uv_right[1] * s + q.uv_down[1] * t)
                            : flat);
                }
            }
        }
        return m;
    }
    // A cube: the sides first, so the edges of the top belong to the top.
    for (const u32 face : {0u, 1u, 4u, 5u, 3u, 2u}) {
        const model::Image* img = nullptr;
        if (!type.look.textures[face].empty()) {
            const std::string& path = type.look.textures[face].front();
            const auto [it, fresh] = images->try_emplace(path);
            std::string error;
            if (fresh && !model::load_image(path, &it->second, &error)) {
                it->second = {}; // the renderer warns about it
            }
            img = it->second.pixels.empty() ? nullptr : &it->second;
        }
        for (i32 v = 0; v < kSide; ++v) {
            for (i32 u = 0; u < kSide; ++u) {
                constexpr i32 kLast = kSide - 1;
                const IVec3 at = face == 0   ? IVec3{kLast, kLast - v, kLast - u}
                                 : face == 1 ? IVec3{0, kLast - v, u}
                                 : face == 2 ? IVec3{u, kLast, v}
                                 : face == 3 ? IVec3{u, 0, kLast - v}
                                 : face == 4 ? IVec3{u, kLast - v, kLast}
                                             : IVec3{kLast - u, kLast - v, 0};
                put(at, img ? pixel(*img, (static_cast<f32>(u) + 0.5f) / kSide,
                                    (static_cast<f32>(v) + 0.5f) / kSide)
                            : flat);
            }
        }
    }
    return m;
}

} // namespace vf::blocks

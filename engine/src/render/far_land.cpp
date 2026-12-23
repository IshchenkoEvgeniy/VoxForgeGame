#include "render/far_land.h"

#include "vf/vf_api.h"

#include "core/log.h"
#include "core/profiler.h"
#include "jobs/pool.h"
#include "platform/platform.h"
#include "render/occlusion.h"
#include "render/world_meshes.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vf::render {
namespace {

constexpr i32 kChunk = 32;
constexpr f32 kDetail = 2.0f;        // a tile nearer than this many of its sides is split
constexpr f32 kFineDetail = 3.0f;    // into the finest ones: up to 768 m
constexpr u32 kPageWords = 4u << 20; // 16 MB
constexpr u32 kMaxPages = 12;
constexpr u32 kMaxTiles = 1024; // drawn at once
constexpr u64 kForget = 240;    // frames a tile stays without being drawn
constexpr usize kMaxSpans = 16384;

i32 floor_div(i32 a, i32 b) {
    return a >= 0 ? a / b : -((b - 1 - a) / b);
}

u32 blend(u32 a, u32 b, u32 part) { // part of 255
    u32 out = 0;
    for (u32 s = 0; s < 24; s += 8) {
        out |= (((a >> s & 255) * (255 - part) + (b >> s & 255) * part) / 255) << s;
    }
    return out;
}

} // namespace

void FarLand::shutdown(const Gpu& gpu) {
    drop_builds();
    for (auto& p : m_pages) {
        p->buffer.destroy(gpu);
    }
    m_pages.clear();
    for (HostBuffer& b : m_slots) {
        b.destroy(gpu);
    }
    m_tiles.clear();
}

void FarLand::drop_builds() {
    for (const auto& [key, b] : m_builds) {
        m_pool->wait(b->handle);
    }
    m_builds.clear();
}

void FarLand::clear(u64 frame) {
    drop_builds();
    for (auto& [key, t] : m_tiles) {
        if (t.quads != 0) {
            m_pages[t.page]->alloc.free_later(t.base, t.quads * 3, frame);
        }
    }
    m_tiles.clear();
    m_spans.clear();
    m_mask_revision = ~0ull;
    m_full = false;
}

// Adds what should be drawn of a tile to m_draw. False: it cannot be drawn yet, the caller shows something
// coarser. What is missing goes to m_wanted.
bool FarLand::visit(i32 level, i32 x, i32 z, f32 distance, u64 frame) {
    const f32 size = static_cast<f32>((kStep << level) * kCells);
    const f32 x0 = static_cast<f32>(x) * size, z0 = static_cast<f32>(z) * size;
    const f32 dx = std::max({x0 - m_eye[0], m_eye[0] - x0 - size, 0.0f});
    const f32 dz = std::max({z0 - m_eye[1], m_eye[1] - z0 - size, 0.0f});
    const f32 away = std::sqrt(dx * dx + dz * dz);
    if (away > distance) {
        return true;
    }
    const u64 key = key_of(level, x, z);
    const auto known = m_tiles.find(key);
    const bool ready = known != m_tiles.end();
    if (ready) {
        known->second.used = frame;
    } else {
        m_wanted.push_back({key, level, x, z, away});
    }
    if (level > 0 && away < size * (level == 1 ? kFineDetail : kDetail)) {
        const usize before = m_draw.size();
        bool whole = true;
        for (i32 i = 0; i < 4; ++i) {
            whole = visit(level - 1, x * 2 + (i & 1), z * 2 + (i >> 1), distance, frame) && whole;
        }
        if (whole) {
            return true;
        }
        m_draw.resize(before);
    }
    if (ready) {
        m_draw.push_back(key);
    }
    return ready;
}

void FarLand::build(Build* b) {
    constexpr i32 kSide = kCells + 2;
    const i32 step = kStep << b->level, size = step * kCells;
    std::vector<world::FarCell> cells(static_cast<usize>(kSide * kSide));
    std::vector<world::FarTree> trees;
    b->source.sample(b->source.land, b->source.seed, b->x * size - step, b->z * size - step, step, kSide,
                     cells.data(), &trees);
    b->low = INT32_MAX;
    b->high = INT32_MIN;
    const FarColors& colors = *b->colors;
    const auto color_of = [&](world::VoxelState s, bool top) {
        return s < colors.size() ? colors[s][top ? 0 : 1] : 0x808080u;
    };
    std::vector<Quad> faces[5]; // +X -X +Y +Z -Z
    // A face with its lowest corner at x, y, z of the tile; a and b as in world::FarQuad.
    const auto put = [&](u32 face, i32 x, i32 y, i32 z, i32 a, i32 b_size, u32 color) {
        constexpr usize kList[6] = {0, 1, 2, 2, 3, 4};
        a = std::min(a, 0x1FFF);
        faces[kList[face]].push_back({static_cast<u32>(x + kReach) | static_cast<u32>(z + kReach) << 12 |
                                          face << 24 | static_cast<u32>(a & 31) << 27,
                                      (static_cast<u32>(y) & 0xFFFF) | static_cast<u32>(b_size) << 16,
                                      color | static_cast<u32>(a >> 5) << 24});
        b->low = std::min(b->low, y);
        b->high = std::max(b->high, face < 2 ? y + a : face > 3 ? y + b_size : y);
    };

    // The roof of a wood is mostly its average colour: single trees are smaller than a cell.
    std::vector<std::pair<const world::FarWood*, std::array<u32, 2>>> woods;
    const auto wood_color = [&](const world::FarWood* wood, bool top) {
        for (const auto& [known, color] : woods) {
            if (known == wood) {
                return color[top ? 0 : 1];
            }
        }
        std::array<u32, 2> color{};
        for (usize i = 0; i < 2; ++i) {
            f32 sum[3] = {};
            for (const auto& [share, state] : wood->crowns) {
                const u32 v = color_of(state, i == 0);
                for (u32 k = 0; k < 3; ++k) {
                    sum[k] += share * static_cast<f32>(v >> (k * 8) & 255);
                }
            }
            for (u32 k = 0; k < 3; ++k) {
                color[i] |= static_cast<u32>(std::clamp(sum[k], 0.0f, 255.0f)) << (k * 8);
            }
        }
        woods.emplace_back(wood, color);
        return color[top ? 0 : 1];
    };
    struct Column {
        i32 top;
        u32 up, side;
    };
    std::vector<Column> columns(static_cast<usize>(kCells * kCells));
    // The finest cells still have the steps of the real land: their sides look as those of the chunks next to
    // them.
    const u32 grassy = b->level == 0 ? 40 : b->level == 1 ? 105 : 170;
    const auto top_of = [](const world::FarCell& f) { return f.ground + f.tall; };
    const auto cell_at = [&](i32 x, i32 z) { return &cells[static_cast<usize>(x + 1 + (z + 1) * kSide)]; };
    for (i32 z = 0; z < kCells; ++z) {
        for (i32 x = 0; x < kCells; ++x) {
            const world::FarCell* c = cell_at(x, z);
            u32 up = color_of(c->state, true), side = color_of(c->state, false);
            side = blend(side, up, grassy); // a slope of many low steps, not stripes of soil
            if (c->wood && c->cover != 0) {
                constexpr u32 kSingle = 50; // of 255: how much a cell differs from the others
                up = blend(up, blend(wood_color(c->wood, true), color_of(c->crown, true), kSingle), c->cover);
                side = blend(side, blend(wood_color(c->wood, false), color_of(c->crown, false), kSingle),
                             c->cover);
            }
            columns[static_cast<usize>(x + z * kCells)] = {top_of(*c), up, side};
        }
    }

    // Tops, joined where they are the same.
    std::vector<u8> used(columns.size(), 0);
    for (i32 z = 0; z < kCells; ++z) {
        for (i32 x = 0; x < kCells; ++x) {
            const Column& c = columns[static_cast<usize>(x + z * kCells)];
            const auto same = [&](i32 i, i32 k) {
                const usize at = static_cast<usize>(i + k * kCells);
                return i < kCells && k < kCells && used[at] == 0 && columns[at].top == c.top &&
                       columns[at].up == c.up;
            };
            if (!same(x, z)) {
                continue;
            }
            i32 w = 1, l = 1;
            while (same(x + w, z)) {
                ++w;
            }
            const auto row = [&](i32 k) {
                for (i32 i = 0; i < w; ++i) {
                    if (!same(x + i, k)) {
                        return false;
                    }
                }
                return true;
            };
            while (row(z + l)) {
                ++l;
            }
            for (i32 i = 0; i < w * l; ++i) {
                used[static_cast<usize>(x + i % w + (z + i / w) * kCells)] = 1;
            }
            put(2, x * step, c.top, z * step, w * step, l * step, c.up);
        }
    }

    // Walls, joined along their line.
    const i32 seam = std::max(1, kChunk / step); // cells between borders of chunks
    constexpr i32 kNext[4] = {1, -1, kSide, -kSide};
    constexpr u32 kFace[4] = {0, 1, 4, 5};
    for (i32 i = 0; i < 4; ++i) {
        for (i32 n = 0; n < kCells; ++n) { // across the wall
            const i32 edge = (i & 1) == 0 ? n + 1 : n;
            i32 start = 0, top = 0, down = 0;
            u32 color = 0;
            for (i32 k = 0; k <= kCells; ++k) { // along it
                i32 next_top = 0, next_down = 0;
                u32 next_color = 0;
                if (k < kCells) {
                    const i32 x = i < 2 ? n : k, z = i < 2 ? k : n;
                    const Column& c = columns[static_cast<usize>(x + z * kCells)];
                    next_top = c.top;
                    next_color = c.side;
                    next_down = c.top - top_of(cell_at(x, z)[kNext[i]]);
                    // Next to a finer or coarser tile and next to real chunks the neighbour stands a bit
                    // otherwise than thought: the wall goes deeper, so that nothing shines through.
                    if (edge % kCells == 0) {
                        next_down = std::max(next_down, 0) + step * 2;
                    } else if (edge % seam == 0 && step < kChunk) {
                        next_down = std::max(next_down, step / 2 + 4);
                    }
                    next_down = std::max(next_down, 0);
                }
                if (k > 0 && k < kCells && next_top == top && next_down == down && next_color == color) {
                    continue;
                }
                if (down > 0) {
                    const i32 length = (k - start) * step;
                    if (i < 2) {
                        put(kFace[i], edge * step, top - down, start * step, down, length, color);
                    } else {
                        put(kFace[i], start * step, top - down, edge * step, length, down, color);
                    }
                }
                start = k;
                top = next_top, down = next_down, color = next_color;
            }
        }
    }

    for (const world::FarTree& tree : trees) {
        const i32 x = tree.x - b->x * size, z = tree.z - b->z * size;
        if (x < 0 || z < 0 || x >= size || z >= size) {
            continue; // of the next tile
        }
        for (const world::FarQuad& q : *tree.shape) {
            put(q.face, x + q.x, tree.y + q.y, z + q.z, q.a, q.b, color_of(q.state, q.face == 2));
        }
    }
    for (usize i = 0; i < 5; ++i) {
        b->count[i] = static_cast<u32>(faces[i].size());
        b->quads.insert(b->quads.end(), faces[i].begin(), faces[i].end());
    }
}

bool FarLand::store(const Gpu& gpu, const Build& b, u64 frame) {
    const u32 words = static_cast<u32>(b.quads.size()) * 3;
    for (u32 i = 0; i <= m_pages.size(); ++i) {
        if (i == m_pages.size()) {
            auto page = std::make_unique<Page>();
            std::string error = "the limit is reached";
            if (i == kMaxPages || !page->buffer.create(gpu, usize{kPageWords} * 4,
                                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error)) {
                if (!m_full) {
                    VF_ERROR("render", "no memory for more of the far land: {}", error);
                }
                m_full = true;
                return false;
            }
            page->alloc.reset(kPageWords);
            m_pages.push_back(std::move(page));
        }
        Page& p = *m_pages[i];
        const u32 base = p.alloc.alloc(words);
        if (base == ~0u) {
            continue;
        }
        std::memcpy(p.buffer.mapped + usize{base} * 4, b.quads.data(), usize{words} * 4);
        p.buffer.flush(gpu, usize{base} * 4, usize{words} * 4);
        Tile t{b.level, b.x, b.z, i, base, static_cast<u32>(b.quads.size()), {}, b.low, b.high, true, frame};
        std::copy(std::begin(b.count), std::end(b.count), t.count);
        m_tiles[b.key] = t;
        return true;
    }
    return false;
}

bool FarLand::covered(const Tile& t, IVec3 anchor) const {
    const i32 side = (kStep << t.level) * kCells / kChunk;
    const f32 half = static_cast<f32>(side * kChunk) / 2;
    const f32 dx = std::abs(static_cast<f32>(t.x * side * kChunk) + half - m_eye[0]) + half,
              dz = std::abs(static_cast<f32>(t.z * side * kChunk) + half - m_eye[1]) + half;
    if (std::hypot(dx, dz) > m_fade_start) {
        return false;
    }
    const i32 x0 = t.x * side - (anchor.x / kChunk - kMask / 2),
              z0 = t.z * side - (anchor.z / kChunk - kMask / 2);
    if (x0 < 0 || z0 < 0 || x0 + side > kMask || z0 + side > kMask) {
        return false;
    }
    for (i32 z = z0; z < z0 + side; ++z) {
        for (i32 x = x0; x < x0 + side; ++x) {
            const u32 bit = static_cast<u32>(x + z * kMask);
            if ((m_mask[bit >> 5] >> (bit & 31) & 1) == 0) {
                return false;
            }
        }
    }
    return true;
}

// Columns whose ground is on the screen as real chunks.
void FarLand::find_columns(const WorldMeshes& world, IVec3 anchor) {
    if (m_mask_revision == world.revision() && m_mask_anchor.x == anchor.x && m_mask_anchor.z == anchor.z) {
        return;
    }
    m_mask_revision = world.revision();
    m_mask_anchor = anchor;
    m_mask.assign(kMask * kMask / 32, 0);
    if (m_spans.size() > kMaxSpans) {
        m_spans.clear();
    }
    const i32 cx = anchor.x / kChunk - kMask / 2, cz = anchor.z / kChunk - kMask / 2;
    world.each_chunk([&](IVec3 c) {
        const i32 x = c.x - cx, z = c.z - cz;
        if (x < 0 || x >= kMask || z < 0 || z >= kMask) {
            return;
        }
        const auto [it, fresh] = m_spans.try_emplace(key_of(0, c.x, c.z));
        Span& s = it->second;
        if (fresh) {
            i32 low = INT32_MAX, high = INT32_MIN;
            for (const auto& [dx, dz] : {std::pair{16, 16}, {0, 0}, {31, 0}, {0, 31}, {31, 31}}) {
                const i32 h =
                    m_source.height(m_source.land, m_source.seed, c.x * kChunk + dx, c.z * kChunk + dz);
                low = std::min(low, h - 1);
                high = std::max(high, h - 1);
            }
            s = {floor_div(low, kChunk), floor_div(high, kChunk)};
        }
        if (c.y != s.low) {
            return;
        }
        for (i32 y = s.low + 1; y <= s.high; ++y) {
            if (!world.meshed({c.x, y, c.z})) {
                return;
            }
        }
        const u32 bit = static_cast<u32>(x + z * kMask);
        m_mask[bit >> 5] |= 1u << (bit & 31);
    });
}

bool FarLand::prepare(const Gpu& gpu, u32 slot, const FarSource& source, u32 epoch, f32 distance,
                      const WorldMeshes& world, const Mat4& vp, Vec3 eye, IVec3 anchor, f32 fade_start,
                      bool all, jobs::Pool& pool, u64 frame, u64 completed, Occlusion& occlusion) {
    VF_PROFILE_SCOPE("far land");
    const u64 t0 = platform::now_ns();
    for (auto& p : m_pages) {
        p->alloc.release_until(completed);
    }
    if (source != m_source || epoch != m_epoch || !m_colors) {
        clear(frame);
        m_colors = std::make_shared<FarColors>(world.far_colors());
        m_source = source;
        m_epoch = epoch;
    }
    m_stats = {};
    m_calls.clear();
    m_whole = false;
    if (!source.land || distance <= 0) {
        if (!m_tiles.empty() || !m_builds.empty()) {
            clear(frame);
        }
        return false;
    }
    m_eye[0] = static_cast<f32>(anchor.x) + eye.x;
    m_eye[1] = static_cast<f32>(anchor.z) + eye.z;
    m_pool = &pool;
    m_fade_start = fade_start;
    for (auto it = m_builds.begin(); it != m_builds.end();) {
        if (all) {
            pool.wait(it->second->handle);
        }
        if (!pool.done(it->second->handle)) {
            ++it;
            continue;
        }
        (void)store(gpu, *it->second, frame);
        it = m_builds.erase(it);
    }
    constexpr i32 kTop = kLevels - 1;
    const f32 size = static_cast<f32>((kStep << kTop) * kCells);
    const auto tile = [&](f32 v) { return static_cast<i32>(std::floor(v / size)); };
    for (;;) {
        m_wanted.clear();
        m_draw.clear();
        m_whole = true;
        for (i32 z = tile(m_eye[1] - distance); z <= tile(m_eye[1] + distance); ++z) {
            for (i32 x = tile(m_eye[0] - distance); x <= tile(m_eye[0] + distance); ++x) {
                m_whole = visit(kTop, x, z, distance, frame) && m_whole;
            }
        }
        if (m_wanted.empty() || m_full) {
            break;
        }
        // The whole horizon first, then the details nearby.
        std::sort(m_wanted.begin(), m_wanted.end(), [](const Want& a, const Want& b) {
            return a.level != b.level ? a.level > b.level
                   : a.away != b.away ? a.away < b.away
                                      : a.key < b.key;
        });
        const auto fresh = [&](const Want& w) {
            auto b = std::make_unique<Build>();
            b->key = w.key, b->level = w.level, b->x = w.x, b->z = w.z;
            b->source = m_source;
            b->colors = m_colors;
            return b;
        };
        if (all) {
            std::vector<std::unique_ptr<Build>> work;
            for (const Want& w : m_wanted) {
                work.push_back(fresh(w));
            }
            pool.parallel_for(
                static_cast<u32>(work.size()), 1,
                [](u32 begin, u32 end, void* user) {
                    for (u32 i = begin; i < end; ++i) {
                        build((*static_cast<std::vector<std::unique_ptr<Build>>*>(user))[i].get());
                    }
                },
                &work);
            for (const auto& b : work) {
                if (!store(gpu, *b, frame)) {
                    break;
                }
            }
        } else {
            // All threads for the horizon, half of them for the details: chunks are made at the same time.
            const usize most =
                m_wanted[0].level == kTop ? pool.thread_count() : (pool.thread_count() + 1) / 2;
            for (const Want& w : m_wanted) {
                if (m_builds.size() >= most) {
                    break;
                }
                if (m_builds.contains(w.key)) {
                    continue;
                }
                Build* b = m_builds.emplace(w.key, fresh(w)).first->second.get();
                b->handle =
                    pool.spawn(VF_PRIORITY_NORMAL, [](void* user) { build(static_cast<Build*>(user)); }, b);
            }
        }
        m_stats.pending = all ? 0 : static_cast<u32>(m_wanted.size());
        if (!all) {
            break;
        }
    }
    std::erase_if(m_tiles, [&](const auto& entry) {
        const Tile& t = entry.second;
        if (t.used + kForget > frame) {
            return false;
        }
        m_pages[t.page]->alloc.free_later(t.base, t.quads * 3, frame);
        return true;
    });
    find_columns(world, anchor);

    HostBuffer& out = m_slots[slot];
    if (out.buffer == VK_NULL_HANDLE) {
        std::string error;
        if (!out.create(gpu, sizeof(Header) + kMaxTiles * sizeof(TileData),
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error)) {
            VF_ERROR("render", "far land: {}", error);
            return false;
        }
    }
    Header head{};
    head.tiles = out.address + sizeof(Header);
    head.corner[0] = head.corner[1] = -kMask / 2 * kChunk;
    std::copy(m_mask.begin(), m_mask.end(), head.mask);
    std::memcpy(out.mapped, &head, sizeof(head));
    Vec4 planes[5]; // left, right, top, bottom, near
    for (i32 i = 0; i < 5; ++i) {
        const i32 row = i < 4 ? i / 2 : 2;
        const f32 k = i < 4 ? (i % 2 == 0 ? 1.0f : -1.0f) : -1.0f;
        planes[i] = {vp.at(3, 0) + k * vp.at(row, 0), vp.at(3, 1) + k * vp.at(row, 1),
                     vp.at(3, 2) + k * vp.at(row, 2), vp.at(3, 3) + k * vp.at(row, 3)};
    }
    m_near_first.clear();
    if (world.sees_beyond()) {
        for (const u64 key : m_draw) {
            m_near_first.push_back(&m_tiles.at(key));
        }
    }
    const auto away = [&](const Tile* t) {
        const f32 side = static_cast<f32>((kStep << t->level) * kCells);
        const f32 x = (static_cast<f32>(t->x) + 0.5f) * side - m_eye[0],
                  z = (static_cast<f32>(t->z) + 0.5f) * side - m_eye[1];
        return x * x + z * z;
    };
    std::sort(m_near_first.begin(), m_near_first.end(),
              [&](const Tile* a, const Tile* b) { return away(a) < away(b); });
    u32 tiles = 0;
    for (const Tile* next : m_near_first) {
        const Tile& t = *next;
        const i32 step = kStep << t.level, edge = step * kCells;
        const IVec3 o{t.x * edge - anchor.x, -anchor.y, t.z * edge - anchor.z};
        const Vec3 lo{static_cast<f32>(o.x), static_cast<f32>(t.low + o.y), static_cast<f32>(o.z)};
        const Vec3 d{static_cast<f32>(edge), static_cast<f32>(t.high - t.low), static_cast<f32>(edge)};
        const bool outside = std::any_of(std::begin(planes), std::end(planes), [&](const Vec4& p) {
            return p.x * (lo.x + (p.x > 0 ? d.x : 0)) + p.y * (lo.y + (p.y > 0 ? d.y : 0)) +
                       p.z * (lo.z + (p.z > 0 ? d.z : 0)) + p.w <
                   0;
        });
        // No chunk has such a key: they are 63 bits.
        const u64 key = u64{1} << 63 | key_of(t.level, t.x, t.z);
        if (outside || tiles == kMaxTiles || covered(t, anchor) ||
            occlusion.hidden(key, lo, {lo.x + d.x, lo.y + d.y, lo.z + d.z})) {
            continue;
        }
        const u32 index = tiles++;
        const TileData data{{o.x, o.y, o.z}, step, m_pages[t.page]->buffer.address + u64{t.base} * 4, 0};
        std::memcpy(out.mapped + sizeof(Header) + index * sizeof(TileData), &data, sizeof(data));
        // Walls that look away from the eye are left out.
        const bool seen[5] = {eye.x > lo.x, eye.x<lo.x + d.x, eye.y> lo.y, eye.z > lo.z, eye.z < lo.z + d.z};
        u32 first = 0;
        bool joined = false;
        for (usize i = 0; i < 5; first += t.count[i++]) {
            if (seen[i] && joined) {
                m_calls.back().quads += t.count[i];
            } else if (seen[i]) {
                m_calls.push_back({first, t.count[i], index});
            }
            joined = seen[i];
            m_stats.quads_drawn += seen[i] ? t.count[i] : 0;
        }
    }
    out.flush(gpu, 0, sizeof(Header) + tiles * sizeof(TileData));
    for (const auto& [key, t] : m_tiles) {
        m_stats.quads += t.quads;
    }
    m_stats.tiles = static_cast<u32>(m_tiles.size());
    m_stats.drawn = tiles;
    m_stats.build_ms = static_cast<f64>(platform::now_ns() - t0) / 1e6;
    return !m_calls.empty();
}

void FarLand::draw(VkCommandBuffer cmd) const {
    for (const Call& c : m_calls) {
        vkCmdDrawIndexed(cmd, c.quads * 6, 1, 0, static_cast<i32>(c.first * 4), c.tile);
    }
}

} // namespace vf::render

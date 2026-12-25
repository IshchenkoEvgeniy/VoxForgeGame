#include "worldgen/sites.h"

#include "core/noise.h"
#include "core/profiler.h"
#include "voxel/volume.h"

#include <algorithm>
#include <deque>

namespace vf::worldgen {
using namespace vf::noise;
namespace {

using world::Blueprint;
using world::Side;

constexpr u64 kSiteSalt = 0x7369746573ull;
constexpr i32 kCover = 2;  // ground above a room
constexpr i32 kAround = 2; // no trees this close to a building
constexpr u32 kTries = 4;  // to get as many rooms as the recipe wants

struct Dice {
    u64 state;
    u64 next() {
        state += 0x9E3779B97F4A7C15ull;
        return mix(state);
    }
    i32 below(i32 n) { return static_cast<i32>(next() % static_cast<u64>(n)); }
};

// By name: another kind in the recipe does not move the ones that were there.
u64 salt_of(const Terrain::Site& s, u64 seed) {
    u64 h = 0xCBF29CE484222325ull;
    for (const char c : s.name) {
        h = (h ^ static_cast<u8>(c)) * 0x100000001B3ull;
    }
    return mix(mix(seed ^ kSiteSalt) ^ h);
}

IBox moved(const IBox& b, IVec3 by) {
    return {b.min + by, b.max + by};
}

IBox turned_box(const Blueprint& b, const IBox& box, u32 turns) {
    const IVec3 p = b.turned_pos(box.min, turns), q = b.turned_pos(box.max, turns);
    return {min3(p, q), max3(p, q)};
}

SitePiece piece(const std::shared_ptr<const Blueprint>& b, u32 turns, IVec3 at) {
    return {b, turns, {at, at + b->turned_size(turns) - IVec3{1, 1, 1}}};
}

// The ground is above the whole room. Asked at the corners and in the middle.
bool covered(const Terrain& t, u64 seed, const IBox& b) {
    const i32 need = b.max.y + 1 + kCover;
    const i32 mx = b.min.x + (b.max.x - b.min.x) / 2, mz = b.min.z + (b.max.z - b.min.z) / 2;
    const i32 at[5][2] = {
        {mx, mz}, {b.min.x, b.min.z}, {b.max.x, b.min.z}, {b.min.x, b.max.z}, {b.max.x, b.max.z}};
    return std::ranges::all_of(at,
                               [&](const i32(&p)[2]) { return terrain_height(t, seed, p[0], p[1]) >= need; });
}

class Builder {
  public:
    Builder(const Terrain& t, const Terrain::Site& s, u64 seed, const IBox& limit)
        : m_t(t), m_s(s), m_seed(seed), m_limit(limit) {}

    SiteLayout build(const SitePiece& first, Dice& dice) {
        m_out = {};
        m_ends.clear();
        add(first, -1);
        const i32 last = static_cast<i32>(m_s.last.size());
        const i32 want = std::max(1, m_s.count_min + dice.below(m_s.count_max - m_s.count_min + 1) - last);
        // In breadth: a tree of rooms around the entrance, not one long corridor.
        for (usize i = 0; i < m_ends.size() && static_cast<i32>(m_out.pieces.size()) < want; ++i) {
            (void)join(i, m_s.rooms, dice);
        }
        for (const auto& room : m_s.last) { // as far from the entrance as there is a place
            for (usize i = m_ends.size(); i-- > 0;) {
                if (!m_ends[i].used && join(i, {&room, 1}, dice)) {
                    break;
                }
            }
        }
        return std::move(m_out);
    }

  private:
    struct End { // a joint of a piece that stands
        const Blueprint::Joint* joint;
        IBox opening; // in the world
        Side facing;
        bool used;
    };

    void add(const SitePiece& p, i32 joined) {
        for (usize i = 0; i < p.what->joints.size(); ++i) {
            const Blueprint::Joint& j = p.what->joints[i];
            m_ends.push_back({&j, moved(turned_box(*p.what, j.opening(), p.turns), p.box.min),
                              world::turned(j.facing, p.turns), static_cast<i32>(i) == joined});
        }
        m_out.box.extend(p.box);
        m_out.pieces.push_back(p);
    }

    bool join(usize end, std::span<const std::shared_ptr<const Blueprint>> rooms, Dice& dice) {
        const End e = m_ends[end];
        struct Way {
            u16 room, joint;
            u8 turns;
        };
        std::vector<Way> ways;
        for (usize r = 0; r < rooms.size(); ++r) {
            for (usize j = 0; j < rooms[r]->joints.size(); ++j) {
                for (u8 turns = 0; turns < 4; ++turns) {
                    const Blueprint::Joint& to = rooms[r]->joints[j];
                    if (to.kind == e.joint->kind &&
                        world::turned(to.facing, turns) == world::opposite(e.facing)) {
                        ways.push_back({static_cast<u16>(r), static_cast<u16>(j), turns});
                    }
                }
            }
        }
        const IBox beyond = moved(e.opening, world::step_of(e.facing));
        while (!ways.empty()) {
            const usize pick = static_cast<usize>(dice.below(static_cast<i32>(ways.size())));
            const Way w = ways[pick];
            ways[pick] = ways.back();
            ways.pop_back();
            const auto& room = rooms[w.room];
            const IBox opening = turned_box(*room, room->joints[w.joint].opening(), w.turns);
            if (opening.size() != beyond.size()) {
                continue;
            }
            const SitePiece p = piece(room, w.turns, beyond.min - opening.min);
            if (m_limit.intersect(p.box) != p.box ||
                std::ranges::any_of(m_out.pieces,
                                    [&](const SitePiece& o) { return !o.box.intersect(p.box).empty(); }) ||
                !covered(m_t, m_seed, p.box)) {
                continue;
            }
            m_out.open.push_back(e.opening);
            m_out.open.push_back(beyond);
            m_ends[end].used = true;
            add(p, w.joint);
            return true;
        }
        return false;
    }

    const Terrain& m_t;
    const Terrain::Site& m_s;
    u64 m_seed;
    IBox m_limit;
    SiteLayout m_out;
    std::vector<End> m_ends;
};

// The entrance: where it stands, or nothing.
bool entrance(const Terrain& t, u64 seed, const Terrain::Site& s, IVec3 cell, Dice& dice, SitePiece* out,
              IBox* limit) {
    const auto& what = s.blueprints[static_cast<usize>(dice.below(static_cast<i32>(s.blueprints.size())))];
    const u32 turns = static_cast<u32>(dice.below(4));
    const IVec3 size = what->turned_size(turns);
    IVec3 at{0, 0, 0};
    if (s.rooms.empty()) {
        at = cell + IVec3{dice.below(s.grid - size.x + 1), 0, dice.below(s.grid - size.z + 1)};
    } else {
        const i32 room = s.grid - 2 * s.reach + 1;
        const IVec3 middle = cell + IVec3{s.reach + dice.below(room), 0, s.reach + dice.below(room)};
        at = middle - IVec3{size.x / 2, 0, size.z / 2};
        *limit = {middle - IVec3{s.reach, 0, s.reach}, middle + IVec3{s.reach - 1, 0, s.reach - 1}};
    }
    if (!s.biomes.empty()) {
        const i32 id = biome_at(t, seed, at.x + size.x / 2, at.z + size.z / 2);
        if (std::ranges::find(s.biomes, id) == s.biomes.end()) {
            return false;
        }
    }
    if (s.ground) {
        i32 low = INT32_MAX, high = INT32_MIN, sum = 0;
        for (i32 i = 0; i < 9; ++i) {
            const i32 h =
                terrain_height(t, seed, at.x + (size.x - 1) * (i % 3) / 2, at.z + (size.z - 1) * (i / 3) / 2);
            low = std::min(low, h);
            high = std::max(high, h);
            sum += h;
        }
        if (high - low > s.slope || (t.fluid != world::kAir && low < t.fluid_level)) {
            return false;
        }
        at.y = floor_div(sum, 9) - what->ground;
    } else {
        at.y = s.min_y + dice.below(s.max_y - s.min_y + 1);
    }
    limit->min.y = at.y - s.reach;
    limit->max.y = at.y + size.y - 1 + s.reach;
    *out = piece(what, turns, at);
    return s.ground || covered(t, seed, out->box);
}

SitePtr work_out(const Terrain& t, u64 seed, u32 kind, i32 cx, i32 cz) {
    const Terrain::Site& s = t.sites[kind];
    Dice dice{hash3(salt_of(s, seed), cx, 1, cz)};
    SitePiece first;
    IBox limit;
    if (!entrance(t, seed, s, {cx * s.grid, 0, cz * s.grid}, dice, &first, &limit)) {
        return nullptr;
    }
    auto out = std::make_shared<SiteLayout>();
    if (s.rooms.empty() && s.last.empty()) {
        out->pieces.push_back(first);
        out->box = first.box;
    } else {
        Builder builder(t, s, seed, limit);
        for (u32 i = 0; i < kTries && static_cast<i32>(out->pieces.size()) < s.count_min; ++i) {
            SiteLayout next = builder.build(first, dice);
            if (next.pieces.size() > out->pieces.size()) {
                *out = std::move(next);
            }
        }
    }
    out->kind = kind;
    // Kinds that come first in the recipe have the right of way.
    for (u32 k = 0; k < kind; ++k) {
        const i32 grid = t.sites[k].grid;
        for (i32 z = floor_div(out->box.min.z, grid); z <= floor_div(out->box.max.z, grid); ++z) {
            for (i32 x = floor_div(out->box.min.x, grid); x <= floor_div(out->box.max.x, grid); ++x) {
                const SitePtr other = site_in_cell(t, seed, k, x, z);
                if (other && !other->box.intersect(out->box).empty()) {
                    return nullptr;
                }
            }
        }
    }
    return out;
}

} // namespace

SitePtr site_in_cell(const Terrain& t, u64 seed, u32 kind, i32 cx, i32 cz) {
    const Terrain::Site& s = t.sites[kind];
    if (hash3(salt_of(s, seed), cx, 0, cz) % 1000 >= s.chance) {
        return nullptr;
    }
    const SiteCache::Key key{seed, kind, cx, cz};
    {
        const std::scoped_lock lock(t.site_cache->mutex);
        if (const auto it = t.site_cache->known.find(key); it != t.site_cache->known.end()) {
            return it->second;
        }
    }
    // Two threads may work it out at once: both get the same.
    SitePtr made = work_out(t, seed, kind, cx, cz);
    const std::scoped_lock lock(t.site_cache->mutex);
    if (t.site_cache->known.size() >= SiteCache::kMost) {
        t.site_cache->known.clear();
    }
    t.site_cache->known[key] = made;
    return made;
}

void sites_near(const Terrain& t, u64 seed, const IBox& b, std::vector<SitePtr>* out) {
    for (u32 k = 0; k < t.sites.size(); ++k) {
        const i32 grid = t.sites[k].grid;
        for (i32 z = floor_div(b.min.z, grid); z <= floor_div(b.max.z, grid); ++z) {
            for (i32 x = floor_div(b.min.x, grid); x <= floor_div(b.max.x, grid); ++x) {
                SitePtr s = site_in_cell(t, seed, k, x, z);
                if (s && s->box.min.x <= b.max.x && s->box.max.x >= b.min.x && s->box.min.z <= b.max.z &&
                    s->box.max.z >= b.min.z) {
                    out->push_back(std::move(s));
                }
            }
        }
    }
}

bool draw_sites(const Terrain& t, u64 seed, std::span<const SitePtr> sites, IVec3 origin, u32* values) {
    constexpr i32 kLast = voxel::kBrickSize - 1;
    const IBox chunk{origin, origin + IVec3{kLast, kLast, kLast}};
    const auto cell = [&](i32 x, i32 y, i32 z) -> u32& {
        return values[voxel::local_index(static_cast<u32>(x - origin.x), static_cast<u32>(y - origin.y),
                                         static_cast<u32>(z - origin.z))];
    };
    bool drawn = false;
    for (const SitePtr& site : sites) {
        const Terrain::Site& s = t.sites[site->kind];
        if (s.ground && s.foundation != world::kAir) { // down to the ground, where it is lower
            const SitePiece& p = site->pieces.front();
            for (i32 z = std::max(p.box.min.z, chunk.min.z); z <= std::min(p.box.max.z, chunk.max.z); ++z) {
                for (i32 x = std::max(p.box.min.x, chunk.min.x); x <= std::min(p.box.max.x, chunk.max.x);
                     ++x) {
                    i32 y = 0; // the lowest block of the building here
                    const auto at = [&] {
                        return p.what->at(p.what->source_pos({x - p.box.min.x, y, z - p.box.min.z}, p.turns));
                    };
                    while (y <= p.what->ground && y < p.what->size.y && !t.turns->solid_or_none(at())) {
                        ++y;
                    }
                    if (y > p.what->ground || y >= p.what->size.y || p.box.min.y + y <= chunk.min.y) {
                        continue;
                    }
                    const i32 from = std::max(chunk.min.y, terrain_height(t, seed, x, z));
                    for (i32 wy = std::min(chunk.max.y, p.box.min.y + y - 1); wy >= from; --wy) {
                        cell(x, wy, z) = s.foundation;
                        drawn = true;
                    }
                }
            }
        }
        for (const SitePiece& p : site->pieces) {
            const IBox part = p.box.intersect(chunk);
            for (i32 y = part.min.y; y <= part.max.y; ++y) {
                for (i32 z = part.min.z; z <= part.max.z; ++z) {
                    for (i32 x = part.min.x; x <= part.max.x; ++x) {
                        const u32 v = p.what->at(p.what->source_pos(IVec3{x, y, z} - p.box.min, p.turns));
                        if (v != Blueprint::kKeep) {
                            cell(x, y, z) = t.turns->turn(static_cast<world::VoxelState>(v), p.turns);
                            drawn = true;
                        }
                    }
                }
            }
        }
        for (const IBox& o : site->open) {
            const IBox part = o.intersect(chunk);
            for (i32 y = part.min.y; y <= part.max.y; ++y) {
                for (i32 z = part.min.z; z <= part.max.z; ++z) {
                    for (i32 x = part.min.x; x <= part.max.x; ++x) {
                        u32& v = cell(x, y, z); // a ladder or a door drawn there stays
                        v = t.turns->solid(static_cast<world::VoxelState>(v)) ? u32{world::kAir} : v;
                        drawn = true;
                    }
                }
            }
        }
    }
    return drawn;
}

bool site_covers(const Terrain& t, std::span<const SitePtr> sites, i32 x, i32 z) {
    return std::ranges::any_of(sites, [&](const SitePtr& s) {
        const IBox& b = s->pieces.front().box;
        return t.sites[s->kind].ground && x >= b.min.x - kAround && x <= b.max.x + kAround &&
               z >= b.min.z - kAround && z <= b.max.z + kAround;
    });
}

void site_markers(const Terrain& t, u64 seed, const IBox& box, std::vector<SiteMarker>* out) {
    std::vector<SitePtr> sites;
    sites_near(t, seed, box, &sites);
    for (const SitePtr& s : sites) {
        for (const SitePiece& p : s->pieces) {
            for (const Blueprint::Marker& m : p.what->markers) {
                const IVec3 at = p.box.min + p.what->turned_pos(m.pos, p.turns);
                if (box.contains(at)) {
                    out->push_back({&m.name, &t.sites[s->kind].name, at, world::turned(m.facing, p.turns)});
                }
            }
        }
    }
}

} // namespace vf::worldgen

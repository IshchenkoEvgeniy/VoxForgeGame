#include "sim/fluids.h"

#include "core/log.h"
#include "jobs/pool.h"
#include "voxel/brick.h"
#include "voxel/volume.h"
#include "world/voxel_world.h"

#include <algorithm>

namespace vf::sim {
namespace {

constexpr IVec3 kUp{0, 1, 0}, kDown{0, -1, 0};
constexpr IVec3 kSides[4] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};

bool before(IVec3 a, IVec3 b) {
    return a.y != b.y ? a.y < b.y : a.z != b.z ? a.z < b.z : a.x < b.x;
}

} // namespace

// Reads states and remembers the chunk it read last.
class Fluids::Reader {
  public:
    explicit Reader(const world::VoxelWorld& w) : m_world(&w) {}
    // False: the chunk is not loaded. Outside of the world is stone.
    bool look(const Fluids& f, IVec3 p, Look* out) {
        const IVec3 c = world::VoxelWorld::chunk_of(p);
        if (!m_known || !(c == m_at)) {
            m_known = true;
            m_at = c;
            m_chunk = m_world->resolve(m_world->find_chunk(c));
        }
        if (!m_chunk) {
            *out = {};
            return !m_world->chunk_in_world(c);
        }
        *out = f.look(m_chunk->get(m_world->channels(), world::kBlocks,
                                   voxel::local_index(static_cast<u32>(p.x & voxel::kBrickMask),
                                                      static_cast<u32>(p.y & voxel::kBrickMask),
                                                      static_cast<u32>(p.z & voxel::kBrickMask))));
        return true;
    }

  private:
    const world::VoxelWorld* m_world;
    const world::Chunk* m_chunk = nullptr;
    IVec3 m_at{};
    bool m_known = false;
};

void Fluids::load(const world::VoxelRegistry& registry) {
    clear();
    m_types.clear();
    m_looks.assign(registry.state_count(), {});
    for (const world::VoxelType& t : registry.types()) {
        const bool flows = t.flow.reach != 0 && m_types.size() < 255;
        // Grass, flowers, torches: walked through and gone at a touch.
        const bool open =
            t.first_state == world::kAir ||
            ((t.flags & (world::kVoxelSolid | world::kVoxelFluid | world::kVoxelClimbable)) == 0 &&
             t.hardness <= 0.2f);
        for (u32 i = 0; i < t.state_count; ++i) {
            m_looks[t.first_state + i] =
                flows ? Look{Kind::Flow, static_cast<u8>(m_types.size()), static_cast<u8>(i)}
                      : Look{open ? Kind::Open : Kind::Blocked, 0, 0};
        }
        if (flows) {
            m_types.push_back({t.first_state, t.flow.reach, t.flow.every, t.flow.renews});
        }
    }
}

void Fluids::clear() {
    m_due.clear();
    m_blocked.clear();
    m_pending = m_waiting = 0;
}

Fluids::Result Fluids::next(Reader& r, IVec3 p) const {
    const auto wait_for = [](IVec3 q) {
        Result w;
        w.waits = true;
        w.chunk = world::VoxelWorld::chunk_of(q);
        return w;
    };
    Look self, up, down, side[4];
    if (!r.look(*this, p, &self)) {
        return wait_for(p);
    }
    if (self.kind == Kind::Blocked || (self.kind == Kind::Flow && self.level == 0)) {
        return {}; // sources stay until somebody takes them
    }
    if (!r.look(*this, p + kUp, &up)) {
        return wait_for(p + kUp);
    }
    if (!r.look(*this, p + kDown, &down)) {
        return wait_for(p + kDown);
    }
    for (u32 i = 0; i < 4; ++i) {
        if (!r.look(*this, p + kSides[i], &side[i])) {
            return wait_for(p + kSides[i]);
        }
    }
    u32 sources[4] = {}, strength[4] = {}; // of each side, if it flows here
    for (u32 i = 0; i < 4; ++i) {
        if (side[i].kind != Kind::Flow) {
            continue;
        }
        const Type& t = m_types[side[i].type];
        sources[i] = side[i].level == 0 ? 1 : 0;
        if (sources[i] == 0) { // a stream that can fall does not spread
            Look below;
            if (!r.look(*this, p + kSides[i] + kDown, &below)) {
                return wait_for(p + kSides[i] + kDown);
            }
            if (below.kind == Kind::Open || (below.kind == Kind::Flow && below.type == side[i].type)) {
                continue;
            }
        }
        strength[i] = side[i].level == 0 ? t.reach + 1 : side[i].level;
    }
    // Which fluid: the one it is, the one above, the strongest aside.
    i32 type = self.kind == Kind::Flow ? self.type : up.kind == Kind::Flow ? up.type : -1;
    for (u32 i = 0, most = 1; i < 4 && self.kind != Kind::Flow && up.kind != Kind::Flow; ++i) {
        if (strength[i] > most || (strength[i] == most && type >= 0 && side[i].type < type)) {
            most = strength[i];
            type = side[i].type;
        }
    }
    if (type < 0) {
        return {};
    }
    const Type& t = m_types[static_cast<usize>(type)];
    u32 near = 0, best = 0;
    for (u32 i = 0; i < 4; ++i) {
        if (side[i].kind == Kind::Flow && side[i].type == type) {
            near += sources[i];
            best = std::max(best, strength[i]);
        }
    }
    const bool floor =
        down.kind == Kind::Blocked || (down.kind == Kind::Flow && (down.type != type || down.level == 0));
    Result out;
    if (t.renews && near >= 2 && floor) {
        out.state = t.first;
    } else if (up.kind == Kind::Flow && up.type == type) {
        out.state = t.first + t.reach + 1;
    } else if (best > 1) {
        out.state = t.first + best - 1;
    } else if (self.kind == Kind::Flow) {
        out.state = world::kAir;
    } else {
        return {};
    }
    out.changes = self.kind == Kind::Open || out.state != t.first + self.level;
    return out;
}

u32 Fluids::delay_of(Reader& r, IVec3 p) const {
    Look self;
    if (!r.look(*this, p, &self) || self.kind == Kind::Blocked) {
        return 0;
    }
    if (self.kind == Kind::Flow) {
        return self.level == 0 ? 0 : m_types[self.type].every;
    }
    u32 every = 0;
    const auto touch = [&](IVec3 q) {
        Look n;
        if (r.look(*this, q, &n) && n.kind == Kind::Flow) {
            const u32 x = m_types[n.type].every;
            every = every == 0 ? x : std::min(every, x);
        }
    };
    touch(p + kUp);
    for (const IVec3 s : kSides) {
        touch(p + s);
    }
    return every;
}

bool Fluids::has_fluid(const world::VoxelWorld& w, IVec3 chunk) const {
    const world::Chunk* c = w.resolve(w.find_chunk(chunk));
    const world::ChannelData* d = c ? c->channel(world::kBlocks) : nullptr;
    const voxel::Brick* b = d ? d->brick() : nullptr;
    u16 v = 0;
    if (!b) {
        return false;
    }
    if (b->mode() == voxel::Brick::Mode::Uniform) {
        return b->uniform_value(&v) && m_looks[v].kind == Kind::Flow;
    }
    return b->mode() != voxel::Brick::Mode::Paletted ||
           std::any_of(b->palette().begin(), b->palette().end(),
                       [&](u16 s) { return m_looks[s].kind == Kind::Flow; });
}

void Fluids::push(std::vector<Woken>* cells, u64 tick) {
    std::sort(cells->begin(), cells->end(), [](const Woken& a, const Woken& b) {
        return a.after != b.after ? a.after < b.after : before(a.pos, b.pos);
    });
    cells->erase(
        std::unique(cells->begin(), cells->end(),
                    [](const Woken& a, const Woken& b) { return a.after == b.after && a.pos == b.pos; }),
        cells->end());
    for (const Woken& c : *cells) {
        if (m_pending >= kMaxPending) {
            if (m_dropped++ == 0) {
                VF_WARN("world", "more than {} cells of fluids wait: some water will stop too early",
                        kMaxPending);
            }
            continue;
        }
        m_due[tick + c.after].cells.push_back(c.pos);
        ++m_pending;
    }
}

void Fluids::wake(const world::VoxelWorld& w, const world::ChangeLog& log, u64 tick) {
    m_woken.clear();
    Reader r(w);
    const auto want = [&](u64 key) {
        const IVec3 c = voxel::brick_from_key(key);
        for (i32 y = -1; y <= 1; ++y) {
            for (const IVec3 s : {IVec3{0, 0, 0}, kSides[0], kSides[1], kSides[2], kSides[3]}) {
                if (has_fluid(w, c + s + IVec3{0, y, 0})) {
                    return true;
                }
            }
        }
        return false;
    };
    const auto consider = [&](IVec3 p) {
        if (const u32 after = delay_of(r, p); after != 0) {
            m_woken.push_back({after, p});
        }
    };
    // A fluid that was there has fluids around it as well, or nobody cares that it is gone.
    log.deliver_where(w, u64{1} << world::kBlocks, want, [&](const world::VoxelChange* changes, u32 n) {
        for (u32 i = 0; i < n; ++i) {
            const IVec3 p = changes[i].pos;
            consider(p);
            consider(p + kDown);
            consider(p + kUp);
            for (const IVec3 s : kSides) {
                consider(p + s);
                consider(p + s + kUp); // whether the cell above can fall decides if it feeds these
            }
        }
        return true;
    });
    push(&m_woken, tick);
}

void Fluids::wake_all(const world::VoxelWorld& w, u64 tick) {
    if (!any()) {
        return;
    }
    m_woken.clear();
    Reader r(w);
    std::vector<u16> states(voxel::kBrickVolume);
    for (const world::ChunkHandle h : w.sorted_chunks()) {
        const world::Chunk& c = *w.resolve(h);
        if (!has_fluid(w, c.coord())) {
            continue;
        }
        c.channel(world::kBlocks)->brick()->decode(states.data());
        const IVec3 o{c.coord().x * voxel::kBrickSize, c.coord().y * voxel::kBrickSize,
                      c.coord().z * voxel::kBrickSize};
        for (i32 y = 0; y < voxel::kBrickSize; ++y) {
            for (i32 z = 0; z < voxel::kBrickSize; ++z) {
                for (i32 x = 0; x < voxel::kBrickSize; ++x) {
                    if (m_looks[states[voxel::local_index(static_cast<u32>(x), static_cast<u32>(y),
                                                          static_cast<u32>(z))]]
                            .kind != Kind::Flow) {
                        continue;
                    }
                    const IVec3 p = o + IVec3{x, y, z};
                    for (const IVec3 d :
                         {IVec3{0, 0, 0}, kDown, kSides[0], kSides[1], kSides[2], kSides[3]}) {
                        if (const u32 after = delay_of(r, p + d); after != 0) {
                            m_woken.push_back({after, p + d});
                        }
                    }
                }
            }
        }
    }
    push(&m_woken, tick);
}

void Fluids::step(const world::VoxelWorld& w, u64 tick, jobs::Pool* pool, world::EditBuffer* out) {
    for (auto it = m_blocked.begin(); it != m_blocked.end();) {
        if (!w.find_chunk(voxel::brick_from_key(it->first)).valid()) {
            ++it;
            continue;
        }
        std::vector<IVec3>& due = m_due[tick].cells;
        due.insert(due.end(), it->second.begin(), it->second.end());
        m_waiting -= it->second.size();
        it = m_blocked.erase(it);
    }
    m_work.clear();
    while (!m_due.empty() && m_due.begin()->first <= tick && m_work.size() < kCellsPerTick) {
        Bucket& b = m_due.begin()->second;
        const usize n = std::min(b.cells.size() - b.done, kCellsPerTick - m_work.size());
        const auto from = b.cells.begin() + static_cast<std::ptrdiff_t>(b.done);
        m_work.insert(m_work.end(), from, from + static_cast<std::ptrdiff_t>(n));
        b.done += n;
        if (b.done == b.cells.size()) {
            m_due.erase(m_due.begin());
        }
    }
    if (m_work.empty()) {
        return;
    }
    m_pending -= m_work.size();
    std::sort(m_work.begin(), m_work.end(), before);
    m_work.erase(std::unique(m_work.begin(), m_work.end()), m_work.end());
    m_looked_at += m_work.size();
    m_results.assign(m_work.size(), {});
    struct Job {
        Fluids* self;
        const world::VoxelWorld* world;
    } job{this, &w};
    const auto run = [](u32 begin, u32 end, void* user) {
        const Job& j = *static_cast<const Job*>(user);
        Reader r(*j.world);
        for (u32 i = begin; i < end; ++i) {
            j.self->m_results[i] = j.self->next(r, j.self->m_work[i]);
        }
    };
    const u32 count = static_cast<u32>(m_work.size());
    if (pool && count > 512) {
        pool->parallel_for(count, 512, run, &job);
    } else {
        run(0, count, &job);
    }
    for (u32 i = 0; i < count; ++i) {
        const Result& x = m_results[i];
        if (x.waits) {
            m_blocked[voxel::brick_key(x.chunk)].push_back(m_work[i]);
            ++m_pending;
            ++m_waiting;
        } else if (x.changes) {
            const world::VoxelEdit edit{m_work[i], world::kBlocks, x.state};
            out->add(&edit, 1);
            ++m_changed;
        }
    }
}

} // namespace vf::sim

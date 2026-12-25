#include "sim/life.h"

#include "core/noise.h"
#include "jobs/pool.h"
#include "voxel/brick.h"
#include "voxel/volume.h"
#include "world/light_probe.h"
#include "world/voxel_world.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace vf::sim {
namespace {

using vf::noise::hash3;
using vf::noise::mix;

constexpr u8 kActive = 1, kAlone = 2;
constexpr u64 kSalt = 0x4C49'4645'0000'0001ull;
constexpr IVec3 kUp{0, 1, 0};
constexpr IVec3 kFaces[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};

i64 floor_div(i64 a, i64 b) {
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

} // namespace

struct Life::Job {
    const Life* self;
    const world::VoxelWorld* world;
    std::span<const world::LightTraits> light;
    u64 seed;
    std::vector<Task>* tasks;
    bool raining = false;
};

// Reads states and light and remembers the chunk it read last.
class Life::Reader {
  public:
    Reader(const world::VoxelWorld& w, std::span<const world::LightTraits> light, bool raining)
        : m_world(&w), m_probe(w, light), m_light(light), m_raining(raining) {}

    bool rained_on(IVec3 p) {
        u8 l[4] = {};
        return m_raining && m_probe.read(p, l) && l[0] == 15;
    }

    u32 get(IVec3 p) { // not loaded: air
        const IVec3 c = world::VoxelWorld::chunk_of(p);
        if (!m_known || !(c == m_at)) {
            m_known = true;
            m_at = c;
            m_chunk = m_world->resolve(m_world->find_chunk(c));
        }
        return m_chunk ? m_chunk->get(m_world->channels(), world::kBlocks,
                                      voxel::local_index(static_cast<u32>(p.x & voxel::kBrickMask),
                                                         static_cast<u32>(p.y & voxel::kBrickMask),
                                                         static_cast<u32>(p.z & voxel::kBrickMask)))
                       : u32{world::kAir};
    }
    bool blocks_light(u32 state) const { return m_light[state].cost == 255; }
    // The brighter of sky and lamps, whatever the hour: a sleeping chunk must find the same.
    i32 light(IVec3 p) {
        u8 l[4];
        (void)m_probe.read(p, l);
        return std::max({l[0], l[1], l[2], l[3]});
    }
    const world::VoxelWorld& world() const { return *m_world; }

  private:
    const world::VoxelWorld* m_world;
    const world::Chunk* m_chunk = nullptr;
    world::LightProbe m_probe;
    std::span<const world::LightTraits> m_light;
    IVec3 m_at{};
    bool m_known = false;
    bool m_raining;
};

bool Life::load(const world::VoxelRegistry& registry, u32 tick_rate, std::vector<std::string>* errors) {
    clear();
    const usize before = errors->size();
    m_rules.clear();
    m_state_rules.clear();
    m_sets.clear();
    m_structures.clear();
    m_of.assign(registry.state_count(), {0, 0});
    m_kinds.assign(registry.state_count(), 0);
    m_flammable.assign(registry.state_count(), 0);
    m_support.assign(registry.state_count(), 0);

    std::vector<std::vector<std::string>> set_names;
    std::vector<std::vector<StateRule>> of(registry.state_count());
    for (const world::VoxelType& t : registry.types()) {
        for (u32 i = 0; i < t.state_count; ++i) {
            m_flammable[t.first_state + i] = t.flammable;
        }
        for (const world::VoxelChangeRule& c : t.changes) {
            const auto fail = [&](const std::string& why) {
                errors->push_back(std::format("{}: 'changes' of '{}': {}", c.where, t.name, why));
            };
            // Names of types and tags to a set of states; -1: not given.
            const auto set = [&](const std::vector<std::string>& names) -> i32 {
                if (names.empty()) {
                    return -1;
                }
                for (usize i = 0; i < set_names.size(); ++i) {
                    if (set_names[i] == names) {
                        return static_cast<i32>(i);
                    }
                }
                std::vector<u8> states(registry.state_count(), 0);
                for (const std::string& n : names) {
                    bool found = false;
                    for (const world::VoxelType& o : registry.types()) {
                        if (n.find(':') != std::string::npos
                                ? o.name == n
                                : std::ranges::find(o.behavior.tags, n) != o.behavior.tags.end()) {
                            found = true;
                            std::fill_n(states.begin() + o.first_state, o.state_count, u8{1});
                        }
                    }
                    if (!found) {
                        fail(std::format("no type and no tag '{}'", n));
                    }
                }
                set_names.push_back(names);
                m_sets.push_back(std::move(states));
                return static_cast<i32>(m_sets.size() - 1);
            };
            const auto state = [&](const std::string& name) {
                world::VoxelState s = world::kAir;
                std::string why;
                if (!name.empty() && !registry.find_state(name, &s, &why)) {
                    fail(why);
                }
                return u32{s};
            };
            Rule r;
            const f64 p = static_cast<f64>(kBeat) / (static_cast<f64>(c.every) * tick_rate);
            r.chance = static_cast<u64>(std::min(1.0, p) * 4294967296.0);
            r.light = c.light;
            r.dark = c.dark;
            r.covered = c.covered;
            r.rain = c.rain;
            r.within = c.within;
            r.on = set(c.on);
            r.near = set(c.near);
            r.far = set(c.far);
            u32 to = u32{world::kAir};
            const world::VoxelProperty* next = nullptr;
            if (!c.next.empty()) {
                const auto it = std::ranges::find(t.properties, c.next, &world::VoxelProperty::name);
                if (it == t.properties.end()) {
                    fail(std::format("'next' names an unknown property '{}'", c.next));
                    continue;
                }
                next = &*it;
            } else if (!c.structure.empty()) {
                r.act = Act::Grow;
                r.to = static_cast<u32>(std::ranges::find(m_structures, c.structure) - m_structures.begin());
                if (r.to == m_structures.size()) {
                    m_structures.push_back(c.structure);
                }
            } else if (!c.spread.empty()) {
                r.act = Act::Spread;
                r.target = set(c.spread);
            } else if (c.burn) {
                r.act = Act::Burn;
            } else if (!c.ignite.empty()) {
                r.act = Act::Ignite;
                r.to = state(c.ignite);
            } else {
                to = state(c.to);
            }
            if (!c.without.empty()) {
                r.act = Act::Alone;
                r.target = set(c.without);
                for (u32 s = 0; r.target >= 0 && s < m_support.size(); ++s) {
                    m_support[s] |= m_sets[static_cast<usize>(r.target)][s];
                }
            }
            for (const auto& [property, value] : c.when) {
                const auto q = std::ranges::find(t.properties, property, &world::VoxelProperty::name);
                if (q == t.properties.end() || std::ranges::find(q->values, value) == q->values.end()) {
                    fail(std::format("'when': there is no {} = {}", property, value));
                }
            }
            if (errors->size() != before) {
                continue;
            }
            const u32 index = static_cast<u32>(m_rules.size());
            m_rules.push_back(r);
            for (u32 i = 0; i < t.state_count; ++i) {
                // The last property varies fastest (VoxelRegistry).
                u32 rest = i, stride = 1, next_stride = 0;
                bool fits = true;
                for (usize k = t.properties.size(); k-- > 0;) {
                    const world::VoxelProperty& q = t.properties[k];
                    const u32 n = static_cast<u32>(q.values.size()), v = rest % n;
                    rest /= n;
                    for (const auto& [property, value] : c.when) {
                        fits = fits && (property != q.name || value == q.values[v]);
                    }
                    if (&q == next) {
                        next_stride = stride;
                        fits = fits && v + 1 < n;
                    }
                    stride *= n;
                }
                if (!fits) {
                    continue;
                }
                const u32 s = t.first_state + i;
                of[s].push_back({index, next                                         ? s + next_stride
                                        : r.act == Act::Spread || r.act == Act::Burn ? u32{t.default_state}
                                                                                     : to});
                m_kinds[s] |= r.act == Act::Alone ? kAlone : kActive;
            }
        }
    }
    for (u32 s = 0; s < of.size(); ++s) {
        m_of[s] = {static_cast<u32>(m_state_rules.size()), static_cast<u32>(of[s].size())};
        m_state_rules.insert(m_state_rules.end(), of[s].begin(), of[s].end());
    }
    m_any = !m_state_rules.empty();
    return errors->size() == before;
}

void Life::clear() {
    for (auto& phase : m_chunks) {
        phase.clear();
    }
}

usize Life::chunks() const {
    usize n = 0;
    for (const auto& phase : m_chunks) {
        n += phase.size();
    }
    return n;
}

u32 Life::phase_of(u64 key) {
    return static_cast<u32>(mix(key) & (kBeat - 1));
}

bool Life::tracks(u64 key) const {
    return m_chunks[phase_of(key)].contains(key);
}

u8 Life::kinds_in(const world::Chunk& c) const {
    const world::ChannelData* d = c.channel(world::kBlocks);
    const voxel::Brick* b = d ? d->brick() : nullptr;
    if (!b) {
        return m_kinds[world::kAir];
    }
    u8 kinds = 0;
    u16 v = 0;
    if (b->mode() == voxel::Brick::Mode::Paletted) {
        for (const u16 s : b->palette()) { // may name values that are gone: a needless look at most
            kinds |= m_kinds[s];
        }
    } else if (b->uniform_value(&v)) {
        kinds = m_kinds[v];
    } else {
        for (const u16 s : b->raw()) {
            kinds |= m_kinds[s];
        }
    }
    return kinds;
}

void Life::arrive(world::VoxelWorld& w, u64 key, u64 tick) {
    world::Chunk* c = w.resolve(w.find_chunk(voxel::brick_from_key(key)));
    if (!m_any || !c || kinds_in(*c) == 0) {
        return;
    }
    if (c->lived() == 0 || c->lived() > tick) {
        c->set_lived(tick);
    }
    m_chunks[phase_of(key)][key].disturbed |= c->modified(); // something was going on when it left
}

void Life::look_at_all(world::VoxelWorld& w, u64 tick) {
    for (const world::ChunkHandle h : w.sorted_chunks()) {
        arrive(w, voxel::brick_key(w.resolve(h)->coord()), tick);
    }
}

void Life::wake(world::VoxelWorld& w, const world::ChangeLog& log, u64 tick) {
    const auto want = [&](u64 key) {
        const IVec3 c = voxel::brick_from_key(key);
        for (i32 i = 0; i < 27; ++i) {
            const IVec3 n = c + IVec3{i % 3 - 1, i / 9 - 1, i / 3 % 3 - 1};
            const world::Chunk* chunk = w.resolve(w.find_chunk(n));
            if (chunk && (kinds_in(*chunk) & (n == c ? kActive | kAlone : kAlone)) != 0) {
                return true;
            }
        }
        return false;
    };
    const auto track = [&](IVec3 chunk) -> Entry* {
        const u64 key = voxel::brick_key(chunk);
        std::map<u64, Entry>& phase = m_chunks[phase_of(key)];
        const auto it = phase.find(key);
        if (it != phase.end()) {
            return &it->second;
        }
        world::Chunk* c = w.resolve(w.find_chunk(chunk));
        if (!c || kinds_in(*c) == 0) {
            return nullptr;
        }
        c->set_lived(tick); // nothing lived here before
        return &phase[key];
    };
    IVec3 last{INT32_MIN, 0, 0};
    log.deliver_where(w, u64{1} << world::kBlocks, want, [&](const world::VoxelChange* changes, u32 n) {
        for (u32 i = 0; i < n; ++i) {
            const world::VoxelChange& c = changes[i];
            const IVec3 chunk = world::VoxelWorld::chunk_of(c.pos);
            if (m_kinds[c.new_value] != 0 && !(chunk == last)) {
                last = chunk;
                (void)track(chunk);
            }
            const bool lost = m_support[c.old_value] != 0 && m_support[c.new_value] == 0;
            if (!lost && ((m_kinds[c.old_value] | m_kinds[c.new_value]) & kAlone) == 0) {
                continue;
            }
            constexpr i32 kReach = 8; // the most `within` of a rule with `without`
            const IVec3 a = world::VoxelWorld::chunk_of(c.pos - IVec3{kReach, kReach, kReach});
            const IVec3 b = world::VoxelWorld::chunk_of(c.pos + IVec3{kReach, kReach, kReach});
            for (i32 y = a.y; y <= b.y; ++y) {
                for (i32 z = a.z; z <= b.z; ++z) {
                    for (i32 x = a.x; x <= b.x; ++x) {
                        if (Entry* e = track({x, y, z})) {
                            e->disturbed = true;
                        }
                    }
                }
            }
        }
        return true;
    });
}

// Whether the conditions of the rule are met at `p`.
bool Life::holds(Reader& r, const Rule& rule, IVec3 p) const {
    if (rule.on >= 0 && !in(rule.on, r.get(p - kUp))) {
        return false;
    }
    if (rule.covered >= 0 && r.blocks_light(r.get(p + kUp)) != (rule.covered != 0)) {
        return false;
    }
    if (rule.rain >= 0 && r.rained_on(r.blocks_light(r.get(p)) ? p + kUp : p) != (rule.rain != 0)) {
        return false;
    }
    const auto around = [&](i32 set) {
        for (i32 y = -1; y <= 1; ++y) {
            for (i32 z = -rule.within; z <= rule.within; ++z) {
                for (i32 x = -rule.within; x <= rule.within; ++x) {
                    if (in(set, r.get(p + IVec3{x, y, z}))) {
                        return true;
                    }
                }
            }
        }
        return false;
    };
    if ((rule.near >= 0 && !around(rule.near)) || (rule.far >= 0 && around(rule.far))) {
        return false;
    }
    if (rule.light >= 0 || rule.dark >= 0) { // last: the dearest. A solid block is lit from above
        const i32 light = r.light(r.blocks_light(r.get(p)) ? p + kUp : p);
        return (rule.light < 0 || light >= rule.light) && (rule.dark < 0 || light <= rule.dark);
    }
    return true;
}

void Life::run_cell(Reader& r, Task& t, u64 seed, IVec3 p, u32 state) const {
    const u64 place = hash3(seed ^ kSalt, p.x, p.y, p.z);
    const u32 was = state;
    u32 refused = 0; // rules of this state whose conditions fail: they will not change meanwhile
    for (i64 beat = t.first; beat <= t.last; ++beat) {
        const auto [first, count] = m_of[state];
        const u32 all = count >= 32 ? ~u32{0} : (u32{1} << count) - 1;
        if (count == 0 || refused == all) {
            break;
        }
        for (u32 k = 0; k < count; ++k) {
            const StateRule sr = m_state_rules[first + k];
            const Rule& rule = m_rules[sr.rule];
            const bool alone = rule.act == Act::Alone;
            const bool neighbours =
                rule.act == Act::Spread || rule.act == Act::Burn || rule.act == Act::Ignite || rule.rain == 1;
            if (alone || (neighbours && !t.once)) {
                refused |= u32{1} << (k & 31);
                continue;
            }
            if ((refused >> (k & 31) & 1) != 0 || (neighbours && beat != t.last)) {
                continue;
            }
            const u64 h = mix(place + static_cast<u64>(beat) * 0x9E37'79B9'7F4A'7C15ull + k);
            if ((h & 0xFFFF'FFFFu) >= rule.chance) {
                continue;
            }
            u64 luck = mix(h);
            if (rule.act == Act::Spread) {
                const IVec3 q = p + IVec3{static_cast<i32>(luck % 3) - 1, static_cast<i32>(luck / 3 % 3) - 1,
                                          static_cast<i32>(luck / 9 % 3) - 1};
                if (in(rule.target, r.get(q)) && holds(r, rule, q)) {
                    t.found.edits.push_back({q, world::kBlocks, sr.to});
                }
                continue;
            }
            if (!holds(r, rule, p)) {
                refused |= u32{1} << (k & 31);
                continue;
            }
            if (rule.act == Act::Burn) {
                IVec3 fuel[26];
                u32 n = 0;
                for (i32 i = 0; i < 27; ++i) {
                    const IVec3 q = p + IVec3{i % 3 - 1, i / 9 - 1, i / 3 % 3 - 1};
                    if (i != 13 && m_flammable[r.get(q)] != 0) {
                        fuel[n++] = q;
                    }
                }
                const u64 dies = mix(luck + 1);
                if (n != 0) {
                    const IVec3 q = fuel[luck % n];
                    if ((luck >> 32) % 100 < m_flammable[r.get(q)]) {
                        t.found.edits.push_back({q, world::kBlocks, sr.to});
                    }
                }
                if (n == 0 || dies % 8 == 0) {
                    t.found.edits.push_back({p, world::kBlocks, u32{world::kAir}});
                    return;
                }
                continue;
            }
            if (rule.act == Act::Ignite) {
                const IVec3 q = p + IVec3{static_cast<i32>(luck % 3) - 1, static_cast<i32>(luck / 3 % 3),
                                          static_cast<i32>(luck / 9 % 3) - 1};
                u32 heat = 0;
                for (const IVec3 f : kFaces) {
                    heat = std::max<u32>(heat, m_flammable[r.get(q + f)]);
                }
                if (r.get(q) == world::kAir && (luck >> 32) % 100 < heat) {
                    t.found.edits.push_back({q, world::kBlocks, rule.to});
                }
                continue;
            }
            if (rule.act == Act::Grow) {
                t.found.grown.push_back({p, state, rule.to, luck});
                if (state != was) {
                    t.found.edits.push_back({p, world::kBlocks, state});
                }
                return;
            }
            state = sr.to;
            refused = 0;
            break; // one step per beat
        }
    }
    if (state != was) {
        t.found.edits.push_back({p, world::kBlocks, state});
    }
}

// Blocks with `without`: how far they are from a support, going only over blocks of the same rule.
void Life::run_alone(Reader& r, Task& t, u64 seed, const u16* states) const {
    const world::VoxelWorld& w = r.world();
    const IVec3 c = t.chunk->coord();
    const IVec3 o{c.x * voxel::kBrickSize, c.y * voxel::kBrickSize, c.z * voxel::kBrickSize};
    std::vector<u32> rules;
    for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
        if ((m_kinds[states[i]] & kAlone) != 0) {
            const auto [first, count] = m_of[states[i]];
            for (u32 k = 0; k < count; ++k) {
                const u32 rule = m_state_rules[first + k].rule;
                if (m_rules[rule].act == Act::Alone && std::ranges::find(rules, rule) == rules.end()) {
                    rules.push_back(rule);
                }
            }
        }
    }
    std::vector<u32> around;
    std::vector<u8> far;
    std::vector<u32> queue;
    for (const u32 index : rules) {
        const Rule& rule = m_rules[index];
        const i32 reach = rule.within, side = voxel::kBrickSize + 2 * reach;
        const IBox box{
            o - IVec3{reach, reach, reach},
            o + IVec3{voxel::kBrickMask + reach, voxel::kBrickMask + reach, voxel::kBrickMask + reach}};
        around.resize(box.volume());
        const bool loaded = w.read_box(box, world::kBlocks, around.data()); // X, then Z, then Y
        far.assign(around.size(), 255);
        queue.clear();
        const auto same = [&](u32 s) {
            const auto [first, count] = m_of[s];
            for (u32 k = 0; k < count; ++k) {
                if (m_state_rules[first + k].rule == index) {
                    return true;
                }
            }
            return false;
        };
        for (u32 i = 0; i < around.size(); ++i) {
            bool support = in(rule.target, around[i]);
            if (!support && !loaded) { // what is not there may hold them
                const i32 n = static_cast<i32>(i);
                const IVec3 p = box.min + IVec3{n % side, n / (side * side), n / side % side};
                const IVec3 chunk = world::VoxelWorld::chunk_of(p);
                support = w.chunk_in_world(chunk) && !w.find_chunk(chunk).valid();
                t.found.alone |= support; // look again when it is there
            }
            if (support) {
                far[i] = 0;
                queue.push_back(i);
            }
        }
        for (usize at = 0; at < queue.size(); ++at) {
            const i32 n = static_cast<i32>(queue[at]);
            const u8 d = far[queue[at]];
            if (d >= reach) {
                continue;
            }
            const i32 x = n % side, z = n / side % side, y = n / (side * side);
            for (i32 i = 0; i < 27; ++i) {
                const i32 qx = x + i % 3 - 1, qz = z + i / 3 % 3 - 1, qy = y + i / 9 - 1;
                if (std::min({qx, qy, qz}) < 0 || std::max({qx, qy, qz}) >= side) {
                    continue;
                }
                const u32 q = static_cast<u32>(qx + side * (qz + side * qy));
                if (far[q] == 255 && same(around[q])) {
                    far[q] = static_cast<u8>(d + 1);
                    queue.push_back(q);
                }
            }
        }
        for (i32 y = 0; y < voxel::kBrickSize; ++y) {
            for (i32 z = 0; z < voxel::kBrickSize; ++z) {
                for (i32 x = 0; x < voxel::kBrickSize; ++x) {
                    const u32 i = static_cast<u32>(x + reach + side * (z + reach + side * (y + reach)));
                    const IVec3 p = o + IVec3{x, y, z};
                    if (far[i] != 255 || !t.box.contains(p) || !same(around[i])) {
                        continue;
                    }
                    const u64 place = hash3(seed ^ kSalt, p.x, p.y, p.z);
                    bool goes = false;
                    for (i64 beat = t.first; beat <= t.last && !goes; ++beat) {
                        const u64 h = mix(place + static_cast<u64>(beat) * 0x9E37'79B9'7F4A'7C15ull + 31);
                        goes = (h & 0xFFFF'FFFFu) < rule.chance;
                    }
                    if (!goes) {
                        t.found.alone = true;
                        continue;
                    }
                    const auto [first, count] = m_of[around[i]];
                    for (u32 k = 0; k < count; ++k) {
                        if (m_state_rules[first + k].rule == index) {
                            t.found.edits.push_back({p, world::kBlocks, m_state_rules[first + k].to});
                        }
                    }
                }
            }
        }
    }
}

void Life::run(Task& t, const Job& job) const {
    const u8 kinds = kinds_in(*t.chunk);
    if ((kinds & kActive) == 0 && !(t.disturbed && (kinds & kAlone) != 0)) {
        return;
    }
    const world::ChannelData* d = t.chunk->channel(world::kBlocks);
    if (!d || !d->brick()) {
        return;
    }
    std::vector<u16> states(voxel::kBrickVolume);
    d->brick()->decode(states.data());
    Reader r(*job.world, job.light, job.raining);
    const IVec3 c = t.chunk->coord();
    const IVec3 o{c.x * voxel::kBrickSize, c.y * voxel::kBrickSize, c.z * voxel::kBrickSize};
    if ((kinds & kActive) != 0) {
        for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
            if ((m_kinds[states[i]] & kActive) == 0) {
                continue;
            }
            const IVec3 p =
                o + IVec3{static_cast<i32>(i & 31), static_cast<i32>(i >> 10), static_cast<i32>(i >> 5 & 31)};
            if (t.box.contains(p)) {
                run_cell(r, t, job.seed, p, states[i]);
            }
        }
    }
    if (t.disturbed && (kinds & kAlone) != 0) {
        run_alone(r, t, job.seed, states.data());
    }
}

void Life::finish(std::vector<Task>& tasks, world::EditBuffer* out, std::vector<Growth>* grown) {
    for (Task& t : tasks) { // in the order of the chunks, whoever ran them
        if (!t.found.edits.empty()) {
            out->add(t.found.edits.data(), static_cast<u32>(t.found.edits.size()));
        }
        grown->insert(grown->end(), t.found.grown.begin(), t.found.grown.end());
        m_changed += t.found.edits.size() + t.found.grown.size();
        m_beats_done += static_cast<u64>(t.last - t.first + 1);
    }
}

void Life::step(world::VoxelWorld& w, std::span<const world::LightTraits> light, u64 seed, u64 tick,
                jobs::Pool* pool, world::EditBuffer* out, std::vector<Growth>* grown, bool raining) {
    const u32 phase = static_cast<u32>(tick % kBeat);
    std::map<u64, Entry>& due = m_chunks[phase];
    if (due.empty()) {
        return;
    }
    m_tasks.clear();
    const i64 now = floor_div(static_cast<i64>(tick) - phase, kBeat);
    for (auto it = due.begin(); it != due.end();) {
        world::Chunk* c = w.resolve(w.find_chunk(voxel::brick_from_key(it->first)));
        const u8 kinds = c ? kinds_in(*c) : u8{0};
        if (kinds == 0) {
            it = due.erase(it);
            continue;
        }
        if ((kinds & kActive) == 0 && !it->second.disturbed) { // a forest nobody touched
            c->set_lived(tick);
            ++it;
            continue;
        }
        const i64 last = floor_div(static_cast<i64>(c->lived()) - phase, kBeat);
        const IVec3 o{c->coord().x * voxel::kBrickSize, c->coord().y * voxel::kBrickSize,
                      c->coord().z * voxel::kBrickSize};
        if (last < now) {
            m_tasks.push_back({c,
                               std::max(last + 1, now - kMaxMissed + 1),
                               now,
                               it->second.disturbed,
                               {o, o + IVec3{voxel::kBrickMask, voxel::kBrickMask, voxel::kBrickMask}},
                               true,
                               {}});
        }
        ++it;
    }
    if (m_tasks.size() > kChunksPerTick) { // those that waited longest
        const auto key = [](const Task& t) { return std::pair(t.first, voxel::brick_key(t.chunk->coord())); };
        std::ranges::sort(m_tasks, {}, key);
        m_tasks.resize(kChunksPerTick);
        std::ranges::sort(m_tasks, {}, [](const Task& t) { return voxel::brick_key(t.chunk->coord()); });
    }
    Job job{this, &w, light, seed, &m_tasks, raining};
    const auto run_some = [](u32 begin, u32 end, void* user) {
        const Job& j = *static_cast<const Job*>(user);
        for (u32 i = begin; i < end; ++i) {
            j.self->run((*j.tasks)[i], j);
        }
    };
    const u32 n = static_cast<u32>(m_tasks.size());
    pool ? pool->parallel_for(n, 1, run_some, &job) : run_some(0, n, &job);
    for (const Task& t : m_tasks) {
        t.chunk->set_lived(tick);
        if (t.disturbed && !t.found.alone) {
            due[voxel::brick_key(t.chunk->coord())].disturbed = false;
        }
    }
    finish(m_tasks, out, grown);
}

void Life::hurry(world::VoxelWorld& w, std::span<const world::LightTraits> light, u64 seed, u64 tick,
                 const IBox& box, i64 beats, jobs::Pool* pool, world::EditBuffer* out,
                 std::vector<Growth>* grown) {
    std::vector<Task> tasks;
    const i64 now = static_cast<i64>(tick / kBeat);
    w.for_loaded(box, [&](world::ChunkHandle h, const world::Chunk&, const IBox& part) {
        tasks.push_back({w.resolve(h), now + 1, now + std::min(beats, kMaxMissed), true, part, false, {}});
    });
    Job job{this, &w, light, seed, &tasks};
    const auto run_some = [](u32 begin, u32 end, void* user) {
        const Job& j = *static_cast<const Job*>(user);
        for (u32 i = begin; i < end; ++i) {
            j.self->run((*j.tasks)[i], j);
        }
    };
    const u32 n = static_cast<u32>(tasks.size());
    pool ? pool->parallel_for(n, 1, run_some, &job) : run_some(0, n, &job);
    finish(tasks, out, grown);
}

} // namespace vf::sim

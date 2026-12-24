#include "app/creatures.h"

#include "app/creature_tools.h"
#include "app/day.h"
#include "app/engine.h"
#include "app/physics.h"
#include "app/toml_json.h"
#include "core/log.h"
#include "core/noise.h"
#include "core/profiler.h"
#include "core/strings.h"
#include "world/cells.h"
#include "world/light_probe.h"
#include "world/voxel_content.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <yyjson.h>

namespace vf {
namespace creature {

IVec3 cell_of(const VfDVec3& p) {
    return {static_cast<i32>(std::floor(p.x)), static_cast<i32>(std::floor(p.y)),
            static_cast<i32>(std::floor(p.z))};
}

f32 brightness(const VfEngine& e, world::LightProbe& probe, const VfDVec3& at) { // 0..15
    u8 l[4] = {};
    (void)probe.read(cell_of(at), l);
    const VfDay* day = day_of(const_cast<VfEngine&>(e));
    return std::max(static_cast<f32>(l[0]) * (day ? day->daylight : 1.0f),
                    static_cast<f32>(std::max({l[1], l[2], l[3]})));
}

bool hour_fits(const VfEngine& e, f32 from, f32 to) {
    const VfDay* day = day_of(const_cast<VfEngine&>(e));
    if (from < 0 || !day) {
        return true;
    }
    const f32 h = static_cast<f32>(day->hour);
    return from <= to ? h >= from && h < to : h >= from || h < to;
}
bool light_fits(f32 bright, i32 light, i32 dark) {
    return (light < 0 || bright >= static_cast<f32>(light)) && (dark < 0 || bright <= static_cast<f32>(dark));
}

f32 roll(u64* dice) { // 0..1
    *dice = *dice * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<f32>(noise::mix(*dice) >> 40) / static_cast<f32>(1u << 24);
}
f32 roll(u64* dice, f32 lo, f32 hi) {
    return lo + (hi - lo) * roll(dice);
}

// The floor closest to the height of `p` in its column.
bool floor_at(world::Cells& cells, const nav::Walker& w, VfDVec3* p, i32 reach) {
    const IVec3 c = cell_of(*p);
    for (i32 i = 0; i <= 2 * reach; ++i) {
        const i32 y = c.y + ((i & 1) != 0 ? (i + 1) / 2 : -i / 2);
        f32 floor = 0;
        if (nav::stand(cells, w, {c.x, y, c.z}, &floor)) {
            *p = {c.x + 0.5, static_cast<f64>(y) + static_cast<f64>(floor), c.z + 0.5};
            return true;
        }
    }
    return false;
}

} // namespace creature
namespace {

using namespace creature;
using Act = CreatureRule::Act;

constexpr f32 kPi = 3.14159265f;
constexpr f32 kStepNoise = 2;        // metres a step is heard, per metre per second
constexpr u32 kCandidates = 8;       // nearest ones that are looked at in one thought
constexpr f32 kMaxSense = 64;        // metres
constexpr u32 kFlagReady = 1u << 31; // home and dice are set

// ---- files ----

struct Reader {
    const toml::table& t;
    std::string* why;
    std::vector<std::string_view> known;

    const toml::node* get(std::string_view key) {
        known.push_back(key);
        return t.get(key);
    }
    bool number(std::string_view key, f32 lo, f32 hi, f32* out) {
        const toml::node* n = get(key);
        if (!n) {
            return true;
        }
        const f64 v = n->is_number() ? n->value_or(NAN) : NAN;
        if (!(v >= static_cast<f64>(lo) && v <= static_cast<f64>(hi))) {
            *why = std::format("needs '{}' as a number {}..{}", key, lo, hi);
            return false;
        }
        *out = static_cast<f32>(v);
        return true;
    }
    bool range(std::string_view key, f32 lo, f32 hi, f32* a, f32* b) {
        const toml::node* n = get(key);
        if (!n) {
            return true;
        }
        const toml::array* p = n->as_array();
        const auto one = [](const toml::node* v) {
            return v && v->is_number() ? v->value_or(NAN) : f64{NAN};
        };
        const f64 x = p ? (p->size() == 2 ? one(p->get(0)) : NAN) : one(n);
        const f64 y = p ? (p->size() == 2 ? one(p->get(1)) : NAN) : x;
        if (!(x >= static_cast<f64>(lo) && y <= static_cast<f64>(hi) && x <= y)) {
            *why = std::format("needs '{}' as a number or [from, to], {}..{}", key, lo, hi);
            return false;
        }
        *a = static_cast<f32>(x);
        *b = static_cast<f32>(y);
        return true;
    }
    bool hours(f32* a, f32* b) { // [20, 5] goes over midnight
        const toml::node* n = get("hours");
        if (!n) {
            return true;
        }
        const toml::array* p = n->as_array();
        const auto ok = [](const toml::node& v) {
            const f64 h = v.is_number() ? v.value_or(NAN) : NAN;
            return h >= 0 && h <= 24;
        };
        if (!p || p->size() != 2 || !ok(*p->get(0)) || !ok(*p->get(1))) {
            *why = "needs 'hours' as [from, to], each 0..24";
            return false;
        }
        *a = static_cast<f32>(p->get(0)->value_or(0.0));
        *b = static_cast<f32>(p->get(1)->value_or(0.0));
        return true;
    }
    bool level(std::string_view key, i32* out) {
        const toml::node* n = get(key);
        if (!n) {
            return true;
        }
        const auto v = n->value_exact<i64>();
        if (!v || *v < 0 || *v > 15) {
            *why = std::format("needs '{}' as a whole number 0..15", key);
            return false;
        }
        *out = static_cast<i32>(*v);
        return true;
    }
    bool flag(std::string_view key, bool* out) {
        const toml::node* n = get(key);
        if (n && !n->is_boolean()) {
            *why = std::format("needs '{}' as true or false", key);
            return false;
        }
        *out = n ? n->value_or(false) : *out;
        return true;
    }
    bool text(std::string_view key, std::string* out) {
        const toml::node* n = get(key);
        if (n && (!n->is_string() || n->value_or(std::string()).empty())) {
            *why = std::format("needs '{}' as a text", key);
            return false;
        }
        *out = n ? n->value_or(std::string()) : *out;
        return true;
    }
    bool id(std::string_view key, VfStringId* out) {
        std::string s;
        if (!text(key, &s)) {
            return false;
        }
        *out = s.empty() ? *out : strings::intern(s);
        return true;
    }
    bool names(std::string_view key, std::vector<std::string>* out) { // "a" or ["a", "b"]
        const toml::node* n = get(key);
        if (!n) {
            return true;
        }
        if (const auto s = n->value_exact<std::string>()) {
            out->push_back(*s);
            return true;
        }
        const toml::array* a = n->as_array();
        bool ok = a && !a->empty();
        for (usize i = 0; ok && i < a->size(); ++i) {
            const auto s = a->get(i)->value_exact<std::string>();
            ok = s.has_value();
            out->push_back(s.value_or(""));
        }
        if (!ok) {
            *why = std::format("needs '{}' as a name or a list of names", key);
        }
        return ok;
    }
    bool done() { // the rest is a mistake
        for (const auto& [k, n] : t) {
            if (std::ranges::find(known, k.str()) == known.end()) {
                std::string list;
                for (const std::string_view s : known) {
                    list += (list.empty() ? "" : ", ") + std::string(s);
                }
                *why = std::format("has an unknown key '{}' (known: {})", k.str(), list);
                return false;
            }
        }
        return true;
    }
};

bool read_rule(const toml::table& t, CreatureRule* r, std::string* why) {
    Reader in{t, why, {}};
    std::string act;
    std::vector<std::string> who;
    if (!in.text("do", &act)) {
        return false;
    }
    constexpr const char* kActs[] = {"flee", "chase", "search", "wander", "rest"};
    const auto it =
        std::ranges::find(kActs, std::string_view(act), [](const char* s) { return std::string_view(s); });
    if (it == std::end(kActs)) {
        *why = "needs 'do' as flee, chase, search, wander or rest";
        return false;
    }
    r->act = static_cast<Act>(it - std::begin(kActs));
    r->name = strings::intern(act);
    r->lose = r->act == Act::Search ? 10.0f : 3.0f;
    bool ok = in.id("name", &r->name) && in.id("clip", &r->clip) && in.level("light", &r->light) &&
              in.level("dark", &r->dark) && in.hours(&r->hour_from, &r->hour_to) &&
              in.flag("scared", &r->scared);
    if (r->act != Act::Rest) {
        ok = ok && in.number("speed", 0.1f, 20, &r->speed);
    }
    if (r->act <= Act::Search) {
        ok = ok && in.names("who", &who) && in.number("within", 0, 1000, &r->within) &&
             in.number("lose", 0, 600, &r->lose);
    }
    if (r->act == Act::Flee) {
        r->until = -1;
        ok = ok && in.number("until", 0, 1000, &r->until);
        r->until = r->until < 0 ? r->within * 1.5f : std::max(r->until, r->within);
    } else if (r->act == Act::Chase) {
        ok = ok && in.range("keep", 0, 64, &r->keep_lo, &r->keep_hi) && in.flag("surround", &r->surround);
        r->keep_lo = r->keep_lo == r->keep_hi ? 0 : r->keep_lo; // one number: up to there
    } else if (r->act == Act::Wander) {
        ok = ok && in.number("radius", 1, 64, &r->radius) &&
             in.range("pause", 0, 600, &r->pause_lo, &r->pause_hi);
    }
    if (!ok || !in.done()) {
        return false;
    }
    if (r->speed <= 0 && r->act != Act::Rest) {
        *why = "needs 'speed', metres per second";
        return false;
    }
    if (r->act <= Act::Search && who.empty() && !r->scared) {
        *why = "needs 'who', the sides it is about (or scared = true)";
        return false;
    }
    for (const std::string& s : who) {
        r->who.push_back(strings::intern(s));
    }
    return true;
}

bool read_spawn(const toml::table& t, CreatureSpawn* s, std::string* why) {
    Reader in{t, why, {}};
    f32 most = 8, lo = 1, hi = 1;
    s->on = true;
    if (!in.number("every", 0.1f, 3600, &s->every) || !in.number("most", 1, 1000, &most) ||
        !in.range("distance", 4, 200, &s->near, &s->far) || !in.range("group", 1, 32, &lo, &hi) ||
        !in.level("light", &s->light) || !in.level("dark", &s->dark) ||
        !in.hours(&s->hour_from, &s->hour_to) || !in.names("on", &s->ground) || !in.done()) {
        return false;
    }
    s->most = static_cast<u32>(most);
    s->group_lo = static_cast<u32>(lo);
    s->group_hi = static_cast<u32>(hi);
    return true;
}

bool read_kind(const toml::table& t, CreatureKind* k, std::string* why) {
    Reader in{t, why, {}};
    if (!in.id("model", &k->model) || !in.id("side", &k->side) ||
        !in.number("width", 0.1f, 4, &k->body.width) || !in.number("height", 0.1f, 8, &k->body.height) ||
        !in.number("step", 0, 1, &k->body.step) || !in.number("climb", 0, 20, &k->body.climb) ||
        !in.number("jump", 0, 1.25f, &k->jump) || !in.number("drop", 0, 16, &k->drop) ||
        !in.number("turn", 10, 3600, &k->turn) || !in.number("sight", 0, kMaxSense, &k->sight) ||
        !in.number("angle", 1, 360, &k->angle) || !in.number("in_dark", 0, 1, &k->in_dark) ||
        !in.number("hearing", 0, 10, &k->hearing) || !in.number("calls", 0, kMaxSense, &k->calls) ||
        !in.number("despawn", 0, 1000, &k->despawn) || !in.flag("persistent", &k->persistent)) {
        return false;
    }
    const auto inner = [&](const char* key, auto&& read) {
        const toml::node* n = in.get(key);
        if (!n) {
            return true;
        }
        if (!n->is_table()) {
            *why = std::format("needs '{}' as a table", key);
            return false;
        }
        if (!read(*n->as_table())) {
            *why = std::format("'{}' {}", key, *why);
            return false;
        }
        return true;
    };
    if (!inner("clips",
               [&](const toml::table& c) {
                   Reader r{c, why, {}};
                   return r.id("idle", &k->idle) && r.id("walk", &k->walk) && r.id("run", &k->run) &&
                          r.done();
               }) ||
        !inner("spawn", [&](const toml::table& s) { return read_spawn(s, &k->spawn, why); }) ||
        !inner("with", [&](const toml::table& w) {
            JsonWriter json;
            write_json(json, w);
            k->with = json.str();
            return true;
        })) {
        return false;
    }
    if (const toml::node* n = in.get("behaviour")) {
        const toml::array* a = n->as_array();
        if (!a || a->empty() || a->size() > 32) {
            *why = "needs 'behaviour' as 1..32 tables, the first that fits is done: [{ do = \"wander\", "
                   "speed = 1 }]";
            return false;
        }
        for (usize i = 0; i < a->size(); ++i) {
            const toml::table* r = a->get(i)->as_table();
            *why = "must be a table";
            if (!r || !read_rule(*r, &k->rules.emplace_back(), why)) {
                *why = std::format("behaviour {} {}", i + 1, *why);
                return false;
            }
        }
    }
    if (!in.done()) {
        return false;
    }
    why->clear();
    if (k->spawn.on && k->despawn > 0 && k->despawn <= k->spawn.far) {
        *why = "needs 'despawn' farther than the 'distance' it appears at";
    }
    return why->empty();
}

// ---- senses ----

struct Seen { // somebody with core:side
    VfEntity id = 0;
    VfDVec3 pos{};
    VfStringId side = 0;
    f32 height = 1, visible = 1, noise = 0; // of its steps, metres
};
struct Noise {
    VfDVec3 pos{};
    VfEntity who = 0;
    f32 loud = 0;
};

f64 apart(const VfDVec3& a, const VfDVec3& b) {
    return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
}

template <class T> const T* read(const VfEngine& e, VfEntity id, VfComponentId c) {
    return static_cast<const T*>(e.world.get(id, *e.world.component(c)));
}

// Nothing solid in between. Grass and flowers do not hide.
bool in_sight(const VfEngine& e, VfDVec3 from, const VfDVec3& to) {
    const VfVec3 dir{static_cast<f32>(to.x - from.x), static_cast<f32>(to.y - from.y),
                     static_cast<f32>(to.z - from.z)};
    f64 left = apart(from, to);
    const f64 all = left;
    if (all < 0.01) {
        return true;
    }
    for (int i = 0; i < 32 && left > 0.01; ++i) {
        VfRayHit hit;
        if (!cast_ray(e, {from, dir, static_cast<f32>(left), 0, VF_RAY_BLOCKS, 0}, &hit)) {
            return true;
        }
        if ((e.voxels.registry.flags(static_cast<world::VoxelState>(hit.state)) & world::kVoxelSolid) != 0) {
            return false;
        }
        const f64 step = std::min(left, static_cast<f64>(hit.distance) + 0.3);
        from = {from.x + static_cast<f64>(dir.x) / all * step, from.y + static_cast<f64>(dir.y) / all * step,
                from.z + static_cast<f64>(dir.z) / all * step};
        left -= step;
    }
    return true;
}

struct Row {
    VfEntity id;
    VfMind* mind;
    VfWalk* walk;
    const VfTransform* at;
    VfVelocity* velocity;
    const VfBody* body;
    VfAnim* anim; // may be missing
    const CreatureKind* kind;
    bool thinks = false, fresh = false; // noticed somebody by itself that it had not in mind
    f32 angle = 0;                      // surround: where its place is
    u32 crowd = 0;                      // how many chase the same
};

struct Thinking {
    const VfEngine* e;
    std::vector<Row>* rows;
    const std::vector<Seen>* seen; // by id
    const std::vector<Noise>* noises;
};

const Seen* find(const std::vector<Seen>& all, VfEntity id) {
    const auto it =
        std::lower_bound(all.begin(), all.end(), id, [](const Seen& s, VfEntity v) { return s.id < v; });
    return it != all.end() && it->id == id ? &*it : nullptr;
}

u32 rank_of(const CreatureKind& k, VfStringId side) { // the first rule about this side; ~0: none
    for (u32 i = 0; i < k.rules.size(); ++i) {
        if (std::ranges::find(k.rules[i].who, side) != k.rules[i].who.end()) {
            return i;
        }
    }
    return ~0u;
}

void sense(const Thinking& t, Row& r, world::LightProbe& probe) {
    const VfEngine& e = *t.e;
    const CreatureKind& k = *r.kind;
    VfMind& m = *r.mind;
    const VfDVec3 at = r.at->pos;
    const VfDVec3 eye{at.x, at.y + static_cast<f64>(r.body->height) * 0.85, at.z};
    VfNearHit hits[kCandidates];
    const f32 reach = std::max(k.sight, k.hearing > 0 ? kMaxSense : 0.0f);
    const u32 n = reach <= 0 ? 0 : e.entities.index.near({at, reach, kCandidates}, hits, [&](VfEntity id) {
        const Seen* s = id != r.id ? find(*t.seen, id) : nullptr;
        return s && rank_of(k, s->side) != ~0u;
    });
    const Seen* best = nullptr;
    VfDVec3 where{};
    u32 best_rank = ~0u, how = 0;
    const auto notice = [&](const Seen& s, const VfDVec3& pos, u32 flag) {
        const u32 rank = rank_of(k, s.side);
        // The one it already has in mind, then the nearest: hits come in that order.
        if (rank < best_rank || (rank == best_rank && s.id == m.target)) {
            how = best == &s ? how | flag : flag;
            best = &s;
            best_rank = rank;
            where = pos;
        } else if (best == &s) {
            how |= flag;
        }
    };
    const f32 yaw = r.at->rot.y * kPi / 180;
    for (u32 i = 0; i < n; ++i) {
        const Seen& s = *find(*t.seen, hits[i].entity);
        const f32 far = hits[i].distance;
        f32 sight = k.sight * s.visible;
        if (far <= sight && k.in_dark < 1) {
            sight *=
                k.in_dark + (1 - k.in_dark) * brightness(e, probe, {s.pos.x, s.pos.y + 0.5, s.pos.z}) / 15;
        }
        const f64 dx = s.pos.x - at.x, dz = s.pos.z - at.z;
        const f32 off = std::remainder(static_cast<f32>(std::atan2(dx, dz)) - yaw, 2 * kPi);
        if (far <= sight && (std::abs(off) * 180 / kPi <= k.angle / 2 || far < 1) &&
            in_sight(e, eye, {s.pos.x, s.pos.y + static_cast<f64>(s.height) * 0.7, s.pos.z})) {
            notice(s, s.pos, VF_MIND_SEES);
        }
        if (far <= s.noise * k.hearing) {
            notice(s, s.pos, VF_MIND_HEARS);
        }
    }
    if (k.hearing > 0) {
        for (const Noise& x : *t.noises) {
            const Seen* s = x.who != r.id ? find(*t.seen, x.who) : nullptr;
            if (s && apart(x.pos, at) <= static_cast<f64>(x.loud * k.hearing) && rank_of(k, s->side) != ~0u) {
                notice(*s, x.pos, VF_MIND_HEARS);
            }
        }
    }
    m.flags &= ~(VF_MIND_SEES | VF_MIND_HEARS);
    if (best) {
        r.fresh = m.target != best->id || m.since > 1;
        m.target = best->id;
        m.known = where;
        m.since = 0;
        m.flags |= how;
    }
}

const CreatureRule* choose(const Thinking& t, const Row& r, world::LightProbe& probe) {
    const VfEngine& e = *t.e;
    const VfMind& m = *r.mind;
    const Seen* target = m.target != 0 ? find(*t.seen, m.target) : nullptr;
    const f32 far = static_cast<f32>(apart(m.known, r.at->pos));
    f32 bright = -1;
    for (const CreatureRule& rule : r.kind->rules) {
        if ((rule.scared && m.scared <= 0) || !hour_fits(e, rule.hour_from, rule.hour_to)) {
            continue;
        }
        if (rule.light >= 0 || rule.dark >= 0) {
            bright =
                bright < 0 ? brightness(e, probe, {r.at->pos.x, r.at->pos.y + 0.5, r.at->pos.z}) : bright;
            if (!light_fits(bright, rule.light, rule.dark)) {
                continue;
            }
        }
        if (rule.act <= Act::Search) {
            const bool knows =
                m.since >= 0 &&
                (rule.who.empty() || (target && std::ranges::find(rule.who, target->side) != rule.who.end()));
            const f32 within = rule.act == Act::Flee && m.doing == rule.name ? rule.until : rule.within;
            if (!knows || (!rule.scared && m.since > rule.lose) || far > within) {
                continue;
            }
        }
        return &rule;
    }
    return nullptr;
}

void go_to(Row& r, const VfDVec3& goal, f32 speed, f32 near) {
    r.walk->goal = goal;
    r.walk->speed = speed;
    r.walk->near = near;
    r.walk->on = 1;
}

void turn_to(const Row& r, const VfDVec3& p, f32 dt) {
    const f32 wanted = static_cast<f32>(std::atan2(p.x - r.at->pos.x, p.z - r.at->pos.z)) * 180 / kPi;
    const f32 left = std::remainder(wanted - r.at->rot.y, 360.0f) / dt;
    r.velocity->turn = std::clamp(left, -r.kind->turn, r.kind->turn);
}

// Away from `from`: straight on if there is ground, otherwise a bit aside.
bool away(world::Cells& cells, const Row& r, const VfDVec3& from, f64 metres, VfDVec3* to) {
    const VfDVec3 at = r.at->pos;
    const f64 dx = at.x - from.x, dz = at.z - from.z;
    const f64 straight =
        std::hypot(dx, dz) > 0.01 ? std::atan2(dx, dz) : static_cast<f64>(roll(&r.mind->dice, -kPi, kPi));
    const f64 side = roll(&r.mind->dice) < 0.5f ? 1 : -1;
    const nav::Walker w = walker_of(*r.body, *r.walk);
    for (const f64 off : {0.0, 0.5, -0.5, 1.0, -1.0, 1.5, -1.5}) {
        const f64 a = straight + off * side;
        *to = {at.x + std::sin(a) * metres, at.y, at.z + std::cos(a) * metres};
        if (floor_at(cells, w, to, 6)) {
            return true;
        }
    }
    return false;
}

void act(const Thinking& t, Row& r, const CreatureRule* rule) {
    const VfEngine& e = *t.e;
    VfMind& m = *r.mind;
    const VfStringId name = rule ? rule->name : 0;
    const bool begins = m.doing != name;
    if (begins) {
        for (const CreatureRule& x : r.kind->rules) {
            if (x.act == Act::Flee && x.name == m.doing) {
                m.home = r.at->pos; // does not go back to where it was in danger
            }
        }
        m.doing = name;
        m.time = 0;
        m.wait = 0;
    }
    m.flags &= ~VF_MIND_CLOSE;
    if (!rule || rule->act == Act::Rest) {
        r.walk->on = 0;
        r.velocity->turn = 0;
        return;
    }
    world::Cells cells(e.voxels.world, e.voxels.registry, e.voxels.blocks.collision());
    const nav::Walker w = walker_of(*r.body, *r.walk);
    const VfDVec3 at = r.at->pos;
    const f64 far = apart(m.known, at);
    const bool still = r.walk->on == 0 || r.walk->state == VF_WALK_ARRIVED || r.walk->state == VF_WALK_NO_WAY;
    VfDVec3 to = at;
    switch (rule->act) {
    case Act::Flee:
        if ((begins || still || apart(r.walk->goal, m.known) < far) && away(cells, r, m.known, 10, &to)) {
            go_to(r, to, rule->speed, 1);
        }
        break;
    case Act::Chase: {
        const bool ring = rule->surround && r.crowd > 1 && far < 24;
        VfDVec3 place = m.known; // its own side of the target
        if (ring) {
            const f64 d = std::max(static_cast<f64>(rule->keep_hi) * 0.8, 1.0);
            place.x += std::sin(static_cast<f64>(r.angle)) * d;
            place.z += std::cos(static_cast<f64>(r.angle)) * d;
            if (!floor_at(cells, w, &place, 3)) {
                place = m.known;
            }
        }
        const bool in_place = !ring || apart(place, at) < 1 || r.walk->state == VF_WALK_NO_WAY;
        if (far < static_cast<f64>(rule->keep_lo)) { // too close: walks backwards in spirit
            if ((still || apart(r.walk->goal, m.known) < static_cast<f64>(rule->keep_lo)) &&
                away(cells, r, m.known, static_cast<f64>((rule->keep_lo + rule->keep_hi) / 2) - far + 1,
                     &to)) {
                go_to(r, to, rule->speed, 0.5f);
            }
        } else if (far <= static_cast<f64>(rule->keep_hi) && m.since <= 0 && in_place) {
            r.walk->on = 0;
            turn_to(r, m.known, e.dt * static_cast<f32>(CreatureRuntime::kThink));
        } else {
            go_to(r, place, rule->speed, ring ? 0.5f : std::max(0.5f, std::min(rule->keep_hi * 0.8f, 8.0f)));
        }
        if (far <= static_cast<f64>(rule->keep_hi) && (m.flags & VF_MIND_SEES) != 0) {
            m.flags |= VF_MIND_CLOSE;
        }
        break;
    }
    case Act::Search:
        if (begins) {
            go_to(r, m.known, rule->speed, 1);
        } else if (still && m.time >= m.wait) { // looks around there
            to = {m.known.x + static_cast<f64>(roll(&m.dice, -4, 4)), m.known.y,
                  m.known.z + static_cast<f64>(roll(&m.dice, -4, 4))};
            if (floor_at(cells, w, &to, 3)) {
                go_to(r, to, rule->speed, 0.5f);
            }
            m.wait = m.time + roll(&m.dice, 1, 3);
        }
        break;
    case Act::Wander:
        if (begins) {
            r.walk->on = 0;
            m.wait = roll(&m.dice, 0, rule->pause_hi);
        } else if (r.walk->on != 0 && still) {
            r.walk->on = 0;
            r.velocity->turn = 0;
            m.wait = m.time + roll(&m.dice, rule->pause_lo, rule->pause_hi);
        } else if (r.walk->on == 0 && m.time >= m.wait) {
            const f64 a = static_cast<f64>(roll(&m.dice, -kPi, kPi)),
                      d = static_cast<f64>(roll(&m.dice, 1, rule->radius));
            to = {m.home.x + std::sin(a) * d, at.y, m.home.z + std::cos(a) * d};
            if (floor_at(cells, w, &to, 4)) {
                go_to(r, to, rule->speed, 0.5f);
            } else {
                m.wait = m.time + 1;
            }
        }
        break;
    case Act::Rest:
        break;
    }
}

void move_clip(const Row& r) {
    if (!r.anim) {
        return;
    }
    const CreatureKind& k = *r.kind;
    const f32 v = std::hypot(r.velocity->linear.x, r.velocity->linear.z);
    VfStringId clip = v < 0.2f ? k.idle : v < 2.5f || k.run == 0 ? k.walk : k.run;
    for (const CreatureRule& rule : k.rules) {
        if (rule.name == r.mind->doing && rule.clip != 0 && (rule.act == Act::Rest || v >= 0.2f)) {
            clip = rule.clip;
            break;
        }
    }
    if (clip != 0 && clip != r.anim->clip) {
        r.anim->clip = clip;
    }
}

// Around a target by angle, so that nobody crosses the way of another.
void surround(std::vector<Row>& rows) {
    struct Place {
        VfEntity target;
        f32 angle;
        Row* row;
    };
    std::vector<Place> all;
    for (Row& r : rows) {
        const bool wants = std::ranges::any_of(r.kind->rules, [&](const CreatureRule& x) {
            return x.act == Act::Chase && x.surround && x.name == r.mind->doing;
        });
        if (wants && r.mind->target != 0) {
            all.push_back(
                {r.mind->target,
                 static_cast<f32>(std::atan2(r.at->pos.x - r.mind->known.x, r.at->pos.z - r.mind->known.z)),
                 &r});
        }
    }
    std::sort(all.begin(), all.end(), [](const Place& a, const Place& b) {
        return a.target != b.target ? a.target < b.target
               : a.angle != b.angle ? a.angle < b.angle
                                    : a.row->id < b.row->id;
    });
    for (usize i = 0; i < all.size();) {
        usize end = i;
        while (end < all.size() && all[end].target == all[i].target) {
            ++end;
        }
        const u32 n = static_cast<u32>(end - i);
        for (usize j = i; j < end; ++j) {
            all[j].row->crowd = n;
            all[j].row->angle = all[i].angle + 2 * kPi * static_cast<f32>(j - i) / static_cast<f32>(n);
        }
        i = end;
    }
}

bool known_ground(const VfEngine& e, const std::string& name) {
    return std::ranges::any_of(e.voxels.registry.types(), [&](const world::VoxelType& t) {
        return t.name == name || std::ranges::find(t.behavior.tags, name) != t.behavior.tags.end();
    });
}

} // namespace

bool load_creatures(VfEngine& e, std::string* error) {
    std::map<std::string, CreatureKind, std::less<>> kinds;
    for (const std::string& dir : e.args.content) {
        world::ContentPack pack;
        std::vector<world::ContentFile> files;
        if (!world::read_pack_manifest(dir, &pack, error) ||
            !world::read_content_folder(dir + "/creatures/", &files, error)) {
            return false;
        }
        const toml::parse_result manifest = toml::parse(pack.manifest.text, pack.manifest.path);
        const std::string pack_name =
            manifest ? manifest.table()["name"].value_or(std::string()) : std::string();
        for (const world::ContentFile& f : files) {
            const toml::parse_result parsed = toml::parse(f.text, f.path);
            if (!parsed) {
                *error = std::format("{}:{}: {}", f.path, parsed.error().source().begin.line,
                                     parsed.error().description());
                return false;
            }
            for (const auto& [key, node] : parsed.table()) {
                CreatureKind k;
                k.name = std::format("{}:{}", pack_name, key.str());
                k.id = strings::intern(k.name);
                std::string why;
                const toml::table* t = node.as_table();
                if (!world::is_voxel_identifier(key.str()) || !t) {
                    why = "must be a table [name], the name of a-z, 0-9 and _";
                } else if (read_kind(*t, &k, &why)) {
                    if (k.model != 0 && !e.entities.models.find(k.model)) {
                        why = std::format("needs a 'model' that exists, not '{}' (see entity.models)",
                                          strings::get(k.model));
                    } else if (!k.with.empty() && e.game.loaded()) {
                        creature::Components unused;
                        (void)creature::components(e, k, &unused, &why);
                    }
                    for (const std::string& g : k.spawn.ground) {
                        if (why.empty() && !known_ground(e, g)) {
                            why = std::format("appears on '{}', which is no type (pack:name) and no tag", g);
                        }
                    }
                    if (why.empty() && !kinds.emplace(k.name, k).second) {
                        why = "is there twice";
                    }
                }
                if (!why.empty()) {
                    *error = std::format("{}:{}: '{}' {}", f.path, key.source().begin.line, key.str(), why);
                    return false;
                }
            }
        }
    }
    e.creatures.kinds = std::move(kinds);
    e.creatures.by_id.clear();
    for (const auto& [name, k] : e.creatures.kinds) {
        e.creatures.by_id[k.id] = &k;
    }
    return true;
}

VfResult mind_system(VfSystemCtx* ctx, const VfIter*, void*) {
    VfEngine& e = *ctx->engine;
    CreatureRuntime& c = e.creatures;
    std::vector<Row> rows;
    e.world.query_each(c.q_minds, [&](const VfEntity* ids, u32 count, void* const* columns) {
        for (u32 i = 0; i < count; ++i) {
            auto* mind = static_cast<VfMind*>(columns[0]) + i;
            const auto kind = c.by_id.find(mind->kind);
            if (kind != c.by_id.end() && (mind->flags & VF_MIND_OFF) == 0) {
                rows.push_back({ids[i], mind, static_cast<VfWalk*>(columns[1]) + i,
                                static_cast<const VfTransform*>(columns[2]) + i,
                                static_cast<VfVelocity*>(columns[3]) + i,
                                static_cast<const VfBody*>(columns[4]) + i,
                                columns[5] ? static_cast<VfAnim*>(columns[5]) + i : nullptr, kind->second});
            }
        }
    });
    if (rows.empty()) {
        c.seen_until = e.events.generation();
        return VF_OK;
    }
    VF_PROFILE_SCOPE("minds");
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.id < b.id; });

    std::vector<Seen> seen;
    e.world.query_each(c.q_sides, [&](const VfEntity* ids, u32 count, void* const* columns) {
        const auto* side = static_cast<const VfSide*>(columns[0]);
        const auto* at = static_cast<const VfTransform*>(columns[1]);
        const auto* body = static_cast<const VfBody*>(columns[2]);
        const auto* v = static_cast<const VfVelocity*>(columns[3]);
        for (u32 i = 0; i < count; ++i) {
            const bool steps = v && body && (body[i].flags & VF_BODY_GROUND) != 0;
            seen.push_back(
                {ids[i], at[i].pos, side[i].side, body ? body[i].height : 1.0f, side[i].visible,
                 steps ? std::hypot(v[i].linear.x, v[i].linear.z) * kStepNoise * side[i].loud : 0.0f});
        }
    });
    std::sort(seen.begin(), seen.end(), [](const Seen& a, const Seen& b) { return a.id < b.id; });

    // What the game told since the last tick.
    std::vector<Noise> noises;
    const auto row_of = [&](VfEntity id) -> Row* {
        const auto it =
            std::lower_bound(rows.begin(), rows.end(), id, [](const Row& r, VfEntity v) { return r.id < v; });
        return it != rows.end() && it->id == id ? &*it : nullptr;
    };
    u32 n = 0;
    const auto* loud =
        reinterpret_cast<const VfNoise*>(e.events.read(*e.events.get(c.noise), c.seen_until, &n));
    for (u32 i = 0; i < n; ++i) {
        noises.push_back({loud[i].pos, loud[i].who, loud[i].loud});
    }
    for (Row& r : rows) {
        VfMind& m = *r.mind;
        if ((m.flags & kFlagReady) == 0) {
            m.flags |= kFlagReady;
            m.home = r.at->pos;
            const IVec3 cell = cell_of(m.home);
            m.dice = noise::hash3(e.world_seed ^ e.tick, cell.x, cell.y, cell.z);
            m.since = -1;
            m.think = static_cast<u32>(m.dice >> 32) % CreatureRuntime::kThink;
        }
        m.time += e.dt;
        m.since += m.since >= 0 ? e.dt : 0;
        m.scared = std::max(0.0f, m.scared - e.dt);
        r.thinks = m.think == 0;
        m.think = r.thinks ? CreatureRuntime::kThink - 1 : m.think - 1;
    }
    const auto* scares =
        reinterpret_cast<const VfScare*>(e.events.read(*e.events.get(c.scare), c.seen_until, &n));
    for (u32 i = 0; i < n; ++i) {
        Row* r = row_of(scares[i].who);
        if (!r) {
            continue;
        }
        r->mind->scared = std::max(r->mind->scared, scares[i].seconds);
        r->thinks = true;
        if (const Seen* from = find(seen, scares[i].from)) {
            r->fresh = r->mind->target != from->id || r->mind->since > 1 || r->mind->since < 0;
            r->mind->target = from->id;
            r->mind->known = from->pos;
            r->mind->since = 0;
        }
    }
    c.seen_until = e.events.generation();

    // A noise is over in a tick: whoever hears it thinks now.
    if (!noises.empty()) {
        for (Row& r : rows) {
            r.thinks =
                r.thinks || (r.kind->hearing > 0 && std::ranges::any_of(noises, [&](const Noise& x) {
                                 return apart(x.pos, r.at->pos) <= static_cast<f64>(x.loud * r.kind->hearing);
                             }));
        }
    }
    Thinking t{&e, &rows, &seen, &noises};
    // Each one writes only its own components.
    e.jobs.parallel_for(
        static_cast<u32>(rows.size()), 8,
        [](u32 begin, u32 end, void* user) {
            const Thinking& j = *static_cast<Thinking*>(user);
            world::LightProbe probe(j.e->voxels.world, j.e->voxels.light);
            for (u32 i = begin; i < end; ++i) {
                if ((*j.rows)[i].thinks) {
                    sense(j, (*j.rows)[i], probe);
                }
            }
        },
        &t);
    for (Row& r : rows) { // one tells the others, who do not tell on
        if (!r.fresh || r.kind->calls <= 0) {
            continue;
        }
        for (Row& o : rows) {
            if (&o != &r && !o.fresh && o.kind == r.kind && (o.mind->since < 0 || o.mind->since > 1) &&
                apart(o.at->pos, r.at->pos) <= static_cast<f64>(r.kind->calls)) {
                o.mind->target = r.mind->target;
                o.mind->known = r.mind->known;
                o.mind->since = 0;
                o.thinks = true;
            }
        }
    }
    surround(rows);
    e.jobs.parallel_for(
        static_cast<u32>(rows.size()), 8,
        [](u32 begin, u32 end, void* user) {
            const Thinking& j = *static_cast<Thinking*>(user);
            world::LightProbe probe(j.e->voxels.world, j.e->voxels.light);
            for (u32 i = begin; i < end; ++i) {
                Row& r = (*j.rows)[i];
                if (r.thinks) {
                    act(j, r, choose(j, r, probe));
                }
                move_clip(r);
            }
        },
        &t);
    c.thoughts += static_cast<u64>(std::ranges::count_if(rows, [](const Row& r) { return r.thinks; }));
    return VF_OK;
}

} // namespace vf

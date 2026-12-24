#include "app/particles.h"

#include "app/engine.h"
#include "core/log.h"
#include "core/profiler.h"
#include "core/strings.h"
#include "world/cells.h"
#include "world/voxel_content.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <toml++/toml.hpp>

namespace vf {
namespace {

constexpr f32 kPi = 3.14159265f;

f32 roll(u64* dice) { // 0..1, splitmix64
    u64 x = *dice += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return static_cast<f32>((x ^ (x >> 31)) >> 40) / static_cast<f32>(1u << 24);
}
f32 pick(const ParticleDef::Range& r, u64* dice) {
    return r.lo + (r.hi - r.lo) * roll(dice);
}

bool read_color(const toml::node& n, u32* out) {
    const std::string s = n.value_or(std::string());
    if (s.size() != 7 || s[0] != '#' ||
        s.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) {
        return false;
    }
    const u32 rgb = static_cast<u32>(std::stoul(s.substr(1), nullptr, 16));
    *out = rgb >> 16 | (rgb & 0xFF00) | (rgb & 0xFF) << 16; // red first in memory, as the shaders read it
    return true;
}

bool read_def(const toml::table& t, ParticleDef* d, std::string* why) {
    struct Number {
        const char* key;
        f32 min, max;
        f32* one;
        ParticleDef::Range* two;
    };
    const Number numbers[] = {
        {"count", 1, 256, nullptr, &d->count},   {"rate", 0, 500, &d->rate, nullptr},
        {"life", 0.05f, 30, nullptr, &d->life},  {"size", 0.005f, 4, nullptr, &d->size},
        {"grow", 0, 20, &d->grow, nullptr},      {"speed", 0, 50, nullptr, &d->speed},
        {"spread", 0, 180, &d->spread, nullptr}, {"gravity", -50, 50, &d->gravity, nullptr},
        {"drag", 0, 20, &d->drag, nullptr},      {"bounce", 0, 1, &d->bounce, nullptr},
        {"fade", 0, 1, &d->fade, nullptr}};
    for (const auto& [k, n] : t) {
        const std::string_view key = k.str();
        const auto within = [](const toml::node& v, const Number& x, f32* to) {
            const f64 f = v.is_number() ? v.value_or(NAN) : NAN;
            *to = static_cast<f32>(f);
            return f >= static_cast<f64>(x.min) && f <= static_cast<f64>(x.max);
        };
        const auto it =
            std::ranges::find(numbers, key, [](const Number& x) { return std::string_view(x.key); });
        if (it != std::end(numbers)) {
            const toml::array* pair = n.as_array();
            bool ok = false;
            if (it->one) {
                ok = within(n, *it, it->one);
            } else if (pair) {
                ok = pair->size() == 2 && within(*pair->get(0), *it, &it->two->lo) &&
                     within(*pair->get(1), *it, &it->two->hi) && it->two->lo <= it->two->hi;
            } else {
                ok = within(n, *it, &it->two->lo);
                it->two->hi = it->two->lo;
            }
            if (!ok) {
                *why = std::format("needs '{}' as {} {}..{}", key,
                                   it->one ? "a number" : "a number or [from, to],", it->min, it->max);
                return false;
            }
        } else if (key == "glow" || key == "block") {
            if (!n.is_boolean()) {
                *why = std::format("needs '{}' as true or false", key);
                return false;
            }
            (key == "glow" ? d->glow : d->block) = n.value_or(false);
        } else if (key == "area") {
            const toml::array* a = n.as_array();
            const Number metres{"area", 0, 32, nullptr, nullptr};
            bool ok = a && a->size() == 3;
            for (usize i = 0; ok && i < 3; ++i) {
                ok = within(*a->get(i), metres, &d->area[i]);
            }
            if (!ok) {
                *why = "needs 'area' as [x, y, z], each 0..32 metres to both sides";
                return false;
            }
        } else if (key == "colors") {
            const toml::array* a = n.as_array();
            bool ok = a && !a->empty() && a->size() <= 16;
            d->colors.clear();
            for (usize i = 0; ok && i < a->size(); ++i) {
                ok = read_color(*a->get(i), &d->colors.emplace_back());
            }
            if (!ok) {
                *why = "needs 'colors' as 1..16 of \"#rrggbb\"";
                return false;
            }
        } else if (key == "color_end") {
            u32 c = 0;
            if (!read_color(n, &c)) {
                *why = "needs 'color_end' as \"#rrggbb\"";
                return false;
            }
            d->color_end = c;
        } else {
            *why =
                std::format("has an unknown key '{}' (known: count, rate, life, size, grow, speed, spread, "
                            "area, gravity, drag, bounce, colors, color_end, fade, glow, block)",
                            key);
            return false;
        }
    }
    return true;
}

const VfTransform* place_of(const VfEngine& e, VfEntity id) {
    return id != 0 && e.world.alive(id)
               ? static_cast<const VfTransform*>(e.world.get(id, *e.world.component(e.entities.transform)))
               : nullptr;
}

const ParticleDef* find_def(const VfEngine& e, VfStringId id) {
    const auto it = e.particles.defs.find(strings::get(id));
    return it == e.particles.defs.end() ? nullptr : &it->second;
}

bool in_sight(const VfEngine& e, const VfDVec3& at) {
    if (!e.window || !e.view.world) {
        return true; // pictures and scenarios may look from anywhere later
    }
    const VfTransform* t = place_of(e, e.view.follow);
    const render::Vec3 eye = e.view.camera.eye();
    const VfDVec3 from =
        t ? t->pos : VfDVec3{static_cast<f64>(eye.x), static_cast<f64>(eye.y), static_cast<f64>(eye.z)};
    return std::hypot(at.x - from.x, at.y - from.y, at.z - from.z) < ParticleRuntime::kSeen;
}

// One particle; false: there are too many.
bool emit(VfEngine& e, const ParticleDef& d, const VfDVec3& at, VfVec3 dir, u32 state) {
    ParticleRuntime& r = e.particles;
    if (r.live.size() >= ParticleRuntime::kMost) {
        ++r.dropped;
        return false;
    }
    u64* dice = &r.dice;
    Particle p;
    const auto off = [&](f32 half) { return static_cast<f64>(half * (roll(dice) * 2 - 1)); };
    p.pos.x = at.x + off(d.area[0]);
    p.pos.y = at.y + off(d.area[1]);
    p.pos.z = at.z + off(d.area[2]);
    p.before = p.pos;
    // Evenly over the cap of a sphere around the direction.
    const f32 length = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
    dir = length > 1e-4f ? VfVec3{dir.x / length, dir.y / length, dir.z / length} : VfVec3{0, 1, 0};
    const f32 c = 1 - roll(dice) * (1 - std::cos(d.spread * kPi / 180)),
              s = std::sqrt(std::max(0.0f, 1 - c * c));
    const f32 turn = roll(dice) * 2 * kPi, a = std::cos(turn) * s, b = std::sin(turn) * s;
    const render::Vec3 n{dir.x, dir.y, dir.z};
    const render::Vec3 u =
        normalize(cross(n, std::abs(n.y) < 0.9f ? render::Vec3{0, 1, 0} : render::Vec3{1, 0, 0}));
    const render::Vec3 v = cross(n, u), way = n * c + u * a + v * b;
    const f32 speed = pick(d.speed, dice);
    p.velocity = {way.x * speed, way.y * speed, way.z * speed};
    p.life = pick(d.life, dice);
    p.size = pick(d.size, dice);
    p.grow = d.grow;
    p.gravity = d.gravity;
    p.drag = d.drag;
    p.bounce = d.bounce;
    p.fade = d.fade;
    p.glow = d.glow;
    p.color = d.colors[std::min(static_cast<usize>(roll(dice) * static_cast<f32>(d.colors.size())),
                                d.colors.size() - 1)];
    p.color_end = d.color_end < 0 ? p.color : static_cast<u32>(d.color_end);
    p.state = d.block ? state : 0;
    p.piece = static_cast<u32>(roll(dice) * 65536);
    r.live.push_back(p);
    return true;
}

bool blocked(world::Cells& cells, const VfDVec3& p) {
    const IVec3 c{static_cast<i32>(std::floor(p.x)), static_cast<i32>(std::floor(p.y)),
                  static_cast<i32>(std::floor(p.z))};
    u32 s = 0;
    if (!cells.state(c, &s) || s == world::kAir) {
        return false;
    }
    const f32 x = static_cast<f32>(p.x - c.x), y = static_cast<f32>(p.y - c.y),
              z = static_cast<f32>(p.z - c.z);
    return std::ranges::any_of(cells.shapes().solid(s), [&](const world::ShapeBox& b) {
        return x >= b.lo[0] && x <= b.hi[0] && y >= b.lo[1] && y <= b.hi[1] && z >= b.lo[2] && z <= b.hi[2];
    });
}

void move(Particle& p, world::Cells& cells, f32 dt) {
    p.before = p.pos;
    p.age += dt;
    const f32 keep = std::exp(-p.drag * dt);
    p.velocity = {p.velocity.x * keep, (p.velocity.y - p.gravity * dt) * keep, p.velocity.z * keep};
    if (p.bounce < 0) {
        p.pos.x += static_cast<f64>(p.velocity.x * dt);
        p.pos.y += static_cast<f64>(p.velocity.y * dt);
        p.pos.z += static_cast<f64>(p.velocity.z * dt);
        return;
    }
    if (blocked(cells, p.pos)) { // it began in a block, or one was put there
        p.velocity = {0, 0, 0};
        return;
    }
    // Along one axis after the other, never farther than a cell at once.
    const auto along = [&](f64 VfDVec3::* to, f32 VfVec3::* speed) {
        const VfDVec3 was = p.pos;
        p.pos.*to += static_cast<f64>(std::clamp(p.velocity.*speed * dt, -0.95f, 0.95f));
        if (blocked(cells, p.pos)) {
            p.pos = was;
            const f32 hit = p.velocity.*speed;
            p.velocity = {p.velocity.x * 0.7f, p.velocity.y * 0.7f, p.velocity.z * 0.7f}; // it rubs along
            p.velocity.*speed = std::abs(hit) < 0.5f ? 0.0f : -hit * p.bounce;
        }
    };
    along(&VfDVec3::y, &VfVec3::y);
    along(&VfDVec3::x, &VfVec3::x);
    along(&VfDVec3::z, &VfVec3::z);
}

void run_emitters(VfEngine& e) {
    ParticleRuntime& r = e.particles;
    std::map<VfEntity, f32> owed;
    struct Source {
        VfEntity id;
        VfParticles what;
        VfDVec3 at;
    };
    std::vector<Source> sources;
    e.world.query_each(e.entities.q_particles, [&](const VfEntity* ids, u32 count, void* const* columns) {
        for (u32 i = 0; i < count; ++i) {
            sources.push_back({ids[i], static_cast<const VfParticles*>(columns[0])[i],
                               static_cast<const VfTransform*>(columns[1])[i].pos});
        }
    });
    std::ranges::sort(sources, {}, &Source::id);
    for (const Source& s : sources) {
        const ParticleDef* d = s.what.particles != 0 ? find_def(e, s.what.particles) : nullptr;
        const VfDVec3 at{s.at.x + static_cast<f64>(s.what.offset.x),
                         s.at.y + static_cast<f64>(s.what.offset.y),
                         s.at.z + static_cast<f64>(s.what.offset.z)};
        if (!d) {
            if (s.what.particles != 0 && r.warned.insert(s.what.particles).second) {
                VF_WARN("render", "core:particles: no particles '{}' (see particles.list)",
                        strings::get(s.what.particles));
            }
            continue;
        }
        if (!(s.what.amount > 0) || !in_sight(e, at)) {
            continue;
        }
        const auto was = r.owed.find(s.id);
        f32 n = (was != r.owed.end() ? was->second : roll(&r.dice)) +
                d->rate * std::min(s.what.amount, 10.0f) * e.dt;
        for (; n >= 1; n -= 1) {
            (void)emit(e, *d, at, {0, 1, 0}, s.what.state);
        }
        owed.emplace(s.id, n);
    }
    r.owed = std::move(owed);
}

} // namespace

bool load_particles(VfEngine& e, std::string* error) {
    std::map<std::string, ParticleDef, std::less<>> defs;
    for (const std::string& dir : e.args.content) {
        world::ContentPack pack;
        std::vector<world::ContentFile> files;
        if (!world::read_pack_manifest(dir, &pack, error) ||
            !world::read_content_folder(dir + "/particles/", &files, error)) {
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
                ParticleDef d;
                d.name = std::format("{}:{}", pack_name, key.str());
                std::string why;
                const toml::table* t = node.as_table();
                if (!world::is_voxel_identifier(key.str()) || !t) {
                    why = "must be a table [name], the name of a-z, 0-9 and _";
                } else if (read_def(*t, &d, &why) && !defs.emplace(d.name, d).second) {
                    why = "is there twice";
                }
                if (!why.empty()) {
                    *error = std::format("{}:{}: '{}' {}", f.path, key.source().begin.line, key.str(), why);
                    return false;
                }
            }
        }
    }
    e.particles.defs = std::move(defs);
    e.particles.warned.clear();
    return true;
}

void forget_particles(VfEngine& e) {
    e.particles.live.clear();
    e.particles.owed.clear();
    e.particles.seen_until = e.events.generation();
}

bool throw_burst(VfEngine& e, const VfBurst& b, std::string* error) {
    ParticleRuntime& r = e.particles;
    const ParticleDef* d = find_def(e, b.particles);
    if (!d) {
        *error = std::format("no particles '{}' (see particles.list)", strings::get(b.particles));
        return false;
    }
    VfDVec3 at = b.pos;
    if (b.at != 0) {
        const VfTransform* t = place_of(e, b.at);
        if (!t) {
            *error = std::format("entity {} is not there or has no core:transform", b.at);
            return false;
        }
        at = {at.x + t->pos.x, at.y + t->pos.y, at.z + t->pos.z};
    }
    if (!std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z)) {
        *error = "the place is not a number";
        return false;
    }
    ThrownBurst log{++r.bursts, e.tick, d->name, {at.x, at.y, at.z}, b.at, 0, b.state};
    if (in_sight(e, at)) {
        const f32 amount = b.amount > 0 ? std::min(b.amount, 10.0f) : 0.0f;
        const u32 n = static_cast<u32>(pick(d->count, &r.dice) * amount + 0.5f);
        const u32 state = b.state < e.voxels.registry.state_count() ? b.state : 0;
        while (log.count < n && emit(e, *d, at, b.dir, state)) {
            ++log.count;
        }
    }
    r.log.push_back(std::move(log));
    if (r.log.size() > ParticleRuntime::kLog) {
        r.log.pop_front();
    }
    return true;
}

void run_particles(VfEngine& e) {
    ParticleRuntime& r = e.particles;
    if (e.entities.transform == 0) {
        return;
    }
    VF_PROFILE_SCOPE("particles");
    if (!r.live.empty()) {
        world::Cells cells(e.voxels.world, e.voxels.registry, e.voxels.blocks.collision());
        for (Particle& p : r.live) {
            move(p, cells, e.dt);
        }
        std::erase_if(r.live, [](const Particle& p) { return p.age >= p.life; });
    }
    if (const EventChannel* c = e.events.get(e.entities.burst)) {
        u32 n = 0;
        const auto* bursts = reinterpret_cast<const VfBurst*>(e.events.read(*c, r.seen_until, &n));
        for (u32 i = 0; i < n; ++i) {
            std::string error;
            if (bursts[i].particles != 0 && !throw_burst(e, bursts[i], &error) &&
                !find_def(e, bursts[i].particles) && r.warned.insert(bursts[i].particles).second) {
                VF_WARN("render", "core:burst: {}", error);
            }
        }
        r.seen_until = e.events.generation();
    }
    run_emitters(e);
}

void show_particles(const VfEngine& e, render::ParticleScene* out) {
    out->sprites.reserve(e.particles.live.size());
    const f64 part = static_cast<f64>(e.view.tick_part);
    const render::Vec3 eye = e.view.camera.eye();
    out->origin = {static_cast<i32>(std::floor(eye.x)), static_cast<i32>(std::floor(eye.y)),
                   static_cast<i32>(std::floor(eye.z))};
    for (const Particle& p : e.particles.live) {
        const f32 age = std::clamp((p.age - e.dt * (1 - e.view.tick_part)) / p.life, 0.0f, 1.0f);
        const auto between = [&](f64 a, f64 b, i32 o) { return static_cast<f32>(a + (b - a) * part - o); };
        render::ParticleSprite s{};
        s.pos[0] = between(p.before.x, p.pos.x, out->origin.x);
        s.pos[1] = between(p.before.y, p.pos.y, out->origin.y);
        s.pos[2] = between(p.before.z, p.pos.z, out->origin.z);
        s.size = p.size * (1 + (p.grow - 1) * age);
        for (u32 i = 0; i < 24; i += 8) {
            const f32 a = static_cast<f32>(p.color >> i & 255), b = static_cast<f32>(p.color_end >> i & 255);
            s.color |= static_cast<u32>(a + (b - a) * age) << i;
        }
        const f32 there = p.fade > 0 ? std::min(1.0f, (1 - age) / p.fade) : 1.0f;
        s.color |= static_cast<u32>(there * 255) << 24;
        s.state = p.state;
        s.piece = p.piece;
        s.glow = p.glow;
        out->sprites.push_back(s);
    }
}

} // namespace vf

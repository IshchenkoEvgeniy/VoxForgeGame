// Particles: particles.* (docs/architecture/05, "Частицы"; ADR-080).
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"
#include "core/strings.h"

#include <cmath>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

using params::check_keys;

bool triple(yyjson_val* p, const char* key, f64 (&to)[3], std::string* error) {
    yyjson_val* v = params::get(p, key);
    if (!v) {
        return true;
    }
    bool ok = yyjson_is_arr(v) && yyjson_arr_size(v) == 3;
    for (usize i = 0; ok && i < 3; ++i) {
        yyjson_val* n = yyjson_arr_get(v, i);
        ok = yyjson_is_num(n) && std::abs(yyjson_get_num(n)) < 1e9;
        to[i] = ok ? yyjson_get_num(n) : 0;
    }
    if (!ok) {
        *error = std::format("'{}' must be [x, y, z]", key);
    }
    return ok;
}

void write_burst(const VfEngine& e, JsonWriter& out, const ThrownBurst& b) {
    out.begin_object();
    out.key("number");
    out.u64(b.number);
    out.key("tick");
    out.u64(b.tick);
    out.key("particles");
    out.string(b.particles);
    out.key("pos");
    out.begin_array();
    for (const f64 x : b.pos) {
        out.f64(std::round(x * 1e3) / 1e3);
    }
    out.end_array();
    if (b.at != 0) {
        out.key("at");
        out.u64(b.at);
    }
    if (b.state != 0) {
        out.key("state");
        out.string(e.voxels.registry.state_name(b.state));
    }
    out.key("count");
    out.u64(b.count);
    out.end_object();
}

VfResult particles_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    out.begin_object();
    out.key("particles");
    out.begin_array();
    for (const auto& [name, d] : e.particles.defs) {
        const auto number = [&](const char* key, f32 v) {
            out.key(key);
            out.f64(std::round(static_cast<f64>(v) * 1e4) / 1e4);
        };
        const auto range = [&](const char* key, const ParticleDef::Range& r) {
            out.key(key);
            out.begin_array();
            out.f64(std::round(static_cast<f64>(r.lo) * 1e4) / 1e4);
            out.f64(std::round(static_cast<f64>(r.hi) * 1e4) / 1e4);
            out.end_array();
        };
        out.begin_object();
        out.key("name");
        out.string(name);
        range("count", d.count);
        number("rate", d.rate);
        range("life", d.life);
        range("size", d.size);
        range("speed", d.speed);
        number("spread", d.spread);
        number("gravity", d.gravity);
        out.key("collides");
        out.boolean(d.bounce >= 0);
        out.key("glow");
        out.boolean(d.glow);
        out.key("block");
        out.boolean(d.block);
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult particles_burst(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view name, state;
    f64 pos[3] = {}, dir[3] = {0, 1, 0};
    VfBurst b{};
    b.amount = 1;
    if (!check_keys(p, {"particles", "pos", "at", "dir", "amount", "state"}, error) ||
        !params::get_str(p, "particles", &name, error, true) ||
        !params::get_str(p, "state", &state, error, false) ||
        !params::get_u64(p, "at", 0, 0, ~u64{0}, &b.at, error) || !triple(p, "pos", pos, error) ||
        !triple(p, "dir", dir, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (yyjson_val* v = params::get(p, "amount")) {
        const f64 x = yyjson_is_num(v) ? yyjson_get_num(v) : NAN;
        if (!(x >= 0 && x <= 10)) {
            *error = "'amount' must be a number 0..10";
            return VF_ERR_INVALID_ARG;
        }
        b.amount = static_cast<f32>(x);
    }
    if (!e.particles.defs.contains(name)) { // unknown names are not kept
        *error = std::format("no particles '{}' (see particles.list)", name);
        return VF_ERR_NOT_FOUND;
    }
    if (!state.empty()) {
        world::VoxelState s = 0;
        if (!e.voxels.registry.find_state(state, &s, error)) {
            return VF_ERR_NOT_FOUND;
        }
        b.state = s;
    }
    b.pos = {pos[0], pos[1], pos[2]};
    b.dir = {static_cast<f32>(dir[0]), static_cast<f32>(dir[1]), static_cast<f32>(dir[2])};
    b.particles = strings::intern(name);
    if (!throw_burst(e, b, error)) {
        return VF_ERR_INVALID_ARG;
    }
    write_burst(e, out, e.particles.log.back());
    return VF_OK;
}

VfResult particles_status(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    u64 since = 0, limit = 0;
    std::string_view name;
    if (!check_keys(p, {"particles", "since", "limit"}, error) ||
        !params::get_str(p, "particles", &name, error, false) ||
        !params::get_u64(p, "since", 0, 0, ~u64{0}, &since, error) ||
        !params::get_u64(p, "limit", 20, 1, ParticleRuntime::kLog, &limit, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const ParticleRuntime& r = e.particles;
    std::vector<const ThrownBurst*> found;
    for (const ThrownBurst& b : r.log) {
        if (b.number > since && (name.empty() || b.particles == name)) {
            found.push_back(&b);
        }
    }
    out.begin_object();
    out.key("alive");
    out.u64(r.live.size());
    out.key("most");
    out.u64(ParticleRuntime::kMost);
    out.key("sources");
    out.u64(r.owed.size());
    out.key("dropped");
    out.u64(r.dropped);
    out.key("thrown");
    out.u64(r.bursts);
    out.key("count");
    out.u64(found.size());
    out.key("bursts");
    out.begin_array();
    for (usize i = found.size() - std::min<usize>(found.size(), limit); i < found.size(); ++i) {
        write_burst(e, out, *found[i]);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

} // namespace

void register_particle_commands(VfEngine& e) {
    const NativeCommandDesc list[] = {
        {"particles.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Particles of the content packs (<pack>/particles/*.toml): how many at once, how long they live, "
         "how "
         "they fly.",
         R"({"type":"object","properties":{},"additionalProperties":false})", particles_list},
        {"particles.burst", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Throws particles once, as the event core:burst does: at pos, or from the entity 'at' (pos counts "
         "from "
         "it), towards dir. state: the block whose pieces fly (particles with 'block'). They move with the "
         "ticks.",
         R"({"type":"object","properties":{"particles":{"type":"string"},"pos":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"at":{"type":"integer","minimum":0},"dir":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"amount":{"type":"number","minimum":0,"maximum":10,"default":1},"state":{"type":"string"}},"required":["particles"],"additionalProperties":false})",
         particles_burst},
        {"particles.status", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "How many particles are alive, how many entities throw them (core:particles), how many did not fit, "
         "and "
         "the last bursts, the newest last (512 are kept; works headless, too). since: only after this "
         "number; "
         "count counts all found.",
         R"({"type":"object","properties":{"particles":{"type":"string"},"since":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1,"maximum":512,"default":20}},"additionalProperties":false})",
         particles_status},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf

#include "model/file.h"

#include "core/bytes.h"
#include "core/compress.h"
#include "model/evaluate.h"
#include "platform/platform.h"
#include "voxel/brick_io.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <set>
#include <toml++/toml.hpp>

namespace vf::model {
namespace {

constexpr u32 kBinMagic = 0x424D4656; // "VFMB"
constexpr usize kMaxTomlBytes = 64u << 20;
constexpr usize kMaxBinBytes = usize{1} << 31;  // compressed file
constexpr usize kMaxBodyBytes = usize{4} << 30; // decompressed voxels

constexpr f32 kDefaultRoughness = 0.8f;

// TOML basic string with escapes.
std::string quote(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\r':
            out += "\\r";
            break;
        default:
            if (static_cast<u8>(c) < 0x20) {
                out += std::format("\\u{:04x}", static_cast<u8>(c));
            } else {
                out += c;
            }
        }
    }
    return out + "\"";
}

// Shortest decimal that reads back as the same f32, always with a dot (a TOML float).
std::string float_str(f32 v) {
    std::string s = std::format("{}", v);
    if (s.find_first_of(".eE") == std::string::npos) {
        s += ".0";
    }
    return s;
}

struct Reader {
    std::string_view path;
    std::string* error;

    bool fail(const toml::node* n, const std::string& msg) {
        if (n) {
            *error = std::format("{}:{}: {}", path, n->source().begin.line, msg);
        } else {
            *error = std::format("{}: {}", path, msg);
        }
        return false;
    }

    bool keys(const toml::table& t, std::initializer_list<std::string_view> allowed, std::string_view where) {
        for (auto&& [k, v] : t) {
            if (std::find(allowed.begin(), allowed.end(), k.str()) == allowed.end()) {
                std::string list;
                for (const std::string_view a : allowed) {
                    list += list.empty() ? std::string(a) : ", " + std::string(a);
                }
                return fail(&v, std::format("unknown key '{}' in {} (allowed: {})", k.str(), where, list));
            }
        }
        return true;
    }

    bool str(const toml::table& t, std::string_view key, std::string* out, bool required) {
        const toml::node* n = t.get(key);
        if (!n) {
            return required ? fail(&t, std::format("missing '{}'", key)) : true;
        }
        if (!n->is_string()) {
            return fail(n, std::format("'{}' must be a string", key));
        }
        *out = std::string(n->as_string()->get());
        return true;
    }

    bool integer(const toml::table& t, std::string_view key, i64 lo, i64 hi, i64* out, bool required) {
        const toml::node* n = t.get(key);
        if (!n) {
            return required ? fail(&t, std::format("missing '{}'", key)) : true;
        }
        if (!n->is_integer() || n->as_integer()->get() < lo || n->as_integer()->get() > hi) {
            return fail(n, std::format("'{}' must be an integer in {}..{}", key, lo, hi));
        }
        *out = n->as_integer()->get();
        return true;
    }

    bool number(const toml::table& t, std::string_view key, f64 lo, f64 hi, f32* out) {
        const toml::node* n = t.get(key);
        if (!n) {
            return true;
        }
        const std::optional<f64> v = n->value<f64>(); // integers are accepted too
        if (!v || *v < lo || *v > hi) {
            return fail(n, std::format("'{}' must be a number in {}..{}", key, lo, hi));
        }
        *out = static_cast<f32>(*v);
        return true;
    }

    bool boolean(const toml::table& t, std::string_view key, bool* out) {
        const toml::node* n = t.get(key);
        if (!n) {
            return true;
        }
        if (!n->is_boolean()) {
            return fail(n, std::format("'{}' must be true or false", key));
        }
        *out = n->as_boolean()->get();
        return true;
    }

    bool vec3(const toml::table& t, std::string_view key, IVec3* out) {
        const toml::node* n = t.get(key);
        if (!n) {
            return true;
        }
        const toml::array* a = n->as_array();
        i32 v[3] = {};
        if (!a || a->size() != 3) {
            return fail(n, std::format("'{}' must be [x, y, z]", key));
        }
        for (usize i = 0; i < 3; ++i) {
            const toml::node* e = a->get(i);
            if (!e->is_integer() || e->as_integer()->get() < -kModelCoordLimit ||
                e->as_integer()->get() >= kModelCoordLimit) {
                return fail(
                    n, std::format("'{}' must be [x, y, z] with integers in ±{}", key, kModelCoordLimit));
            }
            v[i] = static_cast<i32>(e->as_integer()->get());
        }
        *out = {v[0], v[1], v[2]};
        return true;
    }
};

// [[parts.modifiers]] of one part (format version 2).
bool parse_modifiers(const toml::table& t, Reader& r, Part* p) {
    i64 next = 1;
    if (!r.integer(t, "next_modifier_id", 1, 0xFFFF'FFFFll, &next, false)) {
        return false;
    }
    p->next_modifier_id = static_cast<u32>(next);
    const toml::node* node = t.get("modifiers");
    if (!node) {
        return true;
    }
    const toml::array* list = node->as_array();
    if (!list || list->size() > kMaxModifiers) {
        return r.fail(
            node, std::format("'modifiers' must be at most {} [[parts.modifiers]] tables", kMaxModifiers));
    }
    std::set<i64> ids;
    for (const toml::node& en : *list) {
        const toml::table* mt = en.as_table();
        if (!mt) {
            return r.fail(&en, "each modifier must be a [[parts.modifiers]] table");
        }
        std::string type_name;
        i64 id = 0;
        ModifierType type;
        if (!r.keys(*mt, {"id", "type", "enabled", "params"}, "a modifier") ||
            !r.integer(*mt, "id", 1, next - 1, &id, true) || !r.str(*mt, "type", &type_name, true)) {
            return false; // an id at or above next_modifier_id is reported by the range check
        }
        if (!ids.insert(id).second) {
            return r.fail(mt, std::format("modifier id {} is used twice in part '{}'", id, p->name));
        }
        if (!parse_modifier_type(type_name, &type)) {
            return r.fail(mt->get("type"), std::format("unknown modifier type '{}'", type_name));
        }
        Modifier m = make_modifier(type);
        m.id = static_cast<u32>(id);
        if (!r.boolean(*mt, "enabled", &m.enabled)) {
            return false;
        }
        const std::span<const ParamDesc> descs = modifier_info(type).params;
        const toml::node* pn = mt->get("params");
        const toml::table* params = pn ? pn->as_table() : nullptr;
        if (pn && !params) {
            return r.fail(pn, "'params' must be a table");
        }
        if (params) {
            for (auto&& [k, v] : *params) {
                usize i = 0;
                while (i < descs.size() && k.str() != descs[i].name) {
                    ++i;
                }
                if (i == descs.size()) {
                    return r.fail(&v, std::format("modifier '{}' has no parameter '{}'", type_name, k.str()));
                }
                const ParamDesc& d = descs[i];
                ParamValue value;
                std::string why = std::format("'{}' has a wrong type", d.name);
                bool ok = true;
                if (d.kind == ParamKind::Choice) {
                    const i32 c = v.is_string() ? choice_index(d, v.as_string()->get()) : -1;
                    ok = c >= 0;
                    value.v[0] = c;
                } else if (d.components() == 1) {
                    ok = v.is_number();
                    value.v[0] = v.value<f64>().value_or(0.0);
                } else {
                    const toml::array* a = v.as_array();
                    ok = a && a->size() == 3;
                    for (usize c = 0; ok && c < 3; ++c) {
                        ok = a->get(c)->is_number();
                        value.v[c] = a->get(c)->value<f64>().value_or(0.0);
                    }
                }
                if (!ok || !check_param(d, value, &why)) {
                    return r.fail(&v, why);
                }
                m.values[i] = value;
            }
        }
        p->modifiers.push_back(m);
    }
    return true;
}

bool float3(const toml::table& t, std::string_view key, Reader& r, Vec3* out, bool required = false) {
    const toml::node* n = t.get(key);
    if (!n) {
        return required ? r.fail(&t, std::format("missing '{}'", key)) : true;
    }
    const toml::array* a = n->as_array();
    if (!a || a->size() != 3) {
        return r.fail(n, std::format("'{}' must be [x, y, z]", key));
    }
    for (usize i = 0; i < 3; ++i) {
        const std::optional<f64> v = a->get(i)->value<f64>();
        if (!v || !(std::abs(*v) <= 1e7)) {
            return r.fail(n, std::format("'{}' must be [x, y, z] with numbers in ±1e7", key));
        }
        (*out)[i] = static_cast<f32>(*v);
    }
    return true;
}

// Each table of an array of tables, or of inline tables.
template <class F> bool each_table(const toml::table& t, std::string_view key, usize max, Reader& r, F&& fn) {
    const toml::node* n = t.get(key);
    if (!n) {
        return true;
    }
    const toml::array* a = n->as_array();
    if (!a || a->size() > max) {
        return r.fail(n, std::format("'{}' must be an array of at most {} tables", key, max));
    }
    for (const toml::node& en : *a) {
        const toml::table* x = en.as_table();
        if (!x) {
            return r.fail(&en, std::format("'{}' must contain tables", key));
        }
        if (!fn(*x)) {
            return false;
        }
    }
    return true;
}

bool unique_name(const toml::table& t, std::set<std::string>& names, const std::string& name,
                 const char* what, Reader& r) {
    if (name.empty() || !names.insert(name).second) {
        return r.fail(&t, std::format("{} name '{}' is empty or used twice", what, name));
    }
    return true;
}

bool parse_clip(const toml::table& t, Reader& r, const Model& m, Clip* c) {
    i64 id = 0, length = 0;
    std::string loop = "loop";
    if (!r.keys(t, {"id", "name", "fps", "length", "loop", "tracks", "visibility", "events"}, "a clip") ||
        !r.integer(t, "id", 1, i64{m.rig.next_clip_id} - 1, &id, true) || !r.str(t, "name", &c->name, true) ||
        !r.number(t, "fps", 1, 240, &c->fps) || !r.integer(t, "length", 1, kMaxFrame, &length, true) ||
        !r.str(t, "loop", &loop, false)) {
        return false;
    }
    c->id = static_cast<u32>(id);
    c->length = static_cast<i32>(length);
    if (!parse_loop(loop, &c->loop)) {
        return r.fail(t.get("loop"), "'loop' must be once, loop or pingpong");
    }
    usize keys = 0;
    const bool tracks = each_table(t, "tracks", kMaxBones * 3, r, [&](const toml::table& tt) {
        i64 bone = 0;
        std::string channel;
        Channel ch = Channel::Location;
        if (!r.keys(tt, {"bone", "channel", "keys"}, "a track") ||
            !r.integer(tt, "bone", 1, 0xFFFF'FFFFll, &bone, true) || !r.str(tt, "channel", &channel, true)) {
            return false;
        }
        if (!m.rig.find_bone(static_cast<u32>(bone)) || !parse_channel(channel, &ch) ||
            c->find_track(static_cast<u32>(bone), ch)) {
            return r.fail(&tt, std::format("track of bone {}, channel '{}': no such bone or channel, or the "
                                           "track is listed twice",
                                           bone, channel));
        }
        return each_table(tt, "keys", kMaxKeys, r, [&](const toml::table& kt) {
            i64 frame = 0;
            std::string interp = "smooth";
            Key k;
            if (!r.keys(kt, {"frame", "value", "interp", "in", "out"}, "a key") ||
                !r.integer(kt, "frame", 0, kMaxFrame, &frame, true) ||
                !float3(kt, "value", r, &k.value, true) || !r.str(kt, "interp", &interp, false) ||
                !float3(kt, "in", r, &k.in) || !float3(kt, "out", r, &k.out)) {
                return false;
            }
            k.frame = static_cast<i32>(frame);
            if (!parse_interp(interp, &k.interp)) {
                return r.fail(&kt, "'interp' must be constant, linear, smooth or bezier");
            }
            if (ch == Channel::Scale) {
                for (const f32 v : k.value) {
                    if (v < kMinPoseScale || v > kMaxPoseScale) {
                        return r.fail(
                            &kt, std::format("a scale must lie in {}..{}", kMinPoseScale, kMaxPoseScale));
                    }
                }
            }
            if (++keys > kMaxKeys) {
                return r.fail(&kt, std::format("a clip has at most {} keys", kMaxKeys));
            }
            c->set_key(static_cast<u32>(bone), ch, k);
            return true;
        });
    });
    return tracks &&
           each_table(t, "visibility", kMaxKeys, r,
                      [&](const toml::table& vt) {
                          i64 part = 0;
                          if (!r.keys(vt, {"part", "keys"}, "a visibility track") ||
                              !r.integer(vt, "part", 1, 0xFFFF'FFFFll, &part, true)) {
                              return false;
                          }
                          if (!m.find_part(static_cast<u32>(part))) {
                              return r.fail(&vt,
                                            std::format("visibility of part {}, which does not exist", part));
                          }
                          return each_table(vt, "keys", kMaxKeys, r, [&](const toml::table& kt) {
                              i64 frame = 0;
                              VisibleKey k;
                              if (!r.keys(kt, {"frame", "visible"}, "a visibility key") ||
                                  !r.integer(kt, "frame", 0, kMaxFrame, &frame, true) ||
                                  !r.boolean(kt, "visible", &k.visible)) {
                                  return false;
                              }
                              k.frame = static_cast<i32>(frame);
                              c->set_visible(static_cast<u32>(part), k);
                              return true;
                          });
                      }) &&
           each_table(t, "events", kMaxKeys, r, [&](const toml::table& et) {
               i64 frame = 0;
               ClipEvent ev;
               if (!r.keys(et, {"frame", "name"}, "an event") ||
                   !r.integer(et, "frame", 0, kMaxFrame, &frame, true) ||
                   !r.str(et, "name", &ev.name, true)) {
                   return false;
               }
               ev.frame = static_cast<i32>(frame);
               c->events.push_back(std::move(ev));
               return true;
           });
}

// Format version 3: bones, clips and references. Parts are already read.
bool parse_rig(const toml::table& root, Reader& r, Model* m) {
    i64 next_bone = 1, next_clip = 1, next_ref = 1;
    if (!r.integer(root, "next_bone_id", 1, 0xFFFF'FFFFll, &next_bone, false) ||
        !r.integer(root, "next_clip_id", 1, 0xFFFF'FFFFll, &next_clip, false) ||
        !r.integer(root, "next_reference_id", 1, 0xFFFF'FFFFll, &next_ref, false)) {
        return false;
    }
    m->rig.next_bone_id = static_cast<u32>(next_bone);
    m->rig.next_clip_id = static_cast<u32>(next_clip);
    m->next_reference_id = static_cast<u32>(next_ref);
    std::set<std::string> bone_names, clip_names, ref_names;
    if (!each_table(root, "bones", kMaxBones, r, [&](const toml::table& t) {
            Bone b;
            i64 id = 0, parent = 0;
            if (!r.keys(t, {"id", "name", "parent", "head", "tail"}, "a bone") ||
                !r.integer(t, "id", 1, next_bone - 1, &id, true) || !r.str(t, "name", &b.name, true) ||
                !r.integer(t, "parent", 0, 0xFFFF'FFFFll, &parent, false) ||
                !float3(t, "head", r, &b.head, true) || !float3(t, "tail", r, &b.tail, true) ||
                !unique_name(t, bone_names, b.name, "bone", r)) {
                return false;
            }
            b.id = static_cast<u32>(id);
            b.parent = static_cast<u32>(parent);
            if (m->rig.find_bone(b.id)) {
                return r.fail(&t, std::format("bone id {} is used twice", id));
            }
            m->rig.bones.push_back(std::move(b));
            return true;
        })) {
        return false;
    }
    for (const Bone& b : m->rig.bones) {
        u32 cur = b.parent;
        for (usize guard = 0; cur != 0; ++guard) {
            const Bone* p = m->rig.find_bone(cur);
            if (!p || cur == b.id || guard > m->rig.bones.size()) {
                return r.fail(nullptr,
                              std::format("bone '{}' has a parent that does not exist, or is its own "
                                          "ancestor",
                                          b.name));
            }
            cur = p->parent;
        }
    }
    for (const Part& p : m->parts) {
        if (p.bone != 0 && !m->rig.find_bone(p.bone)) {
            return r.fail(nullptr,
                          std::format("part '{}' follows bone {}, which does not exist", p.name, p.bone));
        }
    }
    return each_table(root, "clips", kMaxClips, r,
                      [&](const toml::table& t) {
                          Clip c;
                          if (!parse_clip(t, r, *m, &c) || !unique_name(t, clip_names, c.name, "clip", r)) {
                              return false;
                          }
                          if (m->rig.find_clip(c.id)) {
                              return r.fail(&t, std::format("clip id {} is used twice", c.id));
                          }
                          m->rig.clips.push_back(std::move(c));
                          return true;
                      }) &&
           each_table(root, "references", 256, r, [&](const toml::table& t) {
               Reference ref;
               i64 id = 0;
               std::string axis = "z";
               if (!r.keys(t, {"id", "name", "path", "axis", "center", "width", "opacity", "flip", "visible"},
                           "a reference") ||
                   !r.integer(t, "id", 1, next_ref - 1, &id, true) || !r.str(t, "name", &ref.name, true) ||
                   !r.str(t, "path", &ref.path, true) || !r.str(t, "axis", &axis, false) ||
                   !float3(t, "center", r, &ref.center) || !r.number(t, "width", 0.01, 1e6, &ref.width) ||
                   !r.number(t, "opacity", 0, 1, &ref.opacity) || !r.boolean(t, "flip", &ref.flip) ||
                   !r.boolean(t, "visible", &ref.visible) ||
                   !unique_name(t, ref_names, ref.name, "reference", r)) {
                   return false;
               }
               if (axis != "x" && axis != "y" && axis != "z") {
                   return r.fail(t.get("axis"), "'axis' must be x, y or z");
               }
               ref.axis = static_cast<u8>(axis[0] - 'x');
               ref.id = static_cast<u32>(id);
               for (const Reference& o : m->references) {
                   if (o.id == ref.id) {
                       return r.fail(&t, std::format("reference id {} is used twice", id));
                   }
               }
               m->references.push_back(std::move(ref));
               return true;
           });
}

std::string vec_str(const Vec3& v) {
    return std::format("[{}, {}, {}]", float_str(v[0]), float_str(v[1]), float_str(v[2]));
}

std::string rig_to_toml(const Model& m) {
    std::string s;
    for (const Bone& b : m.rig.bones) {
        s += std::format("\n[[bones]]\nid = {}\nname = {}\nparent = {}\nhead = {}\ntail = {}\n", b.id,
                         quote(b.name), b.parent, vec_str(b.head), vec_str(b.tail));
    }
    for (const Clip& c : m.rig.clips) {
        s += std::format("\n[[clips]]\nid = {}\nname = {}\nfps = {}\nlength = {}\nloop = \"{}\"\n", c.id,
                         quote(c.name), float_str(c.fps), c.length, loop_name(c.loop));
        if (!c.events.empty()) {
            s += "events = [\n";
            for (const ClipEvent& ev : c.events) {
                s += std::format("  {{ frame = {}, name = {} }},\n", ev.frame, quote(ev.name));
            }
            s += "]\n";
        }
        for (const Track& t : c.tracks) {
            s += std::format("\n[[clips.tracks]]\nbone = {}\nchannel = \"{}\"\nkeys = [\n", t.bone,
                             channel_name(t.channel));
            for (const Key& k : t.keys) {
                s += std::format("  {{ frame = {}, value = {}", k.frame, vec_str(k.value));
                if (k.interp != Interp::Smooth) {
                    s += std::format(", interp = \"{}\"", interp_name(k.interp));
                }
                if (k.in != Vec3{} || k.out != Vec3{}) {
                    s += std::format(", in = {}, out = {}", vec_str(k.in), vec_str(k.out));
                }
                s += " },\n";
            }
            s += "]\n";
        }
        for (const VisibleTrack& t : c.visible) {
            s += std::format("\n[[clips.visibility]]\npart = {}\nkeys = [", t.part);
            for (usize i = 0; i < t.keys.size(); ++i) {
                s += std::format("{}{{ frame = {}, visible = {} }}", i == 0 ? "" : ", ", t.keys[i].frame,
                                 t.keys[i].visible);
            }
            s += "]\n";
        }
    }
    for (const Reference& r : m.references) {
        s += std::format("\n[[references]]\nid = {}\nname = {}\npath = {}\naxis = \"{}\"\ncenter = {}\n"
                         "width = {}\nopacity = {}\nflip = {}\nvisible = {}\n",
                         r.id, quote(r.name), quote(r.path), static_cast<char>('x' + r.axis),
                         vec_str(r.center), float_str(r.width), float_str(r.opacity), r.flip, r.visible);
    }
    return s;
}

bool parse_meta(const toml::table& root, Reader& r, Model* m, u32* active_part, std::string* bin_name) {
    if (!r.keys(root,
                {"format", "version", "name", "voxel_size", "next_part_id", "active_part", "voxels_file",
                 "palette", "parts", "next_bone_id", "next_clip_id", "next_reference_id", "bones", "clips",
                 "references"},
                "the model file")) {
        return false;
    }
    std::string format;
    i64 version = 0;
    if (!r.str(root, "format", &format, true) || !r.integer(root, "version", 1, 1'000'000, &version, true)) {
        return false;
    }
    if (format != "vfmodel") {
        return r.fail(root.get("format"), "'format' must be \"vfmodel\"");
    }
    if (version > kModelFormatVersion) {
        return r.fail(root.get("version"),
                      std::format("format version {} is newer than this engine supports ({}): "
                                  "update the engine",
                                  version, kModelFormatVersion));
    }
    i64 next_id = 1, active = 0;
    if (!r.str(root, "name", &m->name, true) || !r.number(root, "voxel_size", 1e-4, 1e4, &m->voxel_size) ||
        !r.integer(root, "next_part_id", 1, 0xFFFF'FFFFll, &next_id, true) ||
        !r.integer(root, "active_part", 0, 0xFFFF'FFFFll, &active, false) ||
        !r.str(root, "voxels_file", bin_name, true)) {
        return false;
    }
    m->next_part_id = static_cast<u32>(next_id);

    m->palette.assign(1, PaletteEntry{0, 0, 0, 0, Material::Diffuse, kDefaultRoughness, 0.0f, "empty"});
    if (const toml::node* pn = root.get("palette")) {
        const toml::array* arr = pn->as_array();
        if (!arr) {
            return r.fail(
                pn,
                "'palette' must be an array of { index, color, name?, material?, roughness?, emission? }");
        }
        if (arr->size() >= kMaxPalette) {
            return r.fail(pn, std::format("the palette has more than {} entries", kMaxPalette - 1));
        }
        std::set<std::string> names;
        for (const toml::node& en : *arr) {
            const toml::table* t = en.as_table();
            if (!t) {
                return r.fail(&en, "a palette entry must be a table { index = .., color = \"#rrggbb\" }");
            }
            if (!r.keys(*t, {"index", "color", "name", "material", "roughness", "emission"},
                        "a palette entry")) {
                return false;
            }
            i64 index = 0;
            std::string color, mat;
            PaletteEntry e;
            e.roughness = kDefaultRoughness;
            if (!r.integer(*t, "index", 1, kMaxPalette - 1, &index, true) ||
                !r.str(*t, "color", &color, true) || !r.str(*t, "name", &e.name, false) ||
                !r.str(*t, "material", &mat, false) || !r.number(*t, "roughness", 0.0, 1.0, &e.roughness) ||
                !r.number(*t, "emission", 0.0, 100.0, &e.emission)) {
                return false;
            }
            if (static_cast<usize>(index) != m->palette.size()) {
                return r.fail(t,
                              std::format("palette indices must go 1, 2, 3... in order: expected {}, got {}",
                                          m->palette.size(), index));
            }
            if (!parse_hex_color(color, &e.r, &e.g, &e.b, &e.a)) {
                return r.fail(t,
                              std::format("'{}' is not a colour: use \"#rrggbb\" or \"#rrggbbaa\"", color));
            }
            if (!mat.empty() && !parse_material(mat, &e.material)) {
                return r.fail(t, "'material' must be diffuse, metal, emissive or glass");
            }
            if (!e.name.empty()) {
                if (e.name == "empty" || e.name[0] == '#' || !names.insert(e.name).second) {
                    return r.fail(t, std::format("palette name '{}' is reserved or used twice", e.name));
                }
            }
            m->palette.push_back(std::move(e));
        }
    }

    const toml::node* parts_node = root.get("parts");
    const toml::array* parts = parts_node ? parts_node->as_array() : nullptr;
    if (!parts || parts->empty()) {
        return r.fail(parts_node ? parts_node : &root, "the model needs at least one [[parts]] table");
    }
    std::set<u32> ids;
    std::set<std::string> part_names;
    for (const toml::node& pn : *parts) {
        const toml::table* t = pn.as_table();
        if (!t) {
            return r.fail(&pn, "each part must be a [[parts]] table");
        }
        if (!r.keys(*t,
                    {"id", "name", "parent", "offset", "visible", "locked", "voxels", "next_modifier_id",
                     "modifiers", "bone", "pivot", "option"},
                    "a part")) {
            return false;
        }
        Part p;
        i64 id = 0, parent = 0, voxels = 0, bone = 0;
        if (!r.integer(*t, "id", 1, static_cast<i64>(m->next_part_id) - 1, &id, true) ||
            !r.str(*t, "name", &p.name, true) || !r.integer(*t, "parent", 0, 0xFFFF'FFFFll, &parent, false) ||
            !r.vec3(*t, "offset", &p.offset) || !r.boolean(*t, "visible", &p.visible) ||
            !r.boolean(*t, "locked", &p.locked) || !r.str(*t, "option", &p.option, false) ||
            !r.integer(*t, "voxels", 0, i64{1} << 62, &voxels, false) ||
            !r.integer(*t, "bone", 0, 0xFFFF'FFFFll, &bone, false) || !float3(*t, "pivot", r, &p.pivot)) {
            return false; // an id at or above next_part_id is reported by the range check
        }
        p.id = static_cast<u32>(id);
        p.parent = static_cast<u32>(parent);
        p.bone = static_cast<u32>(bone);
        p.has_pivot = t->get("pivot") != nullptr;
        if (!ids.insert(p.id).second) {
            return r.fail(t, std::format("part id {} is used twice", p.id));
        }
        if (p.name.empty() || p.name == "*" || !part_names.insert(p.name).second) {
            return r.fail(t, std::format("part name '{}' is empty, \"*\" or used twice", p.name));
        }
        if (!parse_modifiers(*t, r, &p)) {
            return false;
        }
        m->parts.push_back(std::move(p));
    }
    for (const Part& p : m->parts) {
        for (const Modifier& mod : p.modifiers) {
            const u32 o = modifier_operand(mod);
            if (o != 0 && (!m->find_part(o) || !operand_allowed(*m, p.id, o))) {
                return r.fail(nullptr,
                              std::format("modifier {} of part '{}' refers to part {}, which does not "
                                          "exist or depends on '{}'",
                                          mod.id, p.name, o, p.name));
            }
            for (usize i = 0; i < modifier_info(mod.type).params.size(); ++i) {
                if (modifier_info(mod.type).params[i].kind == ParamKind::Color &&
                    mod.num(i) >= static_cast<f64>(m->palette.size())) {
                    return r.fail(nullptr,
                                  std::format("modifier {} of part '{}' uses colour {}, which is not "
                                              "in the palette",
                                              mod.id, p.name, mod.integer(i)));
                }
            }
        }
    }
    for (const Part& p : m->parts) {
        // Parents must exist and the tree must have no cycles.
        u32 cur = p.parent;
        for (usize guard = 0; cur != 0; ++guard) {
            const Part* pp = m->find_part(cur);
            if (!pp) {
                return r.fail(nullptr,
                              std::format("part '{}' has parent {}, which does not exist", p.name, cur));
            }
            if (cur == p.id || guard > m->parts.size()) {
                return r.fail(nullptr, std::format("part '{}' is its own ancestor (cycle)", p.name));
            }
            cur = pp->parent;
        }
    }
    if (!parse_rig(root, r, m)) {
        return false;
    }
    *active_part = m->find_part(static_cast<u32>(active)) ? static_cast<u32>(active) : m->parts.front().id;
    return true;
}

} // namespace

bool is_model_path(std::string_view path) {
    return path.size() > kModelExt.size() && path.ends_with(kModelExt);
}

std::string bin_path_for(std::string_view toml_path) {
    return std::string(toml_path.substr(0, toml_path.size() - kModelExt.size())) + std::string(kModelBinExt);
}

std::string next_version_path(std::string_view path, PathExistsFn exists) {
    if (!is_model_path(path)) {
        return {};
    }
    const std::string_view stem = path.substr(0, path.size() - kModelExt.size());
    // Split "robot_007" into "robot", 7, width 3; "robot" has no version yet.
    usize digits = 0;
    while (digits < stem.size() && digits < 9 && stem[stem.size() - 1 - digits] >= '0' &&
           stem[stem.size() - 1 - digits] <= '9') {
        ++digits;
    }
    std::string_view base = stem;
    u32 number = 0;
    usize width = 3;
    if (digits >= 3 && digits < stem.size() && stem[stem.size() - 1 - digits] == '_') {
        base = stem.substr(0, stem.size() - digits - 1);
        for (const char ch : stem.substr(stem.size() - digits)) {
            number = number * 10 + static_cast<u32>(ch - '0');
        }
        width = digits;
    }
    for (u32 n = number + 1; n < number + 100000; ++n) {
        std::string candidate = std::format("{}_{:0{}}{}", base, n, width, kModelExt);
        if (!exists(candidate) && !exists(bin_path_for(candidate))) {
            return candidate;
        }
    }
    return {};
}

std::string model_to_toml(const Model& m, u32 active_part, std::string_view bin_file_name) {
    std::string s;
    s += "# VoxForge voxel model (docs/architecture/11-voxel-editor.md). The voxels are in voxels_file.\n";
    s += "format = \"vfmodel\"\n";
    s += std::format("version = {}\n", kModelFormatVersion);
    s += "name = " + quote(m.name) + "\n";
    s += "voxel_size = " + float_str(m.voxel_size) + "\n";
    s += std::format("next_part_id = {}\n", m.next_part_id);
    s += std::format("active_part = {}\n", active_part);
    if (m.rig.next_bone_id != 1) {
        s += std::format("next_bone_id = {}\n", m.rig.next_bone_id);
    }
    if (m.rig.next_clip_id != 1) {
        s += std::format("next_clip_id = {}\n", m.rig.next_clip_id);
    }
    if (m.next_reference_id != 1) {
        s += std::format("next_reference_id = {}\n", m.next_reference_id);
    }
    s += "voxels_file = " + quote(bin_file_name) + "\n";
    s +=
        "\n# index 0 is the empty voxel. Defaults: material = \"diffuse\", roughness = 0.8, emission = 0.0\n";
    s += "palette = [\n";
    for (u32 i = 1; i < m.palette.size(); ++i) {
        const PaletteEntry& e = m.palette[i];
        s += std::format("  {{ index = {}, color = {}", i, quote(format_hex_color(e)));
        if (!e.name.empty()) {
            s += ", name = " + quote(e.name);
        }
        if (e.material != Material::Diffuse) {
            s += std::format(", material = \"{}\"", material_name(e.material));
        }
        if (e.roughness != kDefaultRoughness) {
            s += ", roughness = " + float_str(e.roughness);
        }
        if (e.emission != 0.0f) {
            s += ", emission = " + float_str(e.emission);
        }
        s += " },\n";
    }
    s += "]\n";
    for (const Part& p : m.parts) {
        s += "\n[[parts]]\n";
        s += std::format("id = {}\n", p.id);
        s += "name = " + quote(p.name) + "\n";
        s += std::format("parent = {}\n", p.parent);
        s += std::format("offset = [{}, {}, {}]\n", p.offset.x, p.offset.y, p.offset.z);
        s += std::format("visible = {}\n", p.visible);
        s += std::format("locked = {}\n", p.locked);
        s += std::format("voxels = {} # informative\n", p.volume.count());
        if (p.bone != 0) {
            s += std::format("bone = {}\n", p.bone);
        }
        if (p.has_pivot) {
            s += "pivot = " + vec_str(p.pivot) + "\n";
        }
        if (!p.option.empty()) {
            s += "option = " + quote(p.option) + "\n";
        }
        if (p.next_modifier_id != 1) {
            s += std::format("next_modifier_id = {}\n", p.next_modifier_id);
        }
        for (const Modifier& mod : p.modifiers) {
            const ModifierInfo& info = modifier_info(mod.type);
            s += "\n[[parts.modifiers]]\n";
            s += std::format("id = {}\ntype = \"{}\"\nenabled = {}\n", mod.id, info.name, mod.enabled);
            s += "params = { ";
            for (usize i = 0; i < info.params.size(); ++i) {
                const ParamDesc& d = info.params[i];
                const auto number = [&](usize c) {
                    std::string text = std::format("{}", mod.num(i, c) == 0.0 ? 0.0 : mod.num(i, c));
                    if (!d.integral() && text.find_first_of(".e") == std::string::npos) {
                        text += ".0";
                    }
                    return d.integral() ? std::format("{}", static_cast<i64>(mod.num(i, c))) : text;
                };
                s += i == 0 ? "" : ", ";
                s += std::string(d.name) + " = ";
                if (d.kind == ParamKind::Choice) {
                    s += quote(choice_name(d, mod.integer(i)));
                } else if (d.components() == 1) {
                    s += number(0);
                } else {
                    s += "[" + number(0) + ", " + number(1) + ", " + number(2) + "]";
                }
            }
            s += " }\n";
        }
    }
    return s + rig_to_toml(m);
}

std::string model_to_bin(const Model& m) {
    ByteWriter body;
    body.put<u32>(static_cast<u32>(m.parts.size()));
    for (const Part& p : m.parts) {
        const std::vector<IVec3> bricks = p.volume.sorted_bricks();
        body.put<u32>(p.id);
        body.put<u32>(static_cast<u32>(bricks.size()));
        for (const IVec3 b : bricks) {
            body.put<i32>(b.x);
            body.put<i32>(b.y);
            body.put<i32>(b.z);
            voxel::write_brick(*p.volume.find_brick(b), body);
        }
    }
    ByteWriter out;
    out.put<u32>(kBinMagic);
    out.put<u32>(kModelFormatVersion);
    const std::string compressed = compress::zstd_compress(body.buffer(), compress::kLevelDefault);
    out.bytes(compressed.data(), compressed.size());
    return out.take();
}

bool model_from_files(std::string_view toml_text, std::string_view toml_path, std::string_view bin_data,
                      Model* out, u32* active_part, std::string* error) {
    toml::parse_result parsed = toml::parse(toml_text, toml_path);
    if (!parsed) {
        const toml::parse_error& e = parsed.error();
        *error =
            std::format("{}:{}: TOML syntax error: {}", toml_path, e.source().begin.line, e.description());
        return false;
    }
    Model m;
    Reader r{toml_path, error};
    std::string bin_name;
    if (!parse_meta(parsed.table(), r, &m, active_part, &bin_name)) {
        return false;
    }

    ByteReader head(bin_data);
    const u32 magic = head.get<u32>(), version = head.get<u32>();
    if (!head.ok() || magic != kBinMagic) {
        *error = std::format("{}: the voxels file is not a .vfmodel.bin", bin_name);
        return false;
    }
    if (version > kModelFormatVersion) {
        *error =
            std::format("{}: voxels format version {} is newer than this engine supports", bin_name, version);
        return false;
    }
    std::string body;
    std::string zerr;
    if (!compress::zstd_decompress(bin_data.substr(8), kMaxBodyBytes, &body, &zerr)) {
        *error = std::format("{}: {}", bin_name, zerr);
        return false;
    }
    ByteReader rd(body);
    const u32 count = rd.get<u32>();
    std::vector<u16> scratch(voxel::kBrickVolume);
    std::set<u32> seen;
    for (u32 i = 0; i < count && rd.ok(); ++i) {
        const u32 id = rd.get<u32>();
        const u32 bricks = rd.get<u32>();
        Part* part = m.find_part(id);
        if (!rd.ok() || !part || !seen.insert(id).second) {
            *error = std::format("{}: voxels of part {} that the model file does not list (or listed twice)",
                                 bin_name, id);
            return false;
        }
        for (u32 k = 0; k < bricks; ++k) {
            const IVec3 bc{rd.get<i32>(), rd.get<i32>(), rd.get<i32>()};
            voxel::Brick b;
            std::string berr;
            if (!rd.ok() || !voxel::read_brick(rd, &b, scratch.data(), &berr)) {
                *error = std::format("{}: part {}: {}", bin_name, id, berr.empty() ? "truncated" : berr);
                return false;
            }
            const IVec3 lo{bc.x * voxel::kBrickSize, bc.y * voxel::kBrickSize, bc.z * voxel::kBrickSize};
            if (lo.x < -kModelCoordLimit || lo.x >= kModelCoordLimit || lo.y < -kModelCoordLimit ||
                lo.y >= kModelCoordLimit || lo.z < -kModelCoordLimit || lo.z >= kModelCoordLimit ||
                part->volume.find_brick(bc)) {
                *error = std::format("{}: part {}: brick [{}, {}, {}] is out of range or repeated", bin_name,
                                     id, bc.x, bc.y, bc.z);
                return false;
            }
            part->volume.put_brick(bc, std::move(b));
        }
    }
    if (!rd.ok() || rd.remaining() != 0) {
        *error = std::format("{}: truncated or trailing data", bin_name);
        return false;
    }
    *out = std::move(m);
    return true;
}

bool save_model(Model& m, u32 active_part, std::string_view path, usize* toml_bytes, usize* bin_bytes,
                std::string* error) {
    if (!is_model_path(path)) {
        *error = std::format("'{}': a model file name must end with {}", path, kModelExt);
        return false;
    }
    for (Part& p : m.parts) {
        p.volume.compact(); // canonical storage: equal models, byte-identical files
    }
    const std::string bin_path = bin_path_for(path);
    const usize slash = bin_path.find_last_of("\\/");
    const std::string bin_name = slash == std::string::npos ? bin_path : bin_path.substr(slash + 1);
    const std::string bin = model_to_bin(m);
    const std::string text = model_to_toml(m, active_part, bin_name);
    // Voxels first: the text file is what names a model, so a crash in between leaves the old
    // text with either the old or the new voxels of a complete write.
    if (!platform::file_write_atomic(bin_path, bin, error) ||
        !platform::file_write_atomic(path, text, error)) {
        return false;
    }
    *toml_bytes = text.size();
    *bin_bytes = bin.size();
    return true;
}

bool load_model(std::string_view path, Model* out, u32* active_part, std::string* error) {
    if (!is_model_path(path)) {
        *error = std::format("'{}': a model file name must end with {}", path, kModelExt);
        return false;
    }
    std::string text, bin;
    if (!platform::file_read_all(path, &text, kMaxTomlBytes, error)) {
        return false;
    }
    // The voxels file is looked up next to the text file under the name it gives.
    toml::parse_result parsed = toml::parse(text, path);
    std::string bin_name;
    if (parsed) {
        if (const toml::node* n = parsed.table().get("voxels_file"); n && n->is_string()) {
            bin_name = std::string(n->as_string()->get());
        }
    }
    if (bin_name.empty() || bin_name.find_first_of("\\/") != std::string::npos ||
        bin_name.find("..") != std::string::npos) {
        bin_name = bin_path_for(path);
        const usize slash = bin_name.find_last_of("\\/");
        bin_name = slash == std::string::npos ? bin_name : bin_name.substr(slash + 1);
    }
    const std::string parent = platform::path_parent(path);
    const std::string bin_path = parent.empty() ? bin_name : parent + "/" + bin_name;
    if (!platform::file_read_all(bin_path, &bin, kMaxBinBytes, error)) {
        return false;
    }
    return model_from_files(text, path, bin, out, active_part, error);
}

} // namespace vf::model

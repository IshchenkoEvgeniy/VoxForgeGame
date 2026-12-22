// Skeleton, poses, animation clips and reference pictures of a model: model.bone.*, model.pose.*,
// model.clip.*, model.key.*, model.reference.* (phase 3 E4; ADR-049). Changes are undo steps.
#include "command/model_common.h"
#include "model/image.h"
#include "platform/platform.h"

#include <algorithm>
#include <cmath>

namespace vf {
namespace {

using namespace modelcmd;
using model::Bone;
using model::BonePose;
using model::Channel;
using model::Clip;
using model::Key;
using model::Reference;
using model::Rig;
using model::Vec3;

constexpr f32 kMaxCoord = static_cast<f32>(model::kModelCoordLimit);

void write_vec(JsonWriter& out, const Vec3& v) {
    out.begin_array();
    for (const f32 x : v) {
        out.f64(static_cast<f64>(x));
    }
    out.end_array();
}

bool vec_from(yyjson_val* v, const char* key, f32 lo, f32 hi, Vec3* out, std::string* error) {
    bool ok = yyjson_is_arr(v) && yyjson_arr_size(v) == 3;
    for (usize i = 0; ok && i < 3; ++i) {
        yyjson_val* x = yyjson_arr_get(v, i);
        ok = yyjson_is_num(x) && yyjson_get_num(x) >= static_cast<f64>(lo) &&
             yyjson_get_num(x) <= static_cast<f64>(hi);
        (*out)[i] = ok ? static_cast<f32>(yyjson_get_num(x)) : 0.0f;
    }
    if (!ok) {
        *error = std::format("'{}' must be [x, y, z] with numbers in {}..{}", key, lo, hi);
    }
    return ok;
}
bool get_vec(yyjson_val* p, const char* key, f32 lo, f32 hi, Vec3* out, std::string* error,
             bool required = false) {
    yyjson_val* v = params::get(p, key);
    if (!v) {
        if (required) {
            *error = std::format("missing required parameter '{}' ([x, y, z])", key);
        }
        return !required;
    }
    return vec_from(v, key, lo, hi, out, error);
}

bool check_channel(Channel c, const Vec3& v, std::string* error) {
    for (const f32 x : v) {
        if (c == Channel::Scale ? x < model::kMinPoseScale || x > model::kMaxPoseScale
                                : std::abs(x) > kMaxCoord) {
            *error =
                c == Channel::Scale
                    ? std::format("a scale must lie in {}..{}", model::kMinPoseScale, model::kMaxPoseScale)
                    : std::format("a {} must lie in ±{}", model::channel_name(c), kMaxCoord);
            return false;
        }
    }
    return true;
}

// Id or name -> object of the rig.
template <class T, class ById, class ByName>
T* named(yyjson_val* v, const char* what, ById&& by_id, ByName&& by_name, std::string* error) {
    const T* r = nullptr;
    if (yyjson_is_uint(v)) {
        r = by_id(static_cast<u32>(yyjson_get_uint(v)));
    } else if (yyjson_is_str(v)) {
        r = by_name(std::string_view(yyjson_get_str(v), yyjson_get_len(v)));
    }
    if (!r) {
        *error = std::format("no {} {} (see model.{}.list)", what,
                             yyjson_is_str(v)    ? std::format("'{}'", yyjson_get_str(v))
                             : yyjson_is_uint(v) ? std::to_string(yyjson_get_uint(v))
                                                 : "given: 'id' or \"name\"",
                             what);
    }
    return const_cast<T*>(r);
}
Bone* bone_from(Document& d, yyjson_val* v, std::string* error) {
    const Rig& r = d.model.rig;
    return named<Bone>(
        v, "bone", [&](u32 id) { return r.find_bone(id); },
        [&](std::string_view n) { return r.find_bone(n); }, error);
}
// `clip`, or the one shown in the viewport.
Clip* clip_from(Document& d, yyjson_val* p, std::string* error) {
    const Rig& r = d.model.rig;
    yyjson_val* v = params::get(p, "clip");
    if (!v) {
        Clip* c = d.model.rig.find_clip(d.clip);
        if (!c) {
            *error = "give 'clip' (id or name): no clip is shown (see model.clip.list, view.timeline)";
        }
        return c;
    }
    return named<Clip>(
        v, "clip", [&](u32 id) { return r.find_clip(id); },
        [&](std::string_view n) { return r.find_clip(n); }, error);
}

template <class T>
bool check_name(const std::vector<T>& list, std::string_view name, u32 self, const char* what,
                std::string* error) {
    if (name.empty() || name.size() > 200) {
        *error = std::format("a {} needs a name of 1..200 bytes", what);
        return false;
    }
    for (const T& x : list) {
        if (x.id != self && x.name == name) {
            *error = std::format("a {} named '{}' already exists (id {})", what, name, x.id);
            return false;
        }
    }
    return true;
}

// The shown pose follows the keys of the shown clip.
void refresh_pose(Document& d, const Clip& c) {
    if (d.clip == c.id) {
        model::apply_clip(c, d.frame, &d.pose);
    }
}

// ---- bones ----

void write_bone(JsonWriter& out, const Document& d, const Bone& b) {
    out.begin_object();
    out.key("id");
    out.u64(b.id);
    out.key("name");
    out.string(b.name);
    out.key("parent");
    out.u64(b.parent);
    out.key("head");
    write_vec(out, b.head);
    out.key("tail");
    write_vec(out, b.tail);
    out.key("parts"); // that name this bone; their child parts without a bone follow too
    out.begin_array();
    for (const Part& p : d.model.parts) {
        if (p.bone == b.id) {
            out.string(p.name);
        }
    }
    out.end_array();
    out.end_object();
}

VfResult bone_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    out.begin_object();
    out.key("bones");
    out.begin_array();
    for (const Bone& b : d->model.rig.bones) {
        write_bone(out, *d, b);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

// name, parent, head, tail, parts: shared by add and set.
VfResult bone_params(Document& d, yyjson_val* p, Bone* b, std::vector<u32>* parts, std::string* error) {
    std::string_view name = b->name;
    if (!params::get_str(p, "name", &name, error, false) ||
        !check_name(d.model.rig.bones, name, b->id, "bone", error))
        return VF_ERR_INVALID_ARG;
    b->name = std::string(name);
    if (yyjson_val* v = params::get(p, "parent")) {
        if (yyjson_is_uint(v) && yyjson_get_uint(v) == 0) {
            b->parent = 0;
        } else {
            const Bone* parent = bone_from(d, v, error);
            if (!parent)
                return VF_ERR_NOT_FOUND;
            if (b->id != 0 && d.model.rig.below(parent->id, b->id)) {
                *error = std::format("bone '{}' cannot be under '{}': that would make a cycle", b->name,
                                     parent->name);
                return VF_ERR_INVALID_ARG;
            }
            b->parent = parent->id;
        }
    }
    const Vec3 old = b->head;
    if (!get_vec(p, "head", -kMaxCoord, kMaxCoord, &b->head, error, b->id == 0))
        return VF_ERR_INVALID_ARG;
    for (usize i = 0; i < 3; ++i) {
        b->tail[i] += b->head[i] - old[i]; // the bone moves whole unless `tail` says otherwise
    }
    if (!get_vec(p, "tail", -kMaxCoord, kMaxCoord, &b->tail, error))
        return VF_ERR_INVALID_ARG;
    if (yyjson_val* list = params::get(p, "parts")) {
        if (!yyjson_is_arr(list)) {
            *error = "'parts' must be an array of part ids or names";
            return VF_ERR_INVALID_ARG;
        }
        usize i, n;
        yyjson_val* v;
        yyjson_arr_foreach(list, i, n, v) {
            const Part* part = part_from(d, v, error);
            if (!part)
                return VF_ERR_NOT_FOUND;
            parts->push_back(part->id);
        }
    }
    return VF_OK;
}

void bind_parts(Document& d, u32 bone, const std::vector<u32>& parts, bool replace) {
    for (Part& p : d.model.parts) {
        if (std::find(parts.begin(), parts.end(), p.id) != parts.end()) {
            p.bone = bone;
        } else if (replace && p.bone == bone) {
            p.bone = 0;
        }
    }
}

VfResult bone_add(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "name", "parent", "head", "tail", "parts"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Rig& rig = d->model.rig;
    if (rig.bones.size() >= model::kMaxBones) {
        *error = std::format("a model has at most {} bones", model::kMaxBones);
        return VF_ERR_INVALID_ARG;
    }
    Bone b;
    std::vector<u32> parts;
    if (const VfResult r = bone_params(*d, p, &b, &parts, error); r != VF_OK)
        return r;
    b.id = rig.next_bone_id++;
    rig.bones.push_back(b);
    bind_parts(*d, b.id, parts, false);
    write_bone(out, *d, b);
    return VF_OK;
}

VfResult bone_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "bone", "name", "parent", "head", "tail", "parts"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    Bone* bone = d ? bone_from(*d, params::get(p, "bone"), error) : nullptr;
    if (!bone)
        return VF_ERR_NOT_FOUND;
    Bone b = *bone;
    std::vector<u32> parts;
    if (const VfResult r = bone_params(*d, p, &b, &parts, error); r != VF_OK)
        return r;
    *bone = b;
    if (params::get(p, "parts")) {
        bind_parts(*d, b.id, parts, true);
    }
    write_bone(out, *d, b);
    return VF_OK;
}

VfResult bone_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "bone"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    const Bone* bone = d ? bone_from(*d, params::get(p, "bone"), error) : nullptr;
    if (!bone)
        return VF_ERR_NOT_FOUND;
    const u32 id = bone->id, parent = bone->parent;
    for (Part& part : d->model.parts) {
        if (part.bone == id) {
            part.bone = parent;
        }
    }
    d->model.rig.remove_bone(id);
    d->pose.set(BonePose{id});
    out.begin_object();
    out.key("removed");
    out.u64(id);
    out.end_object();
    return VF_OK;
}

// ---- pose ----

void write_pose(JsonWriter& out, const Document& d) {
    out.begin_object();
    out.key("clip");
    out.u64(d.clip);
    out.key("frame");
    out.f64(static_cast<f64>(d.frame));
    out.key("bones"); // out of rest
    out.begin_array();
    for (const BonePose& b : d.pose.bones) {
        const Bone* bone = d.model.rig.find_bone(b.bone);
        out.begin_object();
        out.key("bone");
        out.string(bone ? bone->name : "");
        for (const Channel c : {Channel::Location, Channel::Rotation, Channel::Scale}) {
            out.key(model::channel_name(c));
            write_vec(out, b.channel(c));
        }
        out.end_object();
    }
    out.end_array();
    std::vector<model::Affine> m;
    model::bone_matrices(d.model.rig, d.pose, &m);
    out.key("heads"); // where the joints are now, model coordinates
    out.begin_object();
    for (usize i = 0; i < m.size(); ++i) {
        const Bone& b = d.model.rig.bones[i];
        out.key(b.name);
        write_vec(out, m[i].point(b.head));
    }
    out.end_object();
    out.end_object();
}

VfResult pose_get(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    write_pose(out, *d);
    return VF_OK;
}

VfResult pose_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "bones"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    yyjson_val* list = params::get(p, "bones");
    if (!list || !yyjson_is_arr(list) || yyjson_arr_size(list) == 0) {
        *error = "'bones' must be an array of {\"bone\": .., \"rotation\": [x, y, z], ..}";
        return VF_ERR_INVALID_ARG;
    }
    model::Pose pose = d->pose;
    usize i, n;
    yyjson_val* v;
    yyjson_arr_foreach(list, i, n, v) {
        if (!yyjson_is_obj(v) || !check_keys(v, {"bone", "location", "rotation", "scale"}, error)) {
            *error = std::format("bones[{}]: {}", i, error->empty() ? "must be an object" : *error);
            return VF_ERR_INVALID_ARG;
        }
        const Bone* b = bone_from(*d, params::get(v, "bone"), error);
        if (!b)
            return VF_ERR_NOT_FOUND;
        BonePose bp = pose.get(b->id);
        for (const Channel c : {Channel::Location, Channel::Rotation, Channel::Scale}) {
            if (!get_vec(v, model::channel_name(c), -kMaxCoord, kMaxCoord, &bp.channel(c), error) ||
                !check_channel(c, bp.channel(c), error))
                return VF_ERR_INVALID_ARG;
        }
        pose.set(bp);
    }
    d->pose = std::move(pose);
    e.view.pose = true;
    write_pose(out, *d);
    return VF_OK;
}

VfResult pose_reset(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "bones"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    if (yyjson_val* list = params::get(p, "bones")) {
        model::Pose pose = d->pose;
        usize i, n;
        yyjson_val* v;
        if (!yyjson_is_arr(list)) {
            *error = "'bones' must be an array of bone ids or names";
            return VF_ERR_INVALID_ARG;
        }
        yyjson_arr_foreach(list, i, n, v) {
            const Bone* b = bone_from(*d, v, error);
            if (!b)
                return VF_ERR_NOT_FOUND;
            pose.set(BonePose{b->id});
        }
        d->pose = std::move(pose);
    } else {
        d->pose = {};
    }
    write_pose(out, *d);
    return VF_OK;
}

// 'bones': ids or names; absent: empty, meaning all.
bool get_bones(Document& d, yyjson_val* p, std::vector<u32>* out, std::string* error) {
    yyjson_val* list = params::get(p, "bones");
    if (!list) {
        return true;
    }
    if (!yyjson_is_arr(list) || yyjson_arr_size(list) == 0) {
        *error = "'bones' must be an array of bone ids or names (omit it for all bones)";
        return false;
    }
    usize i, n;
    yyjson_val* v;
    yyjson_arr_foreach(list, i, n, v) {
        const Bone* b = bone_from(d, v, error);
        if (!b)
            return false;
        out->push_back(b->id);
    }
    return true;
}

VfResult pose_mirror(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "bones"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    std::vector<u32> bones;
    if (!get_bones(*d, p, &bones, error))
        return VF_ERR_INVALID_ARG;
    d->pose = model::mirror_pose(d->model.rig, d->pose, bones);
    e.view.pose = true;
    write_pose(out, *d);
    return VF_OK;
}

// ---- clips ----

void write_clip(JsonWriter& out, const Document& d, const Clip& c, bool keys) {
    out.begin_object();
    out.key("id");
    out.u64(c.id);
    out.key("name");
    out.string(c.name);
    out.key("fps");
    out.f64(static_cast<f64>(c.fps));
    out.key("length");
    out.i64(c.length);
    out.key("loop");
    out.string(model::loop_name(c.loop));
    out.key("shown");
    out.boolean(d.clip == c.id);
    out.key("key_count");
    out.u64(c.key_count());
    out.key("events");
    out.begin_array();
    for (const model::ClipEvent& ev : c.events) {
        out.begin_object();
        out.key("frame");
        out.i64(ev.frame);
        out.key("name");
        out.string(ev.name);
        out.end_object();
    }
    out.end_array();
    if (keys) {
        out.key("keys");
        out.begin_array();
        for (const model::Track& t : c.tracks) {
            const Bone* b = d.model.rig.find_bone(t.bone);
            for (const Key& k : t.keys) {
                out.begin_object();
                out.key("bone");
                out.string(b ? b->name : "");
                out.key("channel");
                out.string(model::channel_name(t.channel));
                out.key("frame");
                out.i64(k.frame);
                out.key("value");
                write_vec(out, k.value);
                out.key("interp");
                out.string(model::interp_name(k.interp));
                if (k.interp == model::Interp::Bezier) {
                    out.key("in");
                    write_vec(out, k.in);
                    out.key("out");
                    write_vec(out, k.out);
                }
                out.end_object();
            }
        }
        for (const model::VisibleTrack& t : c.visible) {
            const Part* part = d.model.find_part(t.part);
            for (const model::VisibleKey& k : t.keys) {
                out.begin_object();
                out.key("part");
                out.string(part ? part->name : "");
                out.key("frame");
                out.i64(k.frame);
                out.key("visible");
                out.boolean(k.visible);
                out.end_object();
            }
        }
        out.end_array();
    }
    out.end_object();
}

VfResult clip_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    out.begin_object();
    out.key("clips");
    out.begin_array();
    for (const Clip& c : d->model.rig.clips) {
        write_clip(out, *d, c, false);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult clip_get(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "clip"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    const Clip* c = d ? clip_from(*d, p, error) : nullptr;
    if (!c)
        return VF_ERR_NOT_FOUND;
    write_clip(out, *d, *c, true);
    return VF_OK;
}

bool clip_params(const Rig& rig, yyjson_val* p, Clip* c, std::string* error) {
    std::string_view name = c->name, loop = model::loop_name(c->loop);
    u64 length = static_cast<u64>(c->length);
    if (!params::get_str(p, "name", &name, error, false) ||
        !check_name(rig.clips, name, c->id, "clip", error) ||
        !get_f32(p, "fps", c->fps, 1, 240, &c->fps, error) ||
        !params::get_u64(p, "length", length, 1, model::kMaxFrame, &length, error) ||
        !params::get_str(p, "loop", &loop, error, false)) {
        return false;
    }
    if (!model::parse_loop(loop, &c->loop)) {
        *error = "'loop' must be \"once\", \"loop\" or \"pingpong\"";
        return false;
    }
    c->name = std::string(name);
    c->length = static_cast<i32>(length);
    if (yyjson_val* list = params::get(p, "events")) {
        std::vector<model::ClipEvent> events;
        usize i, n;
        yyjson_val* v;
        if (!yyjson_is_arr(list) || yyjson_arr_size(list) > 10'000) {
            *error = "'events' must be an array of {\"frame\": .., \"name\": ..}";
            return false;
        }
        yyjson_arr_foreach(list, i, n, v) {
            u64 frame = 0;
            std::string_view en;
            if (!yyjson_is_obj(v) || !check_keys(v, {"frame", "name"}, error) || !params::get(v, "frame") ||
                !params::get_u64(v, "frame", 0, 0, model::kMaxFrame, &frame, error) ||
                !params::get_str(v, "name", &en, error, true) || en.empty()) {
                *error = std::format("events[{}] must be {{\"frame\": 0, \"name\": \"step\"}} {}", i, *error);
                return false;
            }
            events.push_back({static_cast<i32>(frame), std::string(en)});
        }
        std::sort(events.begin(), events.end(), [](const model::ClipEvent& a, const model::ClipEvent& b) {
            return a.frame != b.frame ? a.frame < b.frame : a.name < b.name;
        });
        events.erase(std::unique(events.begin(), events.end()), events.end());
        c->events = std::move(events);
    }
    return true;
}

VfResult clip_add(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "name", "fps", "length", "loop", "events", "from"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Rig& rig = d->model.rig;
    if (rig.clips.size() >= model::kMaxClips) {
        *error = std::format("a model has at most {} clips", model::kMaxClips);
        return VF_ERR_INVALID_ARG;
    }
    Clip c;
    if (yyjson_val* from = params::get(p, "from")) {
        const Clip* src = named<Clip>(
            from, "clip", [&](u32 id) { return std::as_const(rig).find_clip(id); },
            [&](std::string_view n) { return rig.find_clip(n); }, error);
        if (!src)
            return VF_ERR_NOT_FOUND;
        c = *src;
        c.id = 0;
    }
    if (!params::get(p, "name")) {
        *error = "missing required parameter 'name'";
        return VF_ERR_INVALID_ARG;
    }
    if (!clip_params(rig, p, &c, error))
        return VF_ERR_INVALID_ARG;
    c.id = rig.next_clip_id++;
    rig.clips.push_back(c);
    show_clip(*d, c.id, 0); // the new clip is the one being worked on
    write_clip(out, *d, c, false);
    return VF_OK;
}

VfResult clip_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "clip", "name", "fps", "length", "loop", "events"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    Clip* clip = d ? clip_from(*d, p, error) : nullptr;
    if (!clip)
        return VF_ERR_NOT_FOUND;
    Clip c = *clip;
    if (!clip_params(d->model.rig, p, &c, error))
        return VF_ERR_INVALID_ARG;
    *clip = c;
    refresh_pose(*d, *clip);
    write_clip(out, *d, c, false);
    return VF_OK;
}

VfResult clip_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "clip"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    const Clip* clip = d ? clip_from(*d, p, error) : nullptr;
    if (!clip)
        return VF_ERR_NOT_FOUND;
    const u32 id = clip->id;
    std::erase_if(d->model.rig.clips, [&](const Clip& c) { return c.id == id; });
    if (d->clip == id) {
        show_clip(*d, 0, 0);
    }
    out.begin_object();
    out.key("removed");
    out.u64(id);
    out.end_object();
    return VF_OK;
}

VfResult clip_mirror(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "clip", "bones", "offset", "name"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    Clip* clip = d ? clip_from(*d, p, error) : nullptr;
    if (!clip)
        return VF_ERR_NOT_FOUND;
    std::vector<u32> bones;
    if (!get_bones(*d, p, &bones, error))
        return VF_ERR_INVALID_ARG;
    i32 offset = 0;
    if (yyjson_val* v = params::get(p, "offset");
        v && !parse_i32(v, -model::kMaxFrame, model::kMaxFrame, &offset)) {
        *error = std::format("'offset' must be a whole number of frames in ±{}", model::kMaxFrame);
        return VF_ERR_INVALID_ARG;
    }
    Rig& rig = d->model.rig;
    Clip c = model::mirror_clip(rig, *clip, bones, offset);
    if (c.key_count() > model::kMaxKeys) {
        *error = std::format("a clip has at most {} keys", model::kMaxKeys);
        return VF_ERR_INVALID_ARG;
    }
    if (params::get(p, "name")) { // into a new clip
        std::string_view name;
        if (!params::get_str(p, "name", &name, error, true) || !check_name(rig.clips, name, 0, "clip", error))
            return VF_ERR_INVALID_ARG;
        if (rig.clips.size() >= model::kMaxClips) {
            *error = std::format("a model has at most {} clips", model::kMaxClips);
            return VF_ERR_INVALID_ARG;
        }
        c.name = name;
        c.id = rig.next_clip_id++;
        rig.clips.push_back(c);
        show_clip(*d, c.id, 0);
    } else {
        *clip = c;
        refresh_pose(*d, *clip);
    }
    write_clip(out, *d, c, false);
    return VF_OK;
}

// ---- keys ----

struct KeyRef { // {bone, channel, frame} or {part, frame}
    u32 bone = 0, part = 0;
    Channel channel = Channel::Rotation;
    i32 frame = 0;
};

VfResult key_ref(Document& d, yyjson_val* v, KeyRef* r, std::string* error) {
    u64 frame = 0;
    if (!params::get(v, "frame") || !params::get_u64(v, "frame", 0, 0, model::kMaxFrame, &frame, error)) {
        if (error->empty()) {
            *error = "missing 'frame'";
        }
        return VF_ERR_INVALID_ARG;
    }
    r->frame = static_cast<i32>(frame);
    if (yyjson_val* pv = params::get(v, "part")) {
        const Part* part = part_from(d, pv, error);
        r->part = part ? part->id : 0;
        return part ? VF_OK : VF_ERR_NOT_FOUND;
    }
    std::string_view channel;
    if (!params::get_str(v, "channel", &channel, error, true))
        return VF_ERR_INVALID_ARG;
    if (!model::parse_channel(channel, &r->channel)) {
        *error = "'channel' must be \"location\", \"rotation\" or \"scale\"";
        return VF_ERR_INVALID_ARG;
    }
    const Bone* b = bone_from(d, params::get(v, "bone"), error);
    r->bone = b ? b->id : 0;
    return b ? VF_OK : VF_ERR_NOT_FOUND;
}

// Calls fn(index, object, ref) for each entry of `keys`.
template <class F>
VfResult each_key(Document& d, yyjson_val* p, std::initializer_list<std::string_view> allowed,
                  std::string* error, F&& fn) {
    yyjson_val* list = params::get(p, "keys");
    if (!list || !yyjson_is_arr(list) || yyjson_arr_size(list) == 0 ||
        yyjson_arr_size(list) > model::kMaxKeys) {
        *error =
            std::format("'keys' must be an array of 1..{} keys: {{\"bone\": .., \"channel\": .., \"frame\": "
                        ".., ..}} or {{\"part\": .., \"frame\": .., ..}}",
                        model::kMaxKeys);
        return VF_ERR_INVALID_ARG;
    }
    usize i, n;
    yyjson_val* v;
    yyjson_arr_foreach(list, i, n, v) {
        KeyRef r;
        VfResult res = VF_ERR_INVALID_ARG;
        if (!yyjson_is_obj(v)) {
            *error = "must be an object";
        } else if (check_keys(v, allowed, error) && (res = key_ref(d, v, &r, error)) == VF_OK) {
            res = fn(v, r);
        }
        if (res != VF_OK) {
            *error = std::format("keys[{}]: {}", i, *error);
            return res;
        }
    }
    return VF_OK;
}

const Key* find_key(const Clip& c, const KeyRef& r) {
    const model::Track* t = c.find_track(r.bone, r.channel);
    for (usize i = 0; t && i < t->keys.size(); ++i) {
        if (t->keys[i].frame == r.frame) {
            return &t->keys[i];
        }
    }
    return nullptr;
}

VfResult finish_keys(Document& d, Clip* clip, Clip&& c, JsonWriter& out, std::string* error) {
    if (c.key_count() > model::kMaxKeys) {
        *error = std::format("a clip has at most {} keys", model::kMaxKeys);
        return VF_ERR_INVALID_ARG;
    }
    *clip = std::move(c);
    refresh_pose(d, *clip);
    out.begin_object();
    out.key("clip");
    out.u64(clip->id);
    out.key("key_count");
    out.u64(clip->key_count());
    out.end_object();
    return VF_OK;
}

VfResult key_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "clip", "keys"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    Clip* clip = d ? clip_from(*d, p, error) : nullptr;
    if (!clip)
        return VF_ERR_NOT_FOUND;
    Clip c = *clip; // all or nothing
    const VfResult r =
        each_key(*d, p, {"bone", "channel", "part", "frame", "value", "interp", "in", "out", "visible"},
                 error, [&](yyjson_val* v, const KeyRef& ref) {
                     if (ref.part != 0) {
                         yyjson_val* vis = params::get(v, "visible");
                         if (!vis || !yyjson_is_bool(vis)) {
                             *error = "a key of a part needs 'visible': true or false";
                             return VF_ERR_INVALID_ARG;
                         }
                         c.set_visible(ref.part, {ref.frame, yyjson_get_bool(vis)});
                         return VF_OK;
                     }
                     const Key* old = find_key(c, ref);
                     Key k = old ? *old : Key{};
                     k.frame = ref.frame;
                     std::string_view interp = model::interp_name(k.interp);
                     if (!get_vec(v, "value", -kMaxCoord, kMaxCoord, &k.value, error, !old) ||
                         !check_channel(ref.channel, k.value, error) ||
                         !params::get_str(v, "interp", &interp, error, false))
                         return VF_ERR_INVALID_ARG;
                     if (!model::parse_interp(interp, &k.interp)) {
                         *error = "'interp' must be \"constant\", \"linear\", \"smooth\" or \"bezier\"";
                         return VF_ERR_INVALID_ARG;
                     }
                     if (!get_vec(v, "in", -kMaxCoord, kMaxCoord, &k.in, error) ||
                         !get_vec(v, "out", -kMaxCoord, kMaxCoord, &k.out, error))
                         return VF_ERR_INVALID_ARG;
                     c.set_key(ref.bone, ref.channel, k);
                     return VF_OK;
                 });
    return r != VF_OK ? r : finish_keys(*d, clip, std::move(c), out, error);
}

VfResult key_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "clip", "keys"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    Clip* clip = d ? clip_from(*d, p, error) : nullptr;
    if (!clip)
        return VF_ERR_NOT_FOUND;
    Clip c = *clip;
    const VfResult r =
        each_key(*d, p, {"bone", "channel", "part", "frame"}, error, [&](yyjson_val*, const KeyRef& k) {
            const bool ok =
                k.part != 0 ? c.remove_visible(k.part, k.frame) : c.remove_key(k.bone, k.channel, k.frame);
            if (!ok) {
                *error = std::format("there is no such key at frame {}", k.frame);
                return VF_ERR_NOT_FOUND;
            }
            return VF_OK;
        });
    return r != VF_OK ? r : finish_keys(*d, clip, std::move(c), out, error);
}

VfResult key_move(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "clip", "keys", "shift", "scale", "around", "copy"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    Clip* clip = d ? clip_from(*d, p, error) : nullptr;
    if (!clip)
        return VF_ERR_NOT_FOUND;
    f32 shift = 0, scale = 1, around = 0;
    bool copy = false;
    if (!get_f32(p, "shift", 0, -1e6f, 1e6f, &shift, error) ||
        !get_f32(p, "scale", 1, 0.001f, 1000, &scale, error) ||
        !get_f32(p, "around", 0, 0, 1e6f, &around, error) ||
        !params::get_bool(p, "copy", false, &copy, error))
        return VF_ERR_INVALID_ARG;
    auto moved = [&](i32 f) { return std::lround((static_cast<f32>(f) - around) * scale + around + shift); };
    Clip c = *clip;
    std::vector<std::pair<KeyRef, Key>> keys;
    std::vector<std::pair<u32, model::VisibleKey>> visible;
    auto take = [&](const KeyRef& r) {
        const auto to = moved(r.frame);
        if (to < 0 || to > model::kMaxFrame) {
            *error =
                std::format("the key at frame {} would move to {}, before the start or too far", r.frame, to);
            return VF_ERR_INVALID_ARG;
        }
        if (r.part != 0) {
            for (const model::VisibleTrack& t : clip->visible) {
                for (const model::VisibleKey& k : t.keys) {
                    if (t.part == r.part && k.frame == r.frame) {
                        visible.push_back({r.part, {static_cast<i32>(to), k.visible}});
                        if (!copy) {
                            c.remove_visible(r.part, r.frame);
                        }
                        return VF_OK;
                    }
                }
            }
        } else if (const Key* k = find_key(*clip, r)) {
            Key n = *k;
            n.frame = static_cast<i32>(to);
            for (usize i = 0; i < 3; ++i) { // tangents are per frame
                n.in[i] /= scale;
                n.out[i] /= scale;
            }
            keys.push_back({r, n});
            if (!copy) {
                c.remove_key(r.bone, r.channel, r.frame);
            }
            return VF_OK;
        }
        *error = std::format("there is no such key at frame {}", r.frame);
        return VF_ERR_NOT_FOUND;
    };
    if (params::get(p, "keys")) {
        const VfResult r = each_key(*d, p, {"bone", "channel", "part", "frame"}, error,
                                    [&](yyjson_val*, const KeyRef& k) { return take(k); });
        if (r != VF_OK)
            return r;
    } else { // the whole clip
        for (const model::Track& t : clip->tracks) {
            for (const Key& k : t.keys) {
                if (const VfResult r = take({t.bone, 0, t.channel, k.frame}); r != VF_OK)
                    return r;
            }
        }
        for (const model::VisibleTrack& t : clip->visible) {
            for (const model::VisibleKey& k : t.keys) {
                if (const VfResult r = take({0, t.part, Channel::Rotation, k.frame}); r != VF_OK)
                    return r;
            }
        }
    }
    for (const auto& [r, k] : keys) { // moved keys replace what stood on their new frames
        c.set_key(r.bone, r.channel, k);
    }
    for (const auto& [part, k] : visible) {
        c.set_visible(part, k);
    }
    return finish_keys(*d, clip, std::move(c), out, error);
}

// ---- references ----

void write_reference(JsonWriter& out, const Reference& r) {
    out.begin_object();
    out.key("id");
    out.u64(r.id);
    out.key("name");
    out.string(r.name);
    out.key("path");
    out.string(r.path);
    out.key("axis");
    out.string(std::string(1, static_cast<char>('x' + r.axis)));
    out.key("center");
    write_vec(out, r.center);
    out.key("width");
    out.f64(static_cast<f64>(r.width));
    out.key("opacity");
    out.f64(static_cast<f64>(r.opacity));
    out.key("flip");
    out.boolean(r.flip);
    out.key("visible");
    out.boolean(r.visible);
    out.end_object();
}

VfResult reference_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    out.begin_object();
    out.key("references");
    out.begin_array();
    for (const Reference& r : d->model.references) {
        write_reference(out, r);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

bool reference_params(const Document& d, yyjson_val* p, Reference* r, std::string* error) {
    std::string_view name = r->name, path;
    i32 axis = 0;
    if (!params::get_str(p, "path", &path, error, r->path.empty()) ||
        !params::get_str(p, "name", &name, error, false) || !get_axis(p, "axis", r->axis, &axis, error) ||
        !get_vec(p, "center", -kMaxCoord, kMaxCoord, &r->center, error) ||
        !get_f32(p, "width", r->width, 0.01f, 1e6f, &r->width, error) ||
        !get_f32(p, "opacity", r->opacity, 0, 1, &r->opacity, error) ||
        !params::get_bool(p, "flip", r->flip, &r->flip, error) ||
        !params::get_bool(p, "visible", r->visible, &r->visible, error)) {
        return false;
    }
    if (!path.empty()) {
        r->path = platform::path_absolute(path);
        model::Image img;
        if (!model::load_image(r->path, &img, error)) {
            return false;
        }
    }
    r->name = name.empty() ? platform::path_filename_stem(r->path) : std::string(name);
    if (name.empty()) {
        std::string base = r->name;
        for (u32 n = 1; std::any_of(d.model.references.begin(), d.model.references.end(),
                                    [&](const Reference& o) { return o.id != r->id && o.name == r->name; });
             ++n) {
            r->name = std::format("{}.{:03}", base, n);
        }
    }
    r->axis = static_cast<u8>(axis);
    return check_name(d.model.references, r->name, r->id, "reference", error);
}

VfResult reference_add(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "path", "name", "axis", "center", "width", "opacity", "flip", "visible"},
                    error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Reference r;
    if (d->model.references.size() >= 32) {
        *error = "a model has at most 32 reference pictures";
        return VF_ERR_INVALID_ARG;
    }
    if (!reference_params(*d, p, &r, error))
        return VF_ERR_INVALID_ARG;
    r.id = d->model.next_reference_id++;
    d->model.references.push_back(r);
    write_reference(out, r);
    return VF_OK;
}

Reference* reference_from(Document& d, yyjson_val* v, std::string* error) {
    return named<Reference>(
        v, "reference",
        [&](u32 id) -> const Reference* {
            for (const Reference& r : d.model.references) {
                if (r.id == id) {
                    return &r;
                }
            }
            return nullptr;
        },
        [&](std::string_view n) -> const Reference* {
            for (const Reference& r : d.model.references) {
                if (r.name == n) {
                    return &r;
                }
            }
            return nullptr;
        },
        error);
}

VfResult reference_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(
            p,
            {"model", "reference", "path", "name", "axis", "center", "width", "opacity", "flip", "visible"},
            error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    Reference* ref = d ? reference_from(*d, params::get(p, "reference"), error) : nullptr;
    if (!ref)
        return VF_ERR_NOT_FOUND;
    Reference r = *ref;
    if (!reference_params(*d, p, &r, error))
        return VF_ERR_INVALID_ARG;
    *ref = r;
    write_reference(out, r);
    return VF_OK;
}

VfResult reference_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "reference"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    const Reference* ref = d ? reference_from(*d, params::get(p, "reference"), error) : nullptr;
    if (!ref)
        return VF_ERR_NOT_FOUND;
    const u32 id = ref->id;
    std::erase_if(d->model.references, [&](const Reference& r) { return r.id == id; });
    out.begin_object();
    out.key("removed");
    out.u64(id);
    out.end_object();
    return VF_OK;
}

#define VF_V3   "{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"minItems\":3,\"maxItems\":3}"
#define VF_ID   "{\"type\":[\"integer\",\"string\"]}"
#define VF_LIST "{\"type\":\"array\",\"items\":{\"type\":[\"integer\",\"string\"]}}"
#define VF_OBJ(props, required)                                                                              \
    "{\"type\":\"object\",\"properties\":{" VF_M_MODEL props "},\"required\":[" required                     \
    "],\"additionalProperties\":false}"
#define VF_BONE                                                                                              \
    ",\"name\":{\"type\":\"string\"},\"parent\":" VF_ID ",\"head\":" VF_V3 ",\"tail\":" VF_V3                \
    ",\"parts\":" VF_LIST
#define VF_CLIP                                                                                              \
    ",\"name\":{\"type\":\"string\"},\"fps\":{\"type\":\"number\",\"minimum\":1,\"maximum\":240,"            \
    "\"default\":24},\"length\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":1000000,\"default\":24,"     \
    "\"description\":\"frames\"},\"loop\":{\"type\":\"string\",\"enum\":[\"once\",\"loop\",\"pingpong\"],"   \
    "\"default\":\"loop\"},\"events\":{\"type\":\"array\",\"items\":{\"type\":\"object\"},"                  \
    "\"description\":\"[{frame, name}]: replaces the whole list\"}"
#define VF_KEYS(what)                                                                                        \
    ",\"clip\":" VF_ID                                                                                       \
    ",\"keys\":{\"type\":\"array\",\"items\":{\"type\":\"object\"},\"description\":\"" what "\"}"
#define VF_REFERENCE                                                                                         \
    ",\"path\":{\"type\":\"string\"},\"name\":{\"type\":\"string\"},\"axis\":{\"type\":\"string\","          \
    "\"enum\":[\"x\",\"y\",\"z\"],\"default\":\"z\",\"description\":\"normal of its "                        \
    "plane\"},\"center\":" VF_V3                                                                             \
    ",\"width\":{\"type\":\"number\",\"default\":32,\"description\":\"voxels\"},\"opacity\":{"               \
    "\"type\":\"number\",\"minimum\":0,\"maximum\":1,\"default\":0.5},\"flip\":{\"type\":\"boolean\"},"      \
    "\"visible\":{\"type\":\"boolean\"}"

} // namespace

void register_rig_commands(VfEngine& e) {
    constexpr u32 kAi = VF_CMD_FLAG_AI_EXPOSED;
    const NativeCommandDesc list[] = {
        {"model.bone.list", CmdKind::Query, kAi, "Bones of the skeleton with the parts that follow each.",
         VF_OBJ("", ""), bone_list},
        {"model.bone.add", CmdKind::Command, kAi,
         "Adds a bone: `head` is the joint, `tail` only shows where the bone points (model coordinates, "
         "voxels; fractions allowed). `parts` follow the bone; a part without a bone follows its parent "
         "part. "
         "At rest a bone has the axes of the model.",
         VF_OBJ(VF_BONE, "\"name\",\"head\""), recorded<bone_add>},
        {"model.bone.set", CmdKind::Command, kAi,
         "Changes a bone; a new `head` moves the whole bone unless `tail` is given. `parts` replaces the "
         "list "
         "of parts that follow it. The parts stay in place: only the joint moves.",
         VF_OBJ(",\"bone\":" VF_ID VF_BONE, "\"bone\""), recorded<bone_set>},
        {"model.bone.remove", CmdKind::Command, kAi,
         "Removes a bone and its keys; its children and parts go to its parent.",
         VF_OBJ(",\"bone\":" VF_ID, "\"bone\""), recorded<bone_remove>},
        {"model.pose.get", CmdKind::Query, kAi,
         "The pose the viewport shows: bones out of rest, and where every joint is.", VF_OBJ("", ""),
         pose_get},
        {"model.pose.set", CmdKind::Command, kAi,
         "Poses bones and turns Pose view on: location (voxels), rotation (degrees, about X, then Y, then Z "
         "of "
         "the parent), scale; channels not given stay. A pose is not saved with the model: write it into a "
         "clip with model.key.set.",
         VF_OBJ(
             ",\"bones\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":{\"bone\":" VF_ID
             ",\"location\":" VF_V3 ",\"rotation\":" VF_V3 ",\"scale\":" VF_V3 "},\"required\":[\"bone\"]}}",
             "\"bones\""),
         recorded<pose_set>},
        {"model.pose.reset", CmdKind::Command, kAi, "Puts bones (all by default) back to rest.",
         VF_OBJ(",\"bones\":" VF_LIST, ""), recorded<pose_reset>},
        {"model.pose.mirror", CmdKind::Command, kAi,
         "Reflects the shown pose left to right: each bone of `bones` (default: all, a flipped pose) takes "
         "the "
         "mirrored pose of its counterpart by name (left/right, or L/R as in arm.L, R_leg); a bone without "
         "one mirrors itself. Key it with model.key.set.",
         VF_OBJ(",\"bones\":" VF_LIST, ""), recorded<pose_mirror>},
        {"model.clip.list", CmdKind::Query, kAi, "Animation clips of the model.", VF_OBJ("", ""), clip_list},
        {"model.clip.get", CmdKind::Query, kAi, "One clip with all its keys (default: the shown one).",
         VF_OBJ(",\"clip\":" VF_ID, ""), clip_get},
        {"model.clip.add", CmdKind::Command, kAi,
         "Adds an animation clip and shows it. `from`: a copy of another clip. In a loop frame `length` is "
         "frame 0 again: put the same key on both.",
         VF_OBJ(VF_CLIP ",\"from\":" VF_ID, "\"name\""), recorded<clip_add>},
        {"model.clip.set", CmdKind::Command, kAi,
         "Changes a clip: name, fps, length, loop, events for the game (\"step\", \"hit\"). Keys stay where "
         "they "
         "are: see model.key.move.",
         VF_OBJ(",\"clip\":" VF_ID VF_CLIP, ""), recorded<clip_set>},
        {"model.clip.remove", CmdKind::Command, kAi, "Removes a clip.", VF_OBJ(",\"clip\":" VF_ID, ""),
         recorded<clip_remove>},
        {"model.clip.mirror", CmdKind::Command, kAi,
         "Replaces the keys of `bones` (default: all, a flipped clip) by the mirrored keys of their "
         "counterparts (see model.pose.mirror), `offset` frames later; loops wrap around. Animate one leg, "
         "then "
         "{bones: [\"leg_r\"], offset: half the length} makes the other. `name`: into a new clip.",
         VF_OBJ(",\"clip\":" VF_ID ",\"bones\":" VF_LIST
                ",\"offset\":{\"type\":\"integer\",\"default\":0},\"name\":{\"type\":\"string\"}",
                ""),
         recorded<clip_mirror>},
        {"model.key.set", CmdKind::Command, kAi,
         "Adds or changes keys of a clip, all or none. A key of a bone: {bone, channel: "
         "location|rotation|scale, frame, value: [x, y, z], interp: constant|linear|smooth|bezier (to the "
         "next "
         "key; default smooth), in, out: slopes per frame for bezier}; an existing key keeps what is not "
         "given. "
         "A key of a part: {part, frame, visible} (frame-by-frame animation out of parts).",
         VF_OBJ(VF_KEYS("[{bone, channel, frame, value, interp}] or [{part, frame, visible}]"), "\"keys\""),
         recorded<key_set>},
        {"model.key.remove", CmdKind::Command, kAi, "Removes keys of a clip, all or none.",
         VF_OBJ(VF_KEYS("[{bone, channel, frame}] or [{part, frame}]"), "\"keys\""), recorded<key_remove>},
        {"model.key.move", CmdKind::Command, kAi,
         "Moves keys in time (all keys of the clip by default): frame = (frame - around) * scale + around + "
         "shift, rounded. Keys already on the new frames are replaced. copy: the old keys stay.",
         VF_OBJ(VF_KEYS("[{bone, channel, frame}] or [{part, frame}]") ",\"shift\":{\"type\":\"number\","
                                                                       "\"default\":0},\"scale\":{\"type\":"
                                                                       "\"number\",\"default\":1},\"around\":"
                                                                       "{\"type\":\"number\","
                                                                       "\"default\":0},\"copy\":{\"type\":"
                                                                       "\"boolean\",\"default\":false}",
                ""),
         recorded<key_move>},
        {"model.reference.list", CmdKind::Query, kAi, "Reference pictures of the model.", VF_OBJ("", ""),
         reference_list},
        {"model.reference.add", CmdKind::Command, kAi,
         "Hangs a picture (PNG, JPEG) in the viewport to model after. It is not part of the model: export "
         "leaves it out. The file is read from `path` every time the model is opened.",
         VF_OBJ(VF_REFERENCE, "\"path\""), recorded<reference_add>},
        {"model.reference.set", CmdKind::Command, kAi, "Moves or changes a reference picture.",
         VF_OBJ(",\"reference\":" VF_ID VF_REFERENCE, "\"reference\""), recorded<reference_set>},
        {"model.reference.remove", CmdKind::Command, kAi, "Removes a reference picture (the file stays).",
         VF_OBJ(",\"reference\":" VF_ID, "\"reference\""), recorded<reference_remove>},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf

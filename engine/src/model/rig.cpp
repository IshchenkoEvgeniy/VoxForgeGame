#include "model/rig.h"

#include "model/model.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace vf::model {
namespace {

constexpr f32 kRad = 3.14159265358979f / 180.0f;

u64 mix(u64 h, u64 v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    h *= 0xFF51AFD7ED558CCDull;
    return h ^ (h >> 32);
}
u64 mix(u64 h, std::string_view s) {
    h = mix(h, s.size());
    for (const char c : s) {
        h = mix(h, static_cast<u8>(c));
    }
    return h;
}
u64 mix(u64 h, const Vec3& v) {
    for (const f32 x : v) {
        h = mix(h, std::bit_cast<u32>(x == 0.0f ? 0.0f : x)); // -0 equals 0
    }
    return h;
}

template <class T, usize N> bool parse_name(const char* const (&names)[N], std::string_view s, T* out) {
    for (usize i = 0; i < N; ++i) {
        if (s == names[i]) {
            *out = static_cast<T>(i);
            return true;
        }
    }
    return false;
}
constexpr const char* kChannels[] = {"location", "rotation", "scale"};
constexpr const char* kInterps[] = {"constant", "linear", "smooth", "bezier"};
constexpr const char* kLoops[] = {"once", "loop", "pingpong"};

template <class K> void put_key(std::vector<K>& keys, const K& k) {
    const auto it =
        std::lower_bound(keys.begin(), keys.end(), k.frame, [](const K& a, i32 f) { return a.frame < f; });
    if (it != keys.end() && it->frame == k.frame) {
        *it = k;
    } else {
        keys.insert(it, k);
    }
}

// Slope of a Smooth key: monotone (no overshoot past the neighbours).
f32 auto_slope(f32 v0, f32 v, f32 v1, f32 d0, f32 d1) {
    const f32 a = (v - v0) / d0, b = (v1 - v) / d1;
    if (a * b <= 0) {
        return 0;
    }
    const f32 w0 = 2 * d1 + d0, w1 = d1 + 2 * d0;
    return (w0 + w1) / (w0 / a + w1 / b); // weighted harmonic mean (Fritsch-Carlson)
}

} // namespace

const char* channel_name(Channel c) {
    return kChannels[static_cast<usize>(c)];
}
bool parse_channel(std::string_view s, Channel* out) {
    return parse_name(kChannels, s, out);
}
const char* interp_name(Interp i) {
    return kInterps[static_cast<usize>(i)];
}
bool parse_interp(std::string_view s, Interp* out) {
    return parse_name(kInterps, s, out);
}
const char* loop_name(Loop l) {
    return kLoops[static_cast<usize>(l)];
}
bool parse_loop(std::string_view s, Loop* out) {
    return parse_name(kLoops, s, out);
}

// ---- clips ----

const Track* Clip::find_track(u32 bone, Channel c) const {
    for (const Track& t : tracks) {
        if (t.bone == bone && t.channel == c) {
            return &t;
        }
    }
    return nullptr;
}
Track* Clip::find_track(u32 bone, Channel c) {
    return const_cast<Track*>(std::as_const(*this).find_track(bone, c));
}

Track& Clip::track(u32 bone, Channel c) {
    if (Track* t = find_track(bone, c)) {
        return *t;
    }
    const auto it = std::find_if(tracks.begin(), tracks.end(), [&](const Track& t) {
        return t.bone > bone || (t.bone == bone && t.channel > c);
    });
    return *tracks.insert(it, Track{bone, c, {}});
}

void Clip::set_key(u32 bone, Channel c, const Key& k) {
    put_key(track(bone, c).keys, k);
}

bool Clip::remove_key(u32 bone, Channel c, i32 frame) {
    Track* t = find_track(bone, c);
    const bool removed = t && std::erase_if(t->keys, [&](const Key& k) { return k.frame == frame; }) > 0;
    std::erase_if(tracks, [](const Track& x) { return x.keys.empty(); });
    return removed;
}

void Clip::set_visible(u32 part, VisibleKey k) {
    auto it =
        std::find_if(visible.begin(), visible.end(), [&](const VisibleTrack& t) { return t.part >= part; });
    if (it == visible.end() || it->part != part) {
        it = visible.insert(it, VisibleTrack{part, {}});
    }
    put_key(it->keys, k);
}

bool Clip::remove_visible(u32 part, i32 frame) {
    usize n = 0;
    for (VisibleTrack& t : visible) {
        if (t.part == part) {
            n += std::erase_if(t.keys, [&](const VisibleKey& k) { return k.frame == frame; });
        }
    }
    std::erase_if(visible, [](const VisibleTrack& t) { return t.keys.empty(); });
    return n > 0;
}

usize Clip::key_count() const {
    usize n = 0;
    for (const Track& t : tracks) {
        n += t.keys.size();
    }
    for (const VisibleTrack& t : visible) {
        n += t.keys.size();
    }
    return n;
}

// ---- rig ----

const Bone* Rig::find_bone(u32 id) const {
    for (const Bone& b : bones) {
        if (b.id == id) {
            return &b;
        }
    }
    return nullptr;
}
Bone* Rig::find_bone(u32 id) {
    return const_cast<Bone*>(std::as_const(*this).find_bone(id));
}
const Bone* Rig::find_bone(std::string_view name) const {
    for (const Bone& b : bones) {
        if (b.name == name) {
            return &b;
        }
    }
    return nullptr;
}
const Clip* Rig::find_clip(u32 id) const {
    for (const Clip& c : clips) {
        if (c.id == id) {
            return &c;
        }
    }
    return nullptr;
}
Clip* Rig::find_clip(u32 id) {
    return const_cast<Clip*>(std::as_const(*this).find_clip(id));
}
const Clip* Rig::find_clip(std::string_view name) const {
    for (const Clip& c : clips) {
        if (c.name == name) {
            return &c;
        }
    }
    return nullptr;
}

bool Rig::below(u32 bone, u32 ancestor) const {
    for (usize guard = 0; bone != 0 && guard <= bones.size(); ++guard) {
        if (bone == ancestor) {
            return true;
        }
        const Bone* b = find_bone(bone);
        bone = b ? b->parent : 0;
    }
    return false;
}

void Rig::remove_bone(u32 id) {
    const Bone* b = find_bone(id);
    if (!b) {
        return;
    }
    const u32 parent = b->parent;
    std::erase_if(bones, [&](const Bone& x) { return x.id == id; });
    for (Bone& x : bones) {
        if (x.parent == id) {
            x.parent = parent;
        }
    }
    for (Clip& c : clips) {
        std::erase_if(c.tracks, [&](const Track& t) { return t.bone == id; });
    }
}

void Rig::part_removed(u32 part) {
    for (Clip& c : clips) {
        std::erase_if(c.visible, [&](const VisibleTrack& t) { return t.part == part; });
    }
}

u64 Rig::hash(u64 h) const {
    h = mix(h, u64{next_bone_id} << 32 | next_clip_id);
    h = mix(h, bones.size());
    for (const Bone& b : bones) {
        h = mix(mix(h, u64{b.id} << 32 | b.parent), std::string_view(b.name));
        h = mix(mix(h, b.head), b.tail);
    }
    for (const Clip& c : clips) {
        h = mix(mix(h, c.id), std::string_view(c.name));
        h = mix(mix(h, std::bit_cast<u32>(c.fps)),
                static_cast<u64>(c.length) << 8 | static_cast<u64>(c.loop));
        for (const Track& t : c.tracks) {
            h = mix(h, u64{t.bone} << 8 | static_cast<u64>(t.channel));
            for (const Key& k : t.keys) {
                h = mix(h, static_cast<u64>(static_cast<u32>(k.frame)) << 8 | static_cast<u64>(k.interp));
                h = mix(mix(mix(h, k.value), k.in), k.out);
            }
        }
        for (const VisibleTrack& t : c.visible) {
            h = mix(h, u64{t.part} | u64{1} << 40);
            for (const VisibleKey& k : t.keys) {
                h = mix(h, static_cast<u64>(static_cast<u32>(k.frame)) << 1 | (k.visible ? 1u : 0u));
            }
        }
        for (const ClipEvent& ev : c.events) {
            h = mix(mix(h, static_cast<u32>(ev.frame)), std::string_view(ev.name));
        }
    }
    return h;
}

usize Rig::bytes() const {
    usize n = bones.size() * sizeof(Bone) + clips.size() * sizeof(Clip);
    for (const Clip& c : clips) {
        n += c.key_count() * sizeof(Key) + c.events.size() * sizeof(ClipEvent);
    }
    return n;
}

// ---- poses ----

const BonePose* Pose::find(u32 bone) const {
    const auto it = std::lower_bound(bones.begin(), bones.end(), bone,
                                     [](const BonePose& p, u32 id) { return p.bone < id; });
    return it != bones.end() && it->bone == bone ? &*it : nullptr;
}
BonePose Pose::get(u32 bone) const {
    const BonePose* p = find(bone);
    return p ? *p : BonePose{bone};
}
void Pose::set(const BonePose& p) {
    const auto it = std::lower_bound(bones.begin(), bones.end(), p.bone,
                                     [](const BonePose& q, u32 id) { return q.bone < id; });
    const bool found = it != bones.end() && it->bone == p.bone;
    if (p.rest()) {
        if (found) {
            bones.erase(it);
        }
    } else if (found) {
        *it = p;
    } else {
        bones.insert(it, p);
    }
}

Vec3 Affine::vector(const Vec3& v) const {
    Vec3 r;
    for (usize i = 0; i < 3; ++i) {
        r[i] = m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2];
    }
    return r;
}
Vec3 Affine::point(const Vec3& p) const {
    const Vec3 r = vector(p);
    return {r[0] + m[0][3], r[1] + m[1][3], r[2] + m[2][3]};
}
bool Affine::identity() const {
    const Affine unit;
    return std::equal(&m[0][0], &m[0][0] + 12, &unit.m[0][0]);
}

Affine operator*(const Affine& a, const Affine& b) {
    Affine r;
    for (usize i = 0; i < 3; ++i) {
        for (usize j = 0; j < 4; ++j) {
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] +
                        (j == 3 ? a.m[i][3] : 0.0f);
        }
    }
    return r;
}

Affine inverse(const Affine& a) {
    const auto& m = a.m;
    const f32 c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1], c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2],
              c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
    const f32 k = 1.0f / (m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02);
    Affine r;
    r.m[0][0] = c00 * k;
    r.m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * k;
    r.m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * k;
    r.m[1][0] = c01 * k;
    r.m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * k;
    r.m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * k;
    r.m[2][0] = c02 * k;
    r.m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * k;
    r.m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * k;
    const Vec3 t = r.vector({m[0][3], m[1][3], m[2][3]});
    for (usize i = 0; i < 3; ++i) {
        r.m[i][3] = -t[i];
    }
    return r;
}

Affine rotation_matrix(const Vec3& deg) { // Rz * Ry * Rx
    const f32 cx = std::cos(deg[0] * kRad), sx = std::sin(deg[0] * kRad);
    const f32 cy = std::cos(deg[1] * kRad), sy = std::sin(deg[1] * kRad);
    const f32 cz = std::cos(deg[2] * kRad), sz = std::sin(deg[2] * kRad);
    Affine r;
    r.m[0][0] = cz * cy;
    r.m[0][1] = cz * sy * sx - sz * cx;
    r.m[0][2] = cz * sy * cx + sz * sx;
    r.m[1][0] = sz * cy;
    r.m[1][1] = sz * sy * sx + cz * cx;
    r.m[1][2] = sz * sy * cx - cz * sx;
    r.m[2][0] = -sy;
    r.m[2][1] = cy * sx;
    r.m[2][2] = cy * cx;
    return r;
}

Vec3 rotation_angles(const Affine& r, const Vec3& near) {
    const f32 sy = std::clamp(-r.m[2][0], -1.0f, 1.0f);
    Vec3 a;
    a[1] = std::asin(sy) / kRad;
    if (std::abs(sy) < 0.99999f) {
        a[0] = std::atan2(r.m[2][1], r.m[2][2]) / kRad;
        a[2] = std::atan2(r.m[1][0], r.m[0][0]) / kRad;
    } else { // X and Z turn about the same axis: keep Z as it was
        a[2] = near[2];
        const f32 c = std::cos(near[2] * kRad), s = std::sin(near[2] * kRad);
        a[0] = std::atan2(s * r.m[0][2] - c * r.m[1][2], c * r.m[1][1] - s * r.m[0][1]) / kRad;
    }
    // The same rotation the other way round; whole turns to stay next to the previous angles.
    Vec3 b{a[0] + 180.0f, 180.0f - a[1], a[2] + 180.0f};
    f32 da = 0, db = 0;
    for (usize i = 0; i < 3; ++i) {
        a[i] = near[i] + std::remainder(a[i] - near[i], 360.0f);
        b[i] = near[i] + std::remainder(b[i] - near[i], 360.0f);
        da += std::abs(a[i] - near[i]);
        db += std::abs(b[i] - near[i]);
    }
    return db < da ? b : a;
}

Vec3 sample(const Track& t, f32 frame, bool looped, i32 length) {
    const std::vector<Key>& k = t.keys;
    const usize n = k.size();
    if (n == 0) {
        return t.channel == Channel::Scale ? Vec3{1, 1, 1} : Vec3{};
    }
    if (frame <= static_cast<f32>(k.front().frame)) {
        return k.front().value;
    }
    if (frame >= static_cast<f32>(k.back().frame)) {
        return k.back().value;
    }
    const usize hi = static_cast<usize>(
        std::upper_bound(k.begin(), k.end(), frame,
                         [](f32 f, const Key& x) { return f < static_cast<f32>(x.frame); }) -
        k.begin());
    const Key &a = k[hi - 1], &b = k[hi];
    if (a.interp == Interp::Constant) {
        return a.value;
    }
    const f32 d = static_cast<f32>(b.frame - a.frame);
    const f32 s = (frame - static_cast<f32>(a.frame)) / d;
    Vec3 out;
    // A loop closed by equal first and last keys runs smoothly through its seam.
    const bool closed = looped && n > 2 && k.front().frame == 0 && k.back().frame == length &&
                        k.front().value == k.back().value;
    auto slope = [&](usize i, usize c) {
        const bool first = i == 0, last = i + 1 == n;
        if ((first || last) && !closed) {
            return 0.0f;
        }
        const Key& p = first ? k[n - 2] : k[i - 1];
        const Key& q = last ? k[1] : k[i + 1];
        const f32 d0 = static_cast<f32>(first ? length - p.frame : k[i].frame - p.frame);
        const f32 d1 = static_cast<f32>(last ? q.frame : q.frame - k[i].frame);
        return auto_slope(p.value[c], k[i].value[c], q.value[c], d0, d1);
    };
    for (usize c = 0; c < 3; ++c) {
        const f32 v0 = a.value[c], v1 = b.value[c];
        if (a.interp == Interp::Linear) {
            out[c] = v0 + (v1 - v0) * s;
            continue;
        }
        const f32 m0 = (a.interp == Interp::Bezier ? a.out[c] : slope(hi - 1, c)) * d;
        const f32 m1 = (b.interp == Interp::Bezier ? b.in[c] : slope(hi, c)) * d;
        const f32 s2 = s * s, s3 = s2 * s;
        out[c] =
            (2 * s3 - 3 * s2 + 1) * v0 + (s3 - 2 * s2 + s) * m0 + (3 * s2 - 2 * s3) * v1 + (s3 - s2) * m1;
    }
    return out;
}

f32 clip_frame(const Clip& c, f64 seconds) {
    const f64 f = std::max(0.0, seconds) * static_cast<f64>(c.fps), len = std::max(1, c.length);
    switch (c.loop) {
    case Loop::Once:
        return static_cast<f32>(std::min(f, len));
    case Loop::Loop:
        return static_cast<f32>(std::fmod(f, len));
    case Loop::PingPong:
        break;
    }
    const f64 x = std::fmod(f, 2 * len);
    return static_cast<f32>(x <= len ? x : 2 * len - x);
}

void apply_clip(const Clip& c, f32 frame, Pose* pose) {
    for (const Track& t : c.tracks) {
        BonePose p = pose->get(t.bone);
        Vec3 v = sample(t, frame, c.loop == Loop::Loop, c.length);
        if (t.channel == Channel::Scale) { // own tangents may overshoot
            for (f32& x : v) {
                x = std::clamp(x, kMinPoseScale, kMaxPoseScale);
            }
        }
        p.channel(t.channel) = v;
        pose->set(p);
    }
}

Pose blend_pose(const Pose& a, const Pose& b, f32 t) {
    if (t <= 0 || t >= 1) {
        return t <= 0 ? a : b;
    }
    Pose out = b;
    const auto mix = [&](u32 bone) {
        const BonePose p = a.get(bone), q = b.get(bone);
        BonePose r{bone};
        for (usize i = 0; i < 3; ++i) {
            r.location[i] = p.location[i] + (q.location[i] - p.location[i]) * t;
            r.scale[i] = p.scale[i] + (q.scale[i] - p.scale[i]) * t;
        }
        r.rotation = q.rotation;
        if (p.rotation != q.rotation) {
            // The mixed axes made square again: close to the exact turn for what clips do.
            const Affine x = rotation_matrix(p.rotation), y = rotation_matrix(q.rotation);
            Vec3 axis[3];
            for (usize c = 0; c < 3; ++c) {
                for (usize k = 0; k < 3; ++k) {
                    axis[c][k] = x.m[k][c] + (y.m[k][c] - x.m[k][c]) * t;
                }
            }
            const auto dot = [](const Vec3& u, const Vec3& v) {
                return u[0] * v[0] + u[1] * v[1] + u[2] * v[2];
            };
            const f32 l0 = std::sqrt(dot(axis[0], axis[0]));
            if (l0 > 1e-3f) {
                for (f32& v : axis[0]) {
                    v /= l0;
                }
                const f32 along = dot(axis[1], axis[0]);
                for (usize k = 0; k < 3; ++k) {
                    axis[1][k] -= along * axis[0][k];
                }
                const f32 l1 = std::sqrt(dot(axis[1], axis[1]));
                if (l1 > 1e-3f) {
                    for (f32& v : axis[1]) {
                        v /= l1;
                    }
                    axis[2] = {axis[0][1] * axis[1][2] - axis[0][2] * axis[1][1],
                               axis[0][2] * axis[1][0] - axis[0][0] * axis[1][2],
                               axis[0][0] * axis[1][1] - axis[0][1] * axis[1][0]};
                    Affine m;
                    for (usize c = 0; c < 3; ++c) {
                        for (usize k = 0; k < 3; ++k) {
                            m.m[k][c] = axis[c][k];
                        }
                    }
                    r.rotation = rotation_angles(m, q.rotation);
                }
            }
        }
        out.set(r);
    };
    for (const BonePose& p : a.bones) {
        mix(p.bone);
    }
    for (const BonePose& q : b.bones) {
        if (!a.find(q.bone)) {
            mix(q.bone);
        }
    }
    return out;
}

void bone_matrices(const Rig& rig, const Pose& pose, std::vector<Affine>* out) {
    const usize n = rig.bones.size();
    out->assign(n, Affine{});
    std::vector<u8> done(n);
    std::vector<usize> chain;
    auto index_of = [&](u32 id) {
        for (usize i = 0; i < n; ++i) {
            if (rig.bones[i].id == id) {
                return i;
            }
        }
        return n;
    };
    for (usize i = 0; i < n; ++i) {
        chain.clear();
        for (usize k = i; k < n && !done[k] && chain.size() <= n; k = index_of(rig.bones[k].parent)) {
            chain.push_back(k);
        }
        while (!chain.empty()) {
            const usize k = chain.back();
            chain.pop_back();
            const Bone& b = rig.bones[k];
            Affine local;
            if (const BonePose* p = pose.find(b.id)) { // T(head + location) R S T(-head)
                local = rotation_matrix(p->rotation);
                for (auto& row : local.m) {
                    for (usize c = 0; c < 3; ++c) {
                        row[c] *= p->scale[c];
                    }
                }
                const Vec3 h = local.vector(b.head);
                for (usize r = 0; r < 3; ++r) {
                    local.m[r][3] = b.head[r] + p->location[r] - h[r];
                }
            }
            const usize parent = b.parent != 0 ? index_of(b.parent) : n;
            (*out)[k] = parent < n ? (*out)[parent] * local : local;
            done[k] = 1;
        }
    }
}

u32 part_bone(const Model& m, const Part& p) {
    const Part* cur = &p;
    for (usize guard = 0; cur && guard <= m.parts.size(); ++guard) {
        if (cur->bone != 0) {
            return cur->bone;
        }
        cur = m.find_part(cur->parent);
    }
    return 0;
}

bool part_visible(const Part& p, const Clip* c, f32 frame) {
    if (c) {
        for (const VisibleTrack& t : c->visible) {
            if (t.part != p.id) {
                continue;
            }
            bool v = t.keys.front().visible;
            for (const VisibleKey& k : t.keys) {
                if (static_cast<f32>(k.frame) <= frame + 1e-4f) {
                    v = k.visible;
                }
            }
            return v;
        }
    }
    return p.visible;
}

// ---- left and right ----

namespace {

std::string other_side(std::string_view name) {
    constexpr std::string_view kWords[6] = {"left", "right", "Left", "Right", "LEFT", "RIGHT"};
    for (usize i = 0; i < 6; ++i) {
        if (const usize at = name.find(kWords[i]); at != std::string_view::npos) {
            return std::string(name.substr(0, at)) + std::string(kWords[i ^ 1]) +
                   std::string(name.substr(at + kWords[i].size()));
        }
    }
    auto swapped = [](char c) {
        return c == 'l' ? 'r' : c == 'r' ? 'l' : c == 'L' ? 'R' : c == 'R' ? 'L' : c;
    };
    auto separator = [](char c) { return c == '.' || c == '_' || c == '-' || c == ' '; };
    std::string s(name);
    const usize n = s.size();
    for (usize i = 0; i < n; ++i) {
        const bool alone = (i == 0 || separator(s[i - 1])) && (i + 1 == n || separator(s[i + 1])) && n > 1;
        if (alone && swapped(s[i]) != s[i]) {
            s[i] = swapped(s[i]);
            return s;
        }
    }
    return s;
}

Vec3 reflected(Channel c, const Vec3& v) {
    return c == Channel::Location   ? Vec3{-v[0], v[1], v[2]}
           : c == Channel::Rotation ? Vec3{v[0], -v[1], -v[2]}
                                    : v;
}

bool wanted(const std::vector<u32>& bones, u32 id) {
    return bones.empty() || std::find(bones.begin(), bones.end(), id) != bones.end();
}

} // namespace

u32 counterpart(const Rig& rig, u32 bone) {
    const Bone* b = rig.find_bone(bone);
    const Bone* o = b ? rig.find_bone(std::string_view(other_side(b->name))) : nullptr;
    return o ? o->id : bone;
}

BonePose mirrored(const BonePose& p, u32 bone) {
    BonePose r;
    r.bone = bone;
    for (const Channel c : {Channel::Location, Channel::Rotation, Channel::Scale}) {
        r.channel(c) = reflected(c, p.channel(c));
    }
    return r;
}

Pose mirror_pose(const Rig& rig, const Pose& pose, const std::vector<u32>& bones) {
    Pose out = pose;
    for (const Bone& b : rig.bones) {
        if (wanted(bones, b.id)) {
            out.set(mirrored(pose.get(counterpart(rig, b.id)), b.id));
        }
    }
    return out;
}

Clip mirror_clip(const Rig& rig, const Clip& clip, const std::vector<u32>& bones, i32 offset) {
    Clip out = clip;
    std::erase_if(out.tracks, [&](const Track& t) { return wanted(bones, t.bone); });
    const bool looped = clip.loop == Loop::Loop && clip.length > 0;
    for (const Bone& b : rig.bones) {
        if (!wanted(bones, b.id)) {
            continue;
        }
        const u32 from = counterpart(rig, b.id);
        for (const Channel c : {Channel::Location, Channel::Rotation, Channel::Scale}) {
            const Track* src = clip.find_track(from, c);
            if (!src) {
                continue;
            }
            const i32 shift = looped ? (offset % clip.length + clip.length) % clip.length : offset;
            for (Key k : src->keys) {
                // Frame `length` of a loop is frame 0 again.
                if (looped && shift != 0 && k.frame == clip.length && src->keys.front().frame == 0) {
                    continue;
                }
                k.frame += shift;
                if (looped && shift != 0 && k.frame >= clip.length) {
                    k.frame -= clip.length;
                }
                if (k.frame < 0 || k.frame > kMaxFrame) {
                    continue;
                }
                k.value = reflected(c, k.value);
                k.in = reflected(c, k.in);
                k.out = reflected(c, k.out);
                out.set_key(b.id, c, k);
            }
            // The seam moved into the clip: close the loop where it is now.
            if (Track* t = out.find_track(b.id, c); t && looped && shift != 0) {
                Key seam;
                if (t->keys.front().frame == 0) {
                    seam = t->keys.front();
                } else {
                    seam.value =
                        reflected(c, sample(*src, static_cast<f32>(clip.length - shift), true, clip.length));
                    seam.interp =
                        t->keys.back().interp == Interp::Bezier ? Interp::Smooth : t->keys.back().interp;
                    out.set_key(b.id, c, seam);
                }
                seam.frame = clip.length;
                out.set_key(b.id, c, seam);
            }
        }
    }
    return out;
}

} // namespace vf::model

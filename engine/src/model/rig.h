#pragma once

#include "core/types.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// Skeleton and animation clips of a voxel model (phase 3 E4; ADR-049). Parts are rigid and follow
// one bone each. A bone at rest has the axes of the model, so a pose is just numbers: location in
// voxels, rotation in degrees (about X, then Y, then Z), scale. Clips key those numbers by frame.
namespace vf::model {

struct Model;
struct Part;

using Vec3 = std::array<f32, 3>;

struct Bone {
    u32 id = 0;
    std::string name;
    u32 parent = 0;     // bone id, 0 = root
    Vec3 head{};        // the joint, model coordinates (voxels)
    Vec3 tail{0, 8, 0}; // where the bone points: only shown, turns nothing
    friend bool operator==(const Bone&, const Bone&) = default;
};

enum class Channel : u8 { Location, Rotation, Scale };
const char* channel_name(Channel c);
bool parse_channel(std::string_view s, Channel* out);

// How the value moves from a key to the next one. Smooth: through the keys without overshoot;
// Bezier: with the key's own tangents (the Graph Editor's handles).
enum class Interp : u8 { Constant, Linear, Smooth, Bezier };
const char* interp_name(Interp i);
bool parse_interp(std::string_view s, Interp* out);

struct Key {
    i32 frame = 0;
    Vec3 value{};
    Interp interp = Interp::Smooth;
    Vec3 in{}, out{}; // Bezier: slope before and after the key, units per frame
    friend bool operator==(const Key&, const Key&) = default;
};

struct Track { // one channel of one bone
    u32 bone = 0;
    Channel channel = Channel::Rotation;
    std::vector<Key> keys; // by frame, frames are unique, never empty
    friend bool operator==(const Track&, const Track&) = default;
};

struct VisibleKey {
    i32 frame = 0;
    bool visible = true;
    friend bool operator==(const VisibleKey&, const VisibleKey&) = default;
};
struct VisibleTrack { // shows and hides a part: frame-by-frame voxel animation
    u32 part = 0;
    std::vector<VisibleKey> keys;
    friend bool operator==(const VisibleTrack&, const VisibleTrack&) = default;
};

struct ClipEvent { // for the game: "step", "hit"
    i32 frame = 0;
    std::string name;
    friend bool operator==(const ClipEvent&, const ClipEvent&) = default;
};

enum class Loop : u8 { Once, Loop, PingPong };
const char* loop_name(Loop l);
bool parse_loop(std::string_view s, Loop* out);

struct Clip {
    u32 id = 0;
    std::string name;
    f32 fps = 24;
    i32 length = 24; // frames 0..length; a loop shows frame 0 instead of frame `length`
    Loop loop = Loop::Loop;
    std::vector<Track> tracks;         // sorted by (bone, channel)
    std::vector<VisibleTrack> visible; // sorted by part
    std::vector<ClipEvent> events;     // sorted by (frame, name)

    Track* find_track(u32 bone, Channel c);
    const Track* find_track(u32 bone, Channel c) const;
    Track& track(u32 bone, Channel c);               // creates it in its place
    void set_key(u32 bone, Channel c, const Key& k); // replaces the key of that frame
    bool remove_key(u32 bone, Channel c, i32 frame);
    void set_visible(u32 part, VisibleKey k);
    bool remove_visible(u32 part, i32 frame);
    usize key_count() const;
    friend bool operator==(const Clip&, const Clip&) = default;
};

struct Rig {
    std::vector<Bone> bones; // in creation order; parents may come later
    u32 next_bone_id = 1;
    std::vector<Clip> clips;
    u32 next_clip_id = 1;

    Bone* find_bone(u32 id);
    const Bone* find_bone(u32 id) const;
    const Bone* find_bone(std::string_view name) const;
    Clip* find_clip(u32 id);
    const Clip* find_clip(u32 id) const;
    const Clip* find_clip(std::string_view name) const;
    bool below(u32 bone, u32 ancestor) const; // `bone` is `ancestor` or under it
    void remove_bone(u32 id);                 // children go to its parent, its tracks disappear
    void part_removed(u32 part);              // drops the visibility tracks of the part
    bool empty() const { return bones.empty() && clips.empty() && next_bone_id == 1 && next_clip_id == 1; }
    u64 hash(u64 h) const;
    usize bytes() const;
    friend bool operator==(const Rig&, const Rig&) = default;
};

constexpr usize kMaxBones = 512, kMaxClips = 512, kMaxKeys = 100'000;
constexpr i32 kMaxFrame = 1'000'000;
constexpr f32 kMinPoseScale = 0.01f, kMaxPoseScale = 100.0f;

// ---- poses ----

struct BonePose {
    u32 bone = 0;
    Vec3 location{}, rotation{}, scale{1, 1, 1};
    Vec3& channel(Channel c) {
        return c == Channel::Location ? location : c == Channel::Rotation ? rotation : scale;
    }
    const Vec3& channel(Channel c) const {
        return c == Channel::Location ? location : c == Channel::Rotation ? rotation : scale;
    }
    bool rest() const { return *this == BonePose{bone}; }
    friend bool operator==(const BonePose&, const BonePose&) = default;
};

// What the editor shows: bones out of rest (sorted by id, others are at rest).
struct Pose {
    std::vector<BonePose> bones;
    const BonePose* find(u32 bone) const;
    BonePose get(u32 bone) const;
    void set(const BonePose& p); // a pose at rest is removed
    friend bool operator==(const Pose&, const Pose&) = default;
};

// ---- left and right ----

// The bone of the other side by name: left/right, or L/R set off by . _ - or a space ("arm.L",
// "R_leg"), upper or lower case. A bone without one is its own counterpart (spine, head).
u32 counterpart(const Rig& rig, u32 bone);
BonePose mirrored(const BonePose& p, u32 bone); // reflected left to right (across x)
// Every bone of `bones` (empty: all) takes the reflected pose of its counterpart.
Pose mirror_pose(const Rig& rig, const Pose& pose, const std::vector<u32>& bones);
// The same for the keys of a clip, `offset` frames later (a loop wraps around; half its length gives
// the other leg of a walk). Visibility and events stay.
Clip mirror_clip(const Rig& rig, const Clip& clip, const std::vector<u32>& bones, i32 offset);

// p' = m * (p, 1): rows.
struct Affine {
    f32 m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    Vec3 point(const Vec3& p) const;
    Vec3 vector(const Vec3& v) const;
    bool identity() const;
};
Affine operator*(const Affine& a, const Affine& b); // b first
Affine inverse(const Affine& a);
Affine rotation_matrix(const Vec3& degrees);
// The angles of a pure rotation, of the possible ones the closest to `near`.
Vec3 rotation_angles(const Affine& r, const Vec3& near);

Vec3 sample(const Track& t, f32 frame, bool looped, i32 length);
// Frame (0..length) shown `seconds` after the start.
f32 clip_frame(const Clip& c, f64 seconds);
// Writes the keyed channels at `frame` into the pose; the other channels stay as they are.
void apply_clip(const Clip& c, f32 frame, Pose* pose);

// Between two poses: t = 0 is `a`, 1 is `b`; turns go the short way.
Pose blend_pose(const Pose& a, const Pose& b, f32 t);

// Matrices model space at rest -> posed model space, in the order of rig.bones.
void bone_matrices(const Rig& rig, const Pose& pose, std::vector<Affine>* out);
// The bone a part follows: its own, or that of the nearest parent that has one; 0: none.
u32 part_bone(const Model& m, const Part& p);
// Is the part shown at `frame` of the clip (nullptr: no clip)?
bool part_visible(const Part& p, const Clip* c, f32 frame);

} // namespace vf::model

#include "render/camera.h"

#include <algorithm>
#include <cstring>

namespace vf::render {
namespace {

constexpr f32 kPi = 3.14159265358979f;
constexpr f32 kMaxPitch = kPi * 0.5f - 0.0001f; // straight up/down still has a defined "up"

} // namespace

Vec3 OrbitCamera::forward() const {
    // yaw 0, pitch 0: looking along -Z (eye on +Z in front of the model).
    const f32 cp = std::cos(pitch), sp = std::sin(pitch);
    return {-std::sin(yaw) * cp, -sp, -std::cos(yaw) * cp};
}

Vec3 OrbitCamera::eye() const {
    return target - forward() * distance;
}

Mat4 OrbitCamera::view() const {
    // Up follows the pitch so that top/bottom views (pitch ±90°) stay defined.
    const f32 cp = std::cos(pitch), sp = std::sin(pitch);
    const Vec3 up{-std::sin(yaw) * sp, cp, -std::cos(yaw) * sp}; // -d(forward)/d(pitch)
    return look_at(eye(), target, up);
}

Mat4 OrbitCamera::projection(f32 aspect) const {
    const f32 near_z = std::max(0.01f, distance * 0.01f);
    const f32 far_z = distance * 4.0f + 8192.0f;
    if (ortho) {
        return ortho_reverse_z(distance * std::tan(fov_y * 0.5f), aspect, -far_z, far_z);
    }
    return perspective_reverse_z(fov_y, aspect, near_z, far_z);
}

void OrbitCamera::orbit(f32 dx, f32 dy) {
    constexpr f32 kRadPerPixel = 0.006f;
    yaw -= dx * kRadPerPixel;
    pitch = std::clamp(pitch + dy * kRadPerPixel, -kMaxPitch, kMaxPitch);
}

void OrbitCamera::pan(f32 dx, f32 dy, f32 height) {
    // One pixel moves the target by the world size of a pixel at the target's distance.
    const f32 world_per_pixel = 2.0f * distance * std::tan(fov_y * 0.5f) / std::max(1.0f, height);
    const Vec3 f = forward();
    const Vec3 right = normalize(cross(f, Vec3{0, 1, 0}));
    const Vec3 up = cross(right, f);
    target = target - right * (dx * world_per_pixel) + up * (dy * world_per_pixel);
}

void OrbitCamera::zoom(f32 steps) {
    distance = std::clamp(distance * std::pow(0.85f, steps), 0.5f, 100000.0f);
}

void OrbitCamera::frame(Vec3 min, Vec3 max) {
    target = (min + max) * 0.5f;
    const f32 radius = std::max(0.5f, length(max - min) * 0.5f);
    distance = radius / std::sin(fov_y * 0.5f) * 1.05f;
}

void OrbitCamera::set_view(View v, bool opposite) {
    switch (v) {
    case View::Front:
        yaw = opposite ? kPi : 0.0f;
        pitch = 0.0f;
        break;
    case View::Right:
        yaw = opposite ? -kPi * 0.5f : kPi * 0.5f;
        pitch = 0.0f;
        break;
    case View::Top:
        yaw = 0.0f;
        pitch = opposite ? -kMaxPitch : kMaxPitch;
        break;
    case View::ThreeQuarter:
        yaw = opposite ? kPi + kPi * 0.25f : kPi * 0.25f;
        pitch = 0.5236f; // 30 degrees from above
        break;
    }
}

bool OrbitCamera::parse_view(const char* name, View* out, bool* opposite) {
    struct Entry {
        const char* name;
        View view;
        bool opposite;
    };
    static constexpr Entry kViews[] = {
        {"front", View::Front, false},
        {"back", View::Front, true},
        {"right", View::Right, false},
        {"left", View::Right, true},
        {"top", View::Top, false},
        {"bottom", View::Top, true},
        {"three_quarter", View::ThreeQuarter, false},
        {"three_quarter_back", View::ThreeQuarter, true},
    };
    for (const Entry& e : kViews) {
        if (std::strcmp(e.name, name) == 0) {
            *out = e.view;
            *opposite = e.opposite;
            return true;
        }
    }
    return false;
}

} // namespace vf::render

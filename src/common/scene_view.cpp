#include "scene_view.hpp"

#include <algorithm>
#include <cmath>

namespace gd::view {

namespace {

constexpr float kPi = 3.14159265358979323846f;

math::Vec3 to_vec3(const std::array<float, 3>& a) noexcept { return {a[0], a[1], a[2]}; }

math::Vec4 lerp(const math::Vec4& a, const math::Vec4& b, float t) noexcept {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}

math::Vec3 lerp(math::Vec3 a, math::Vec3 b, float t) noexcept { return a + (b - a) * t; }

ScreenPoint clip_to_screen(const math::Vec4& clip, const Viewport& viewport) noexcept {
    const float inv_w = 1.0f / clip.w;
    return ndc_to_screen(clip.x * inv_w, clip.y * inv_w, clip.z * inv_w, viewport);
}

}  // namespace

Viewport letterbox(float window_width, float window_height, float aspect) noexcept {
    if (window_width <= 0.0f || window_height <= 0.0f || aspect <= 0.0f) return {0.0f, 0.0f, 0.0f, 0.0f};
    float width = window_width;
    float height = width / aspect;
    if (height > window_height) {
        height = window_height;
        width = height * aspect;
    }
    return {(window_width - width) * 0.5f, (window_height - height) * 0.5f, width, height};
}

ScreenPoint ndc_to_screen(float ndc_x, float ndc_y, float depth, const Viewport& viewport) noexcept {
    return {viewport.x + (ndc_x + 1.0f) * viewport.width * 0.5f,
            viewport.y + (1.0f - ndc_y) * viewport.height * 0.5f, depth};
}

std::optional<ScreenPoint> project_point(math::Vec3 world, const math::Mat4& view_projection,
                                         const Viewport& viewport) noexcept {
    const math::Vec4 clip = math::transform_point(world, view_projection);
    if (!(clip.w > 0.0f)) return std::nullopt;
    if (clip.x < -clip.w || clip.x > clip.w || clip.y < -clip.w || clip.y > clip.w) return std::nullopt;
    if (clip.z < 0.0f || clip.z > clip.w) return std::nullopt;
    return clip_to_screen(clip, viewport);
}

bool clip_to_near(math::Vec4& a, math::Vec4& b) noexcept {
    const bool a_in = a.z >= 0.0f;
    const bool b_in = b.z >= 0.0f;
    if (a_in && b_in) return true;
    if (!a_in && !b_in) return false;
    const float t = a.z / (a.z - b.z);  // where z crosses 0
    const math::Vec4 crossing = lerp(a, b, t);
    if (a_in) {
        b = crossing;
    } else {
        a = crossing;
    }
    // z = 0 implies w = near > 0 for a perspective projection; guard anyway.
    return a.w > 0.0f && b.w > 0.0f;
}

std::optional<Segment> project_segment(math::Vec3 a, math::Vec3 b, const math::Mat4& view_projection,
                                       const Viewport& viewport) noexcept {
    math::Vec4 ca = math::transform_point(a, view_projection);
    math::Vec4 cb = math::transform_point(b, view_projection);
    if (!clip_to_near(ca, cb)) return std::nullopt;
    const ScreenPoint pa = clip_to_screen(ca, viewport);
    const ScreenPoint pb = clip_to_screen(cb, viewport);
    return Segment{pa.x, pa.y, pb.x, pb.y};
}

std::array<math::Vec3, 8> box_corners(math::Vec3 center, math::Vec3 dimensions) noexcept {
    const math::Vec3 h = dimensions * 0.5f;
    std::array<math::Vec3, 8> corners{};
    for (int i = 0; i < 8; ++i) {
        corners[static_cast<std::size_t>(i)] = {center.x + ((i & 1) ? h.x : -h.x), center.y + ((i & 2) ? h.y : -h.y),
                                                center.z + ((i & 4) ? h.z : -h.z)};
    }
    return corners;
}

std::optional<Rect> project_box(math::Vec3 center, math::Vec3 dimensions, const math::Mat4& view_projection,
                                const Viewport& viewport) noexcept {
    std::array<math::Vec4, 8> clip{};
    const auto corners = box_corners(center, dimensions);
    for (std::size_t i = 0; i < 8; ++i) clip[i] = math::transform_point(corners[i], view_projection);

    bool any = false;
    Rect bounds{};
    const auto include = [&](const math::Vec4& c) {
        const ScreenPoint p = clip_to_screen(c, viewport);
        if (!any) {
            bounds = {p.x, p.y, p.x, p.y};
            any = true;
        } else {
            bounds.left = std::min(bounds.left, p.x);
            bounds.top = std::min(bounds.top, p.y);
            bounds.right = std::max(bounds.right, p.x);
            bounds.bottom = std::max(bounds.bottom, p.y);
        }
    };
    for (const auto& edge : kBoxEdges) {
        math::Vec4 a = clip[static_cast<std::size_t>(edge[0])];
        math::Vec4 b = clip[static_cast<std::size_t>(edge[1])];
        if (!clip_to_near(a, b)) continue;
        include(a);
        include(b);
    }
    if (!any) return std::nullopt;

    Rect visible{std::max(bounds.left, viewport.x), std::max(bounds.top, viewport.y),
                 std::min(bounds.right, viewport.x + viewport.width), std::min(bounds.bottom, viewport.y + viewport.height)};
    if (!(visible.right > visible.left) || !(visible.bottom > visible.top)) return std::nullopt;
    return visible;
}

float lerp_angle(float from, float to, float t) noexcept {
    float delta = std::fmod(to - from, 2.0f * kPi);
    if (delta > kPi) delta -= 2.0f * kPi;
    if (delta < -kPi) delta += 2.0f * kPi;
    float result = from + delta * t;
    if (result > kPi) result -= 2.0f * kPi;
    if (result < -kPi) result += 2.0f * kPi;
    return result;
}

float interpolation_alpha(std::uint64_t previous_ticks, std::uint64_t latest_ticks,
                          double seconds_since_latest) noexcept {
    if (latest_ticks <= previous_ticks) return 1.0f;
    const double span = static_cast<double>(latest_ticks - previous_ticks);
    const double elapsed_ticks = std::max(0.0, seconds_since_latest) * 60.0;
    return static_cast<float>(std::clamp(elapsed_ticks / span, 0.0, 1.0));
}

RenderFrame interpolate(const telemetry::Snapshot* previous, const telemetry::Snapshot& latest, float alpha) {
    alpha = std::clamp(alpha, 0.0f, 1.0f);
    const telemetry::Snapshot& prev = previous != nullptr ? *previous : latest;

    RenderFrame frame;
    frame.ticks = latest.ticks;
    frame.alpha = alpha;
    frame.aspect = static_cast<float>(latest.viewport_width) / static_cast<float>(latest.viewport_height);
    frame.camera_position = lerp(to_vec3(prev.camera_position), to_vec3(latest.camera_position), alpha);
    frame.camera_yaw = lerp_angle(prev.camera_yaw, latest.camera_yaw, alpha);
    frame.camera_pitch = prev.camera_pitch + (latest.camera_pitch - prev.camera_pitch) * alpha;
    frame.view = math::look_to_lh(frame.camera_position,
                                  math::forward_from_yaw_pitch(frame.camera_yaw, frame.camera_pitch), {0.0f, 1.0f, 0.0f});
    frame.projection = latest.projection;
    frame.view_projection = math::multiply(frame.view, frame.projection);

    frame.entities.reserve(latest.entities.size());
    for (std::size_t i = 0; i < latest.entities.size(); ++i) {
        const telemetry::Entity& now = latest.entities[i];
        const telemetry::Entity* before = nullptr;
        if (i < prev.entities.size() && prev.entities[i].id == now.id) {
            before = &prev.entities[i];  // common case: same order
        } else {
            for (const auto& candidate : prev.entities) {
                if (candidate.id == now.id) {
                    before = &candidate;
                    break;
                }
            }
        }
        if (before == nullptr) before = &now;

        RenderEntity e;
        e.id = now.id;
        e.team = now.team;
        e.name = now.name;
        e.max_health = now.max_health;
        e.health = std::clamp(before->health + (now.health - before->health) * alpha, 0.0f, now.max_health);
        e.center = lerp(to_vec3(before->center), to_vec3(now.center), alpha);
        e.dimensions = to_vec3(now.dimensions);
        e.distance = math::length(e.center - frame.camera_position);
        frame.entities.push_back(std::move(e));
    }
    std::stable_sort(frame.entities.begin(), frame.entities.end(),
                     [](const RenderEntity& a, const RenderEntity& b) { return a.distance > b.distance; });
    return frame;
}

}  // namespace gd::view

#ifndef GD_COMMON_SCENE_VIEW_HPP
#define GD_COMMON_SCENE_VIEW_HPP

// Portable projection, clipping, and interpolation for the viewer's
// simulation viewport (ARCHITECTURE.md section 6). No rendering API here, so
// every rule is unit-testable.
//
// Screen space: origin at the viewport's top-left, +x right, +y down, in the
// same units as the Viewport (DIPs in the viewer).

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "sim_math.hpp"
#include "telemetry_codec.hpp"

namespace gd::view {

struct Viewport {
    float x = 0.0f;
    float y = 0.0f;
    float width = 1.0f;
    float height = 1.0f;
};

struct Rect {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
    [[nodiscard]] float width() const noexcept { return right - left; }
    [[nodiscard]] float height() const noexcept { return bottom - top; }
};

struct ScreenPoint {
    float x = 0.0f;
    float y = 0.0f;
    float depth = 0.0f;  // 0 at the near plane, 1 at the far plane
};

struct Segment {
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
};

// Largest rectangle of the given aspect (width / height) centred in the window.
[[nodiscard]] Viewport letterbox(float window_width, float window_height, float aspect) noexcept;

// NDC (x, y in -1..1, +y up) to viewport coordinates (+y down).
[[nodiscard]] ScreenPoint ndc_to_screen(float ndc_x, float ndc_y, float depth, const Viewport& viewport) noexcept;

// Visible only if w > 0 and the point lies inside the clip volume
// (-w <= x, y <= w, 0 <= z <= w).
[[nodiscard]] std::optional<ScreenPoint> project_point(math::Vec3 world, const math::Mat4& view_projection,
                                                       const Viewport& viewport) noexcept;

// Clips a clip-space segment to the near plane (z >= 0). False if the whole
// segment is behind it. After clipping, both points have w > 0.
[[nodiscard]] bool clip_to_near(math::Vec4& a, math::Vec4& b) noexcept;

// World segment -> screen segment, near-plane clipped. The result may extend
// past the viewport; the renderer clips to the viewport rectangle.
[[nodiscard]] std::optional<Segment> project_segment(math::Vec3 a, math::Vec3 b, const math::Mat4& view_projection,
                                                     const Viewport& viewport) noexcept;

// Corner order used by box_corners / kBoxEdges: bit 0 = +x, bit 1 = +y, bit 2 = +z.
[[nodiscard]] std::array<math::Vec3, 8> box_corners(math::Vec3 center, math::Vec3 dimensions) noexcept;
inline constexpr std::array<std::array<int, 2>, 12> kBoxEdges{{
    {0, 1}, {2, 3}, {4, 5}, {6, 7},  // along x
    {0, 2}, {1, 3}, {4, 6}, {5, 7},  // along y
    {0, 4}, {1, 5}, {2, 6}, {3, 7},  // along z
}};

// Screen rectangle enclosing an axis-aligned 3D box. Every box edge is
// clipped to the near plane before its endpoints are projected, so boxes
// that cross the camera plane still get a correct, finite rectangle. The
// result is intersected with the viewport; empty or fully hidden -> nullopt.
[[nodiscard]] std::optional<Rect> project_box(math::Vec3 center, math::Vec3 dimensions,
                                              const math::Mat4& view_projection, const Viewport& viewport) noexcept;

// ---------------------------------------------------------------- frames

struct RenderEntity {
    std::uint32_t id = 0;
    std::uint16_t team = 0;
    std::string name;
    float health = 0.0f;
    float max_health = 1.0f;
    math::Vec3 center;
    math::Vec3 dimensions;
    float distance = 0.0f;  // from the camera
};

struct RenderFrame {
    std::uint64_t ticks = 0;  // latest snapshot's tick
    float alpha = 1.0f;       // 0 = previous snapshot, 1 = latest
    float aspect = 16.0f / 9.0f;
    math::Vec3 camera_position;
    float camera_yaw = 0.0f;
    float camera_pitch = 0.0f;
    math::Mat4 view{};
    math::Mat4 projection{};
    math::Mat4 view_projection{};
    std::vector<RenderEntity> entities;  // sorted far to near
};

// Shortest-path angle interpolation (radians).
[[nodiscard]] float lerp_angle(float from, float to, float t) noexcept;

// How far between `previous` and `latest` to render, given the time since
// `latest` arrived: rendering runs one snapshot interval behind so it always
// interpolates between two real snapshots. Clamped to 0..1.
[[nodiscard]] float interpolation_alpha(std::uint64_t previous_ticks, std::uint64_t latest_ticks,
                                        double seconds_since_latest) noexcept;

// Blends camera pose and entity centres/health (matched by id) and rebuilds
// the view matrix; the projection comes from `latest`. Entities missing from
// `previous` use their latest state. `previous` may be null.
[[nodiscard]] RenderFrame interpolate(const telemetry::Snapshot* previous, const telemetry::Snapshot& latest,
                                      float alpha);

}  // namespace gd::view

#endif

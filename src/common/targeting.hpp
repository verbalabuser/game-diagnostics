#ifndef GD_COMMON_TARGETING_HPP
#define GD_COMMON_TARGETING_HPP

// Portable target selection and reticle smoothing (ARCHITECTURE.md section 6).
// Operates only on the viewer's interpolated frame of the lab simulation and
// produces a virtual reticle position in NDC for drawing. It generates no OS
// input of any kind.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "scene_view.hpp"
#include "sim_math.hpp"

namespace gd::target {

struct Config {
    float half_angle = 0.2617994f;  // radians (15 degrees) around the view axis
    float max_distance = 150.0f;    // world units
    std::uint16_t team = 0;         // 0 = any team, otherwise only this team
    float smoothing_lambda = 8.0f;  // 1/s; larger converges faster
};

struct Candidate {
    std::uint32_t id = 0;
    float angle = 0.0f;     // radians between view axis and direction to the entity
    float distance = 0.0f;  // world units from the camera
    math::Vec3 aim_point;   // entity centre
};

struct Selection {
    std::vector<Candidate> candidates;  // inside the cone, best first
    std::optional<Candidate> target;    // candidates.front(), if any
};

// Angle in radians (0..pi) between `forward` and the direction eye -> point.
// A point at the eye has no direction and reports pi (never selected).
[[nodiscard]] float angular_offset(math::Vec3 eye, math::Vec3 forward, math::Vec3 point) noexcept;

// Candidates are entities with angle <= half_angle, distance <= max_distance,
// and a matching team. Order: smallest angle, then nearest, then lowest id
// (angles within 1e-6 rad and distances within 1e-4 count as equal), so the
// result is stable and deterministic.
[[nodiscard]] Selection select(const view::RenderFrame& frame, const Config& config);

// Exponential smoothing factor for a time step: 1 - exp(-lambda * dt).
// Frame-rate independent: two steps of dt/2 equal one step of dt.
[[nodiscard]] float smoothing_alpha(float lambda, float dt_seconds) noexcept;

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

// Virtual reticle in NDC (x, y in -1..1, +y up; 0,0 is the screen centre).
// Moves toward the target's projected position, or back to the centre when
// there is no visible target. Keeps a bounded trail for debug drawing.
class ReticleSmoother {
public:
    static constexpr std::size_t kTrailLength = 90;

    void update(std::optional<Vec2> goal_ndc, float lambda, float dt_seconds);
    [[nodiscard]] Vec2 position() const noexcept { return position_; }
    // Oldest first.
    [[nodiscard]] std::vector<Vec2> trail() const;
    void reset() noexcept;

private:
    Vec2 position_{};
    Vec2 trail_[kTrailLength]{};
    std::size_t trail_head_ = 0;
    std::size_t trail_size_ = 0;
};

// Projects a world point to NDC; nullopt when behind the camera or outside the
// clip volume.
[[nodiscard]] std::optional<Vec2> to_ndc(math::Vec3 world, const math::Mat4& view_projection) noexcept;

}  // namespace gd::target

#endif

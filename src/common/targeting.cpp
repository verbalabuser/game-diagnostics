#include "targeting.hpp"

#include <algorithm>
#include <cmath>

namespace gd::target {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kAngleEpsilon = 1e-6f;
constexpr float kDistanceEpsilon = 1e-4f;

bool better(const Candidate& a, const Candidate& b) noexcept {
    if (std::fabs(a.angle - b.angle) > kAngleEpsilon) return a.angle < b.angle;
    if (std::fabs(a.distance - b.distance) > kDistanceEpsilon) return a.distance < b.distance;
    return a.id < b.id;
}

}  // namespace

float angular_offset(math::Vec3 eye, math::Vec3 forward, math::Vec3 point) noexcept {
    const math::Vec3 to_point = point - eye;
    const float to_length = math::length(to_point);
    const float forward_length = math::length(forward);
    if (!(to_length > 1e-6f) || !(forward_length > 1e-6f)) return kPi;
    const float cosine = math::dot(to_point, forward) / (to_length * forward_length);
    return std::acos(std::clamp(cosine, -1.0f, 1.0f));
}

Selection select(const view::RenderFrame& frame, const Config& config) {
    Selection selection;
    const math::Vec3 forward = math::forward_from_yaw_pitch(frame.camera_yaw, frame.camera_pitch);
    for (const view::RenderEntity& e : frame.entities) {
        if (config.team != 0 && e.team != config.team) continue;
        const float distance = math::length(e.center - frame.camera_position);
        if (!(distance > 1e-6f) || distance > config.max_distance) continue;
        const float angle = angular_offset(frame.camera_position, forward, e.center);
        if (angle > config.half_angle) continue;
        selection.candidates.push_back({e.id, angle, distance, e.center});
    }
    std::sort(selection.candidates.begin(), selection.candidates.end(), better);
    if (!selection.candidates.empty()) selection.target = selection.candidates.front();
    return selection;
}

float smoothing_alpha(float lambda, float dt_seconds) noexcept {
    if (!(lambda > 0.0f) || !(dt_seconds > 0.0f)) return 0.0f;
    return 1.0f - std::exp(-lambda * dt_seconds);
}

void ReticleSmoother::update(std::optional<Vec2> goal_ndc, float lambda, float dt_seconds) {
    const Vec2 goal = goal_ndc.value_or(Vec2{});
    const float alpha = smoothing_alpha(lambda, dt_seconds);
    position_.x += (goal.x - position_.x) * alpha;
    position_.y += (goal.y - position_.y) * alpha;

    trail_[trail_head_] = position_;
    trail_head_ = (trail_head_ + 1) % kTrailLength;
    trail_size_ = std::min(trail_size_ + 1, kTrailLength);
}

std::vector<Vec2> ReticleSmoother::trail() const {
    std::vector<Vec2> points;
    points.reserve(trail_size_);
    const std::size_t start = (trail_head_ + kTrailLength - trail_size_) % kTrailLength;
    for (std::size_t i = 0; i < trail_size_; ++i) points.push_back(trail_[(start + i) % kTrailLength]);
    return points;
}

void ReticleSmoother::reset() noexcept {
    position_ = {};
    trail_head_ = 0;
    trail_size_ = 0;
}

std::optional<Vec2> to_ndc(math::Vec3 world, const math::Mat4& view_projection) noexcept {
    const math::Vec4 clip = math::transform_point(world, view_projection);
    if (!(clip.w > 0.0f)) return std::nullopt;
    if (clip.x < -clip.w || clip.x > clip.w || clip.y < -clip.w || clip.y > clip.w) return std::nullopt;
    if (clip.z < 0.0f || clip.z > clip.w) return std::nullopt;
    return Vec2{clip.x / clip.w, clip.y / clip.w};
}

}  // namespace gd::target

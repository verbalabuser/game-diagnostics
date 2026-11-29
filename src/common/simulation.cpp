#include "simulation.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gd::sim {

namespace {

constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kCameraRadius = 70.0f;
constexpr float kCameraHeight = 35.0f;
constexpr float kCameraAngularSpeed = 0.10f;  // radians per second

// SplitMix64: small, fast, and fully specified, so runs are reproducible.
class SplitMix64 {
public:
    explicit SplitMix64(std::uint64_t seed) noexcept : state_(seed) {}
    std::uint64_t next() noexcept {
        std::uint64_t z = (state_ += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    // Uniform in [lo, hi), 24 bits of precision.
    float uniform(float lo, float hi) noexcept {
        const float unit = static_cast<float>(next() >> 40) * (1.0f / 16777216.0f);
        return lo + (hi - lo) * unit;
    }

private:
    std::uint64_t state_;
};

}  // namespace

Simulation::Simulation(const Config& config) : config_(config) {
    config_.entity_count = std::min<std::uint32_t>(config_.entity_count, GD_TELEMETRY_MAX_ENTITIES);
    SplitMix64 rng(config_.seed);
    const float half = config_.arena_half_extent;

    entities_.reserve(config_.entity_count);
    for (std::uint32_t i = 0; i < config_.entity_count; ++i) {
        EntityState e;
        e.id = i + 1;
        e.team = static_cast<std::uint16_t>(i % 2 + 1);
        char name[GD_TELEMETRY_NAME_BYTES + 1];
        std::snprintf(name, sizeof(name), "%s-%03u", e.team == 1 ? "Red" : "Blue", static_cast<unsigned>(e.id));
        e.name = name;
        e.dimensions = {rng.uniform(0.8f, 1.2f), rng.uniform(1.6f, 2.0f), rng.uniform(0.8f, 1.2f)};
        e.center = {rng.uniform(-half * 0.9f, half * 0.9f), e.dimensions.y * 0.5f,
                    rng.uniform(-half * 0.9f, half * 0.9f)};
        const float heading = rng.uniform(0.0f, kTwoPi);
        const float speed = rng.uniform(1.0f, 4.0f);
        e.velocity = {std::sin(heading) * speed, 0.0f, std::cos(heading) * speed};
        e.max_health = 100.0f;
        e.health_phase = rng.uniform(0.0f, kTwoPi);
        e.health_rate = rng.uniform(0.2f, 0.8f);
        e.health = e.max_health;
        entities_.push_back(std::move(e));
    }
    update_camera();
}

void Simulation::step() {
    ++ticks_;
    const float t = static_cast<float>(static_cast<double>(ticks_) / kTicksPerSecond);
    const float half = config_.arena_half_extent;

    for (EntityState& e : entities_) {
        e.center = e.center + e.velocity * kTickSeconds;

        const float limit_x = half - e.dimensions.x * 0.5f;
        const float limit_z = half - e.dimensions.z * 0.5f;
        if (e.center.x > limit_x || e.center.x < -limit_x) {
            e.center.x = std::clamp(e.center.x, -limit_x, limit_x);
            e.velocity.x = -e.velocity.x;
        }
        if (e.center.z > limit_z || e.center.z < -limit_z) {
            e.center.z = std::clamp(e.center.z, -limit_z, limit_z);
            e.velocity.z = -e.velocity.z;
        }

        // Bounded, smooth health cycle in [0.10, 1.00] * max.
        const float wave = std::sin(e.health_phase + t * e.health_rate);
        e.health = std::clamp(e.max_health * (0.55f + 0.45f * wave), 0.0f, e.max_health);
    }
    update_camera();
}

void Simulation::update_camera() noexcept {
    const float t = static_cast<float>(static_cast<double>(ticks_) / kTicksPerSecond);
    const float angle = t * kCameraAngularSpeed;
    camera_.position = {std::cos(angle) * kCameraRadius, kCameraHeight, std::sin(angle) * kCameraRadius};
    // Aim at the arena centre.
    camera_.yaw = std::atan2(-camera_.position.x, -camera_.position.z);
    camera_.pitch = -std::atan2(kCameraHeight, kCameraRadius);
}

telemetry::Snapshot Simulation::snapshot(std::uint64_t sequence) const {
    telemetry::Snapshot s;
    s.sequence = sequence;
    s.ticks = ticks_;
    s.viewport_width = config_.viewport_width;
    s.viewport_height = config_.viewport_height;
    s.camera_position = {camera_.position.x, camera_.position.y, camera_.position.z};
    s.camera_yaw = camera_.yaw;
    s.camera_pitch = camera_.pitch;
    s.fov_y = camera_.fov_y;
    s.near_z = camera_.near_z;
    s.far_z = camera_.far_z;

    const math::Vec3 forward = math::forward_from_yaw_pitch(camera_.yaw, camera_.pitch);
    s.view = math::look_to_lh(camera_.position, forward, {0.0f, 1.0f, 0.0f});
    const float aspect = static_cast<float>(config_.viewport_width) / static_cast<float>(config_.viewport_height);
    s.projection = math::perspective_fov_lh(camera_.fov_y, aspect, camera_.near_z, camera_.far_z);

    s.entities.reserve(entities_.size());
    for (const EntityState& e : entities_) {
        telemetry::Entity w;
        w.id = e.id;
        w.team = e.team;
        w.name = e.name;
        w.health = e.health;
        w.max_health = e.max_health;
        w.center = {e.center.x, e.center.y, e.center.z};
        w.dimensions = {e.dimensions.x, e.dimensions.y, e.dimensions.z};
        w.velocity = {e.velocity.x, e.velocity.y, e.velocity.z};
        s.entities.push_back(std::move(w));
    }
    return s;
}

std::uint64_t Simulation::checksum() const {
    std::vector<std::uint8_t> bytes;
    telemetry::encode_snapshot(snapshot(0), bytes);
    return telemetry::fnv1a(bytes);
}

}  // namespace gd::sim

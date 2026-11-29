#ifndef GD_COMMON_SIMULATION_HPP
#define GD_COMMON_SIMULATION_HPP

// Deterministic fixed-step simulation owned by SimHost. Same seed, same
// configuration, and same number of steps produce bit-identical snapshots
// (within one build). Portable: no OS calls, no wall-clock time.

#include <cstdint>
#include <string>
#include <vector>

#include "sim_math.hpp"
#include "telemetry_codec.hpp"

namespace gd::sim {

inline constexpr int kTicksPerSecond = 60;
inline constexpr float kTickSeconds = 1.0f / static_cast<float>(kTicksPerSecond);

struct Config {
    std::uint64_t seed = 1;
    std::uint32_t entity_count = 64;  // 0..GD_TELEMETRY_MAX_ENTITIES
    float arena_half_extent = 50.0f;  // entities stay inside |x|, |z| <= this
    std::uint32_t viewport_width = 1920;
    std::uint32_t viewport_height = 1080;
};

struct EntityState {
    std::uint32_t id = 0;
    std::uint16_t team = 0;
    std::string name;
    float max_health = 100.0f;
    float health = 100.0f;
    math::Vec3 center;
    math::Vec3 dimensions;
    math::Vec3 velocity;
    float health_phase = 0.0f;
    float health_rate = 0.0f;
};

struct CameraState {
    math::Vec3 position;
    float yaw = 0.0f;
    float pitch = 0.0f;
    float fov_y = 1.2217305f;  // 70 degrees
    float near_z = 0.1f;
    float far_z = 500.0f;
};

class Simulation {
public:
    explicit Simulation(const Config& config);

    void step();  // advance exactly one fixed tick

    [[nodiscard]] std::uint64_t ticks() const noexcept { return ticks_; }
    [[nodiscard]] const Config& config() const noexcept { return config_; }
    [[nodiscard]] const std::vector<EntityState>& entities() const noexcept { return entities_; }
    [[nodiscard]] const CameraState& camera() const noexcept { return camera_; }

    // Wire-ready snapshot with view and projection matrices for the camera.
    [[nodiscard]] telemetry::Snapshot snapshot(std::uint64_t sequence) const;

    // FNV-1a of the encoded snapshot (sequence 0): a determinism fingerprint.
    [[nodiscard]] std::uint64_t checksum() const;

private:
    void update_camera() noexcept;

    Config config_;
    std::uint64_t ticks_ = 0;
    std::vector<EntityState> entities_;
    CameraState camera_;
};

}  // namespace gd::sim

#endif

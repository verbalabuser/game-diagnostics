#ifndef GD_COMMON_SIM_MATH_HPP
#define GD_COMMON_SIM_MATH_HPP

// Small deterministic math library shared by the simulator and viewer.
// Convention (ARCHITECTURE.md section 6): left-handed world, +X right, +Y up,
// +Z forward; row-major matrices multiplied by row vectors on the left
// (clip = world * view * projection); D3D-style depth range 0..1.

#include <array>
#include <cmath>

namespace gd::math {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

using Mat4 = std::array<float, 16>;  // m[row * 4 + column]

constexpr Vec3 operator+(Vec3 a, Vec3 b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr Vec3 operator-(Vec3 a, Vec3 b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr Vec3 operator*(Vec3 a, float s) noexcept { return {a.x * s, a.y * s, a.z * s}; }
constexpr float dot(Vec3 a, Vec3 b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
constexpr Vec3 cross(Vec3 a, Vec3 b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length(Vec3 v) noexcept { return std::sqrt(dot(v, v)); }
inline Vec3 normalize(Vec3 v) noexcept {
    const float len = length(v);
    return len > 0.0f ? v * (1.0f / len) : Vec3{};
}

constexpr Mat4 identity() noexcept { return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; }

// yaw about +Y (0 looks along +Z, positive turns toward +X); positive pitch looks up.
inline Vec3 forward_from_yaw_pitch(float yaw, float pitch) noexcept {
    const float cp = std::cos(pitch);
    return {std::sin(yaw) * cp, std::sin(pitch), std::cos(yaw) * cp};
}

// View matrix for an eye looking along `forward`.
inline Mat4 look_to_lh(Vec3 eye, Vec3 forward, Vec3 up) noexcept {
    const Vec3 z = normalize(forward);
    const Vec3 x = normalize(cross(up, z));
    const Vec3 y = cross(z, x);
    return {x.x, y.x, z.x, 0.0f,
            x.y, y.y, z.y, 0.0f,
            x.z, y.z, z.z, 0.0f,
            -dot(x, eye), -dot(y, eye), -dot(z, eye), 1.0f};
}

// Perspective projection, vertical field of view in radians, depth 0..1.
inline Mat4 perspective_fov_lh(float fov_y, float aspect, float near_z, float far_z) noexcept {
    const float y_scale = 1.0f / std::tan(fov_y * 0.5f);
    const float x_scale = y_scale / aspect;
    const float range = far_z / (far_z - near_z);
    return {x_scale, 0.0f, 0.0f, 0.0f,
            0.0f, y_scale, 0.0f, 0.0f,
            0.0f, 0.0f, range, 1.0f,
            0.0f, 0.0f, -near_z * range, 0.0f};
}

constexpr Mat4 multiply(const Mat4& a, const Mat4& b) noexcept {
    Mat4 r{};
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) sum += a[row * 4 + k] * b[k * 4 + col];
            r[row * 4 + col] = sum;
        }
    }
    return r;
}

// Row vector (p, 1) times m.
constexpr Vec4 transform_point(Vec3 p, const Mat4& m) noexcept {
    return {p.x * m[0] + p.y * m[4] + p.z * m[8] + m[12],
            p.x * m[1] + p.y * m[5] + p.z * m[9] + m[13],
            p.x * m[2] + p.y * m[6] + p.z * m[10] + m[14],
            p.x * m[3] + p.y * m[7] + p.z * m[11] + m[15]};
}

}  // namespace gd::math

#endif

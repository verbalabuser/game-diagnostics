#ifndef GD_COMMON_TELEMETRY_CODEC_HPP
#define GD_COMMON_TELEMETRY_CODEC_HPP

// Portable encode/decode and validation for the telemetry wire contract in
// gd_telemetry_protocol.h. Decoding never trusts a length or count before
// checking it against the actual byte span.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "gd_telemetry_protocol.h"

namespace gd::telemetry {

struct Entity {
    std::uint32_t id = 0;
    std::uint16_t team = 0;
    std::string name;  // UTF-8, at most GD_TELEMETRY_NAME_BYTES bytes
    float health = 0.0f;
    float max_health = 1.0f;
    std::array<float, 3> center{};
    std::array<float, 3> dimensions{1.0f, 1.0f, 1.0f};
    std::array<float, 3> velocity{};
};

struct Snapshot {
    std::uint64_t sequence = 0;
    std::uint64_t ticks = 0;
    std::uint32_t viewport_width = 1;
    std::uint32_t viewport_height = 1;
    std::array<float, 3> camera_position{};
    float camera_yaw = 0.0f;
    float camera_pitch = 0.0f;
    float fov_y = 1.0f;
    float near_z = 0.1f;
    float far_z = 100.0f;
    std::array<float, 16> view{};
    std::array<float, 16> projection{};
    std::vector<Entity> entities;
};

struct Hello {
    std::uint32_t max_entities = GD_TELEMETRY_MAX_ENTITIES;
    std::uint32_t status = GD_TELEMETRY_HELLO_OK;
};

enum class DecodeError {
    ok,
    truncated,          // fewer bytes than a header or than payload_bytes claims
    too_large,          // above GD_TELEMETRY_MAX_MESSAGE_BYTES
    bad_magic,
    version_mismatch,   // header parsed; major version differs
    bad_type,           // unknown or unexpected message type
    bad_length,         // payload_bytes inconsistent with the type or entity count
    too_many_entities,  // above the negotiated maximum
    bad_name,           // too long, invalid UTF-8, or control characters
    non_finite,         // NaN or infinity anywhere
    bad_value,          // out-of-range viewport, camera, health, or dimensions
    duplicate_id,
    bad_reserved,       // a reserved field is not zero
};

[[nodiscard]] const char* to_string(DecodeError error) noexcept;
[[nodiscard]] bool is_valid_utf8_name(std::span<const char> bytes) noexcept;

// Encoders overwrite `out` and reuse its capacity.
void encode_hello(std::uint32_t message_type, std::uint64_t sequence, const Hello& hello, std::vector<std::uint8_t>& out,
                  std::uint16_t version_major = GD_TELEMETRY_VERSION_MAJOR);
// Uses snapshot.sequence and snapshot.ticks for the header. Names longer
// than GD_TELEMETRY_NAME_BYTES are truncated at a UTF-8 boundary.
void encode_snapshot(const Snapshot& snapshot, std::vector<std::uint8_t>& out);

// Validates size, magic, major version, type range, and payload length
// against the span. `header` is filled whenever at least a header's worth
// of bytes is present, even if a later check fails (e.g. version_mismatch).
[[nodiscard]] DecodeError decode_header(std::span<const std::uint8_t> message, gd_telemetry_header& header) noexcept;

[[nodiscard]] DecodeError decode_hello(std::span<const std::uint8_t> message, std::uint32_t expected_type,
                                       gd_telemetry_header& header, Hello& hello) noexcept;

// `out` is only modified on success.
[[nodiscard]] DecodeError decode_snapshot(std::span<const std::uint8_t> message, std::uint32_t max_entities,
                                          Snapshot& out);

// 64-bit FNV-1a, used for determinism checks.
[[nodiscard]] std::uint64_t fnv1a(std::span<const std::uint8_t> bytes) noexcept;

}  // namespace gd::telemetry

#endif

#include "telemetry_codec.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

static_assert(std::endian::native == std::endian::little, "the wire format is little-endian");

namespace gd::telemetry {

namespace {

constexpr std::size_t kHeaderBytes = sizeof(gd_telemetry_header);
constexpr std::size_t kSnapshotBytes = sizeof(gd_telemetry_snapshot);
constexpr std::size_t kEntityBytes = sizeof(gd_telemetry_entity);
constexpr float kPi = 3.14159265358979323846f;

template <typename T>
T read_at(std::span<const std::uint8_t> bytes, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, bytes.data() + offset, sizeof(T));
    return value;
}

template <typename T>
void append(std::vector<std::uint8_t>& out, const T& value) {
    const auto* begin = reinterpret_cast<const std::uint8_t*>(&value);
    out.insert(out.end(), begin, begin + sizeof(T));
}

gd_telemetry_header make_header(std::uint32_t type, std::uint64_t sequence, std::uint64_t ticks,
                                std::size_t payload_bytes, std::uint16_t major) {
    gd_telemetry_header header{};
    header.magic = GD_TELEMETRY_MAGIC;
    header.version_major = major;
    header.version_minor = static_cast<std::uint16_t>(GD_TELEMETRY_VERSION_MINOR);
    header.message_type = type;
    header.payload_bytes = static_cast<std::uint32_t>(payload_bytes);
    header.sequence = sequence;
    header.simulation_ticks = ticks;
    return header;
}

bool all_finite(const float* values, std::size_t count) noexcept {
    return std::all_of(values, values + count, [](float v) { return std::isfinite(v); });
}

// Longest prefix of `name` that fits and does not split a UTF-8 sequence.
std::size_t utf8_prefix(const std::string& name, std::size_t limit) noexcept {
    std::size_t length = std::min(name.size(), limit);
    while (length > 0 && length < name.size() &&
           (static_cast<unsigned char>(name[length]) & 0xC0u) == 0x80u) {
        --length;
    }
    return length;
}

}  // namespace

const char* to_string(DecodeError error) noexcept {
    switch (error) {
    case DecodeError::ok: return "ok";
    case DecodeError::truncated: return "truncated message";
    case DecodeError::too_large: return "message too large";
    case DecodeError::bad_magic: return "bad magic";
    case DecodeError::version_mismatch: return "protocol version mismatch";
    case DecodeError::bad_type: return "unexpected message type";
    case DecodeError::bad_length: return "inconsistent payload length";
    case DecodeError::too_many_entities: return "too many entities";
    case DecodeError::bad_name: return "invalid entity name";
    case DecodeError::non_finite: return "non-finite value";
    case DecodeError::bad_value: return "value out of range";
    case DecodeError::duplicate_id: return "duplicate entity id";
    case DecodeError::bad_reserved: return "reserved field not zero";
    }
    return "unknown error";
}

bool is_valid_utf8_name(std::span<const char> bytes) noexcept {
    std::size_t i = 0;
    while (i < bytes.size()) {
        const auto lead = static_cast<unsigned char>(bytes[i]);
        if (lead < 0x20u || lead == 0x7Fu) return false;  // C0 controls (incl. NUL) and DEL
        std::size_t extra = 0;
        std::uint32_t code_point = 0;
        if (lead < 0x80u) {
            ++i;
            continue;
        } else if ((lead & 0xE0u) == 0xC0u) {
            extra = 1;
            code_point = lead & 0x1Fu;
        } else if ((lead & 0xF0u) == 0xE0u) {
            extra = 2;
            code_point = lead & 0x0Fu;
        } else if ((lead & 0xF8u) == 0xF0u) {
            extra = 3;
            code_point = lead & 0x07u;
        } else {
            return false;
        }
        if (i + extra >= bytes.size()) return false;  // sequence runs past the end
        for (std::size_t k = 1; k <= extra; ++k) {
            const auto next = static_cast<unsigned char>(bytes[i + k]);
            if ((next & 0xC0u) != 0x80u) return false;
            code_point = (code_point << 6) | (next & 0x3Fu);
        }
        constexpr std::uint32_t minimum[] = {0, 0x80, 0x800, 0x10000};
        if (code_point < minimum[extra]) return false;                    // overlong
        if (code_point > 0x10FFFFu) return false;                         // out of range
        if (code_point >= 0xD800u && code_point <= 0xDFFFu) return false;  // surrogate
        if (code_point >= 0x80u && code_point <= 0x9Fu) return false;     // C1 controls
        i += extra + 1;
    }
    return true;
}

void encode_hello(std::uint32_t message_type, std::uint64_t sequence, const Hello& hello,
                  std::vector<std::uint8_t>& out, std::uint16_t version_major) {
    out.clear();
    append(out, make_header(message_type, sequence, 0, sizeof(gd_telemetry_hello), version_major));
    gd_telemetry_hello wire{};
    wire.max_entities = hello.max_entities;
    wire.status = hello.status;
    append(out, wire);
}

void encode_snapshot(const Snapshot& snapshot, std::vector<std::uint8_t>& out) {
    const std::size_t count = snapshot.entities.size();
    out.clear();
    out.reserve(kHeaderBytes + kSnapshotBytes + count * kEntityBytes);
    append(out, make_header(GD_TELEMETRY_SNAPSHOT, snapshot.sequence, snapshot.ticks,
                            kSnapshotBytes + count * kEntityBytes,
                            static_cast<std::uint16_t>(GD_TELEMETRY_VERSION_MAJOR)));

    gd_telemetry_snapshot fixed{};
    fixed.viewport_width = snapshot.viewport_width;
    fixed.viewport_height = snapshot.viewport_height;
    std::copy(snapshot.camera_position.begin(), snapshot.camera_position.end(), fixed.camera_position);
    fixed.camera_yaw = snapshot.camera_yaw;
    fixed.camera_pitch = snapshot.camera_pitch;
    fixed.fov_y = snapshot.fov_y;
    fixed.near_z = snapshot.near_z;
    fixed.far_z = snapshot.far_z;
    std::copy(snapshot.view.begin(), snapshot.view.end(), fixed.view);
    std::copy(snapshot.projection.begin(), snapshot.projection.end(), fixed.projection);
    fixed.entity_count = static_cast<std::uint32_t>(count);
    append(out, fixed);

    for (const Entity& entity : snapshot.entities) {
        gd_telemetry_entity wire{};
        wire.id = entity.id;
        wire.team = entity.team;
        const std::size_t name_bytes = utf8_prefix(entity.name, GD_TELEMETRY_NAME_BYTES);
        wire.name_bytes = static_cast<std::uint16_t>(name_bytes);
        std::memcpy(wire.name, entity.name.data(), name_bytes);
        wire.health = entity.health;
        wire.max_health = entity.max_health;
        std::copy(entity.center.begin(), entity.center.end(), wire.center);
        std::copy(entity.dimensions.begin(), entity.dimensions.end(), wire.dimensions);
        std::copy(entity.velocity.begin(), entity.velocity.end(), wire.velocity);
        append(out, wire);
    }
}

DecodeError decode_header(std::span<const std::uint8_t> message, gd_telemetry_header& header) noexcept {
    if (message.size() > GD_TELEMETRY_MAX_MESSAGE_BYTES) return DecodeError::too_large;
    if (message.size() < kHeaderBytes) return DecodeError::truncated;
    header = read_at<gd_telemetry_header>(message, 0);
    if (header.magic != GD_TELEMETRY_MAGIC) return DecodeError::bad_magic;
    if (header.version_major != GD_TELEMETRY_VERSION_MAJOR) return DecodeError::version_mismatch;
    if (header.message_type < GD_TELEMETRY_HELLO || header.message_type > GD_TELEMETRY_SNAPSHOT) {
        return DecodeError::bad_type;
    }
    if (header.payload_bytes > message.size() - kHeaderBytes) return DecodeError::truncated;
    if (header.payload_bytes != message.size() - kHeaderBytes) return DecodeError::bad_length;
    return DecodeError::ok;
}

DecodeError decode_hello(std::span<const std::uint8_t> message, std::uint32_t expected_type,
                         gd_telemetry_header& header, Hello& hello) noexcept {
    const DecodeError error = decode_header(message, header);
    if (error != DecodeError::ok) return error;
    if (header.message_type != expected_type) return DecodeError::bad_type;
    if (header.payload_bytes != sizeof(gd_telemetry_hello)) return DecodeError::bad_length;
    const auto wire = read_at<gd_telemetry_hello>(message, kHeaderBytes);
    if (expected_type == GD_TELEMETRY_HELLO && wire.status != 0) return DecodeError::bad_reserved;
    hello.max_entities = wire.max_entities;
    hello.status = wire.status;
    return DecodeError::ok;
}

DecodeError decode_snapshot(std::span<const std::uint8_t> message, std::uint32_t max_entities, Snapshot& out) {
    gd_telemetry_header header{};
    DecodeError error = decode_header(message, header);
    if (error != DecodeError::ok) return error;
    if (header.message_type != GD_TELEMETRY_SNAPSHOT) return DecodeError::bad_type;
    if (header.payload_bytes < kSnapshotBytes) return DecodeError::bad_length;

    const auto fixed = read_at<gd_telemetry_snapshot>(message, kHeaderBytes);
    if (fixed.entity_count > std::min<std::uint32_t>(max_entities, GD_TELEMETRY_MAX_ENTITIES)) {
        return DecodeError::too_many_entities;
    }
    if (header.payload_bytes != kSnapshotBytes + std::size_t{fixed.entity_count} * kEntityBytes) {
        return DecodeError::bad_length;
    }
    if (fixed.reserved != 0) return DecodeError::bad_reserved;

    const float camera[] = {fixed.camera_position[0], fixed.camera_position[1], fixed.camera_position[2],
                            fixed.camera_yaw, fixed.camera_pitch, fixed.fov_y, fixed.near_z, fixed.far_z};
    if (!all_finite(camera, std::size(camera)) || !all_finite(fixed.view, 16) || !all_finite(fixed.projection, 16)) {
        return DecodeError::non_finite;
    }
    if (fixed.viewport_width == 0 || fixed.viewport_width > GD_TELEMETRY_MAX_VIEWPORT ||
        fixed.viewport_height == 0 || fixed.viewport_height > GD_TELEMETRY_MAX_VIEWPORT) {
        return DecodeError::bad_value;
    }
    if (!(fixed.fov_y > 0.0f && fixed.fov_y < kPi) || !(fixed.near_z > 0.0f) || !(fixed.far_z > fixed.near_z)) {
        return DecodeError::bad_value;
    }

    Snapshot result;
    result.sequence = header.sequence;
    result.ticks = header.simulation_ticks;
    result.viewport_width = fixed.viewport_width;
    result.viewport_height = fixed.viewport_height;
    std::copy(std::begin(fixed.camera_position), std::end(fixed.camera_position), result.camera_position.begin());
    result.camera_yaw = fixed.camera_yaw;
    result.camera_pitch = fixed.camera_pitch;
    result.fov_y = fixed.fov_y;
    result.near_z = fixed.near_z;
    result.far_z = fixed.far_z;
    std::copy(std::begin(fixed.view), std::end(fixed.view), result.view.begin());
    std::copy(std::begin(fixed.projection), std::end(fixed.projection), result.projection.begin());
    result.entities.reserve(fixed.entity_count);

    std::vector<std::uint32_t> ids;
    ids.reserve(fixed.entity_count);
    for (std::uint32_t i = 0; i < fixed.entity_count; ++i) {
        const auto wire = read_at<gd_telemetry_entity>(message, kHeaderBytes + kSnapshotBytes + i * kEntityBytes);
        if (wire.reserved != 0) return DecodeError::bad_reserved;
        if (wire.name_bytes > GD_TELEMETRY_NAME_BYTES ||
            !is_valid_utf8_name(std::span<const char>(wire.name, wire.name_bytes))) {
            return DecodeError::bad_name;
        }
        const float values[] = {wire.health,        wire.max_health,    wire.center[0],     wire.center[1],
                                wire.center[2],     wire.dimensions[0], wire.dimensions[1], wire.dimensions[2],
                                wire.velocity[0],   wire.velocity[1],   wire.velocity[2]};
        if (!all_finite(values, std::size(values))) return DecodeError::non_finite;
        if (!(wire.max_health > 0.0f) || wire.health < 0.0f || wire.health > wire.max_health) {
            return DecodeError::bad_value;
        }
        if (!(wire.dimensions[0] > 0.0f && wire.dimensions[1] > 0.0f && wire.dimensions[2] > 0.0f)) {
            return DecodeError::bad_value;
        }

        Entity entity;
        entity.id = wire.id;
        entity.team = wire.team;
        entity.name.assign(wire.name, wire.name_bytes);
        entity.health = wire.health;
        entity.max_health = wire.max_health;
        std::copy(std::begin(wire.center), std::end(wire.center), entity.center.begin());
        std::copy(std::begin(wire.dimensions), std::end(wire.dimensions), entity.dimensions.begin());
        std::copy(std::begin(wire.velocity), std::end(wire.velocity), entity.velocity.begin());
        result.entities.push_back(std::move(entity));
        ids.push_back(wire.id);
    }

    std::sort(ids.begin(), ids.end());
    if (std::adjacent_find(ids.begin(), ids.end()) != ids.end()) return DecodeError::duplicate_id;

    out = std::move(result);
    return DecodeError::ok;
}

std::uint64_t fnv1a(std::span<const std::uint8_t> bytes) noexcept {
    std::uint64_t hash = 0xCBF29CE484222325ull;
    for (const std::uint8_t byte : bytes) {
        hash ^= byte;
        hash *= 0x100000001B3ull;
    }
    return hash;
}

}  // namespace gd::telemetry

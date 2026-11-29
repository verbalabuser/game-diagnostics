#include <cstddef>
#include <cstdio>
#include <initializer_list>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "device_client.hpp"
#endif

#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>

#include "device_status.hpp"
#include "goldsrc_demo.hpp"
#include "gd_driver_protocol.h"
#include "gd_validate.h"
#include "protocol.hpp"
#include "scene_view.hpp"
#include "perf_stats.hpp"
#include "sim_math.hpp"
#include "simulation.hpp"
#include "targeting.hpp"
#include "telemetry_codec.hpp"

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const char* expression, int line) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expression);
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void put_u32(std::string& bytes, std::size_t offset, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) {
        bytes[offset + i] = static_cast<char>(value >> (8 * i));
    }
}

void test_goldsrc_demo_metadata() {
    // Synthetic, structurally valid CS 1.6 demo. Frame bytes are opaque here.
    std::string bytes(544 + 16 + 4 + 92, '\0');
    bytes.replace(0, 6, "HLDEMO");
    put_u32(bytes, 8, 5);
    put_u32(bytes, 12, 48);
    bytes.replace(16, 8, "de_dust2");
    bytes.replace(276, 7, "cstrike");
    put_u32(bytes, 536, 12345);
    put_u32(bytes, 540, 560);
    put_u32(bytes, 560, 1);
    put_u32(bytes, 564, 0);
    bytes.replace(568, 8, "Playback");
    put_u32(bytes, 564 + 76, 0x41200000);  // 10.0 seconds
    put_u32(bytes, 564 + 80, 100);
    put_u32(bytes, 564 + 84, 544);
    put_u32(bytes, 564 + 88, 16);

    const auto parse = [](const std::string& data, gd::goldsrc::DemoInfo& out) {
        std::istringstream input(data, std::ios::binary);
        return gd::goldsrc::read_demo_metadata(input, out);
    };
    using gd::goldsrc::DemoError;
    gd::goldsrc::DemoInfo info;
    CHECK(parse(bytes, info) == DemoError::ok);
    CHECK(info.demo_protocol == 5 && info.network_protocol == 48);
    CHECK(info.map_name == "de_dust2" && info.game_directory == "cstrike");
    CHECK(info.map_checksum == 12345 && info.tracks.size() == 1);
    CHECK(info.tracks[0].description == "Playback" && info.tracks[0].frame_count == 100);
    CHECK(info.tracks[0].duration_seconds == 10.0f);
    CHECK(info.tracks[0].frame_offset == 544 && info.tracks[0].byte_length == 16);

    const auto original_map = info.map_name;
    std::string bad = bytes;
    bad[0] = 'X';
    CHECK(parse(bad, info) == DemoError::bad_magic);
    CHECK(info.map_name == original_map);  // failed parse leaves output untouched
    bad = bytes;
    put_u32(bad, 8, 6);
    CHECK(parse(bad, info) == DemoError::unsupported_protocol);
    bad = bytes;
    bad.replace(276, 7, "valve  ");
    CHECK(parse(bad, info) == DemoError::other_game);
    bad = bytes;
    put_u32(bad, 540, 0);
    CHECK(parse(bad, info) == DemoError::incomplete);
    bad = bytes;
    put_u32(bad, 540, 0xFFFFFFFFu);
    CHECK(parse(bad, info) == DemoError::bad_directory);
    bad = bytes;
    put_u32(bad, 560, 1025);
    CHECK(parse(bad, info) == DemoError::bad_directory);
    bad = bytes;
    put_u32(bad, 564 + 84, 559);
    put_u32(bad, 564 + 88, 2);
    CHECK(parse(bad, info) == DemoError::bad_track);
    CHECK(parse(bytes.substr(0, 543), info) == DemoError::truncated);
}

void test_telemetry_header() {
    gd_telemetry_header header{};
    header.magic = GD_TELEMETRY_MAGIC;
    header.version_major = GD_TELEMETRY_VERSION_MAJOR;
    header.message_type = GD_TELEMETRY_SNAPSHOT;
    header.payload_bytes = 0;
    CHECK(gd::is_compatible_header(header));

    header.payload_bytes = GD_TELEMETRY_MAX_MESSAGE_BYTES;
    CHECK(!gd::is_compatible_header(header));

    header.payload_bytes = 0;
    ++header.version_major;
    CHECK(!gd::is_compatible_header(header));
}

void test_query_info() {
    constexpr size_t response = sizeof(gd_driver_info_response);
    CHECK(gd_check_query_info(0, response) == GD_CHECK_OK);
    CHECK(gd_check_query_info(0, response + 48) == GD_CHECK_OK);
    CHECK(gd_check_query_info(0, response - 1) == GD_CHECK_OUTPUT_TOO_SMALL);
    CHECK(gd_check_query_info(0, 0) == GD_CHECK_OUTPUT_TOO_SMALL);
    CHECK(gd_check_query_info(1, response) == GD_CHECK_BAD_INPUT_LENGTH);

    gd_driver_info_response info{};
    info.header.size_bytes = 0xFFFFFFFFu;
    gd_fill_query_info(&info, 42u, GD_DRIVER_CAP_QUERY_INFO | GD_DRIVER_CAP_ECHO);
    CHECK(info.header.size_bytes == response);
    CHECK(info.header.version_major == GD_DRIVER_VERSION_MAJOR);
    CHECK(info.header.version_minor == GD_DRIVER_VERSION_MINOR);
    CHECK(info.build_id == 42u);
    CHECK(info.capabilities == (GD_DRIVER_CAP_QUERY_INFO | GD_DRIVER_CAP_ECHO));
}

gd_driver_echo_request valid_echo_request(uint64_t nonce) {
    gd_driver_echo_request request{};
    request.header.size_bytes = sizeof(request);
    request.header.version_major = GD_DRIVER_VERSION_MAJOR;
    request.header.version_minor = GD_DRIVER_VERSION_MINOR;
    request.nonce = nonce;
    return request;
}

void test_echo() {
    constexpr size_t in = sizeof(gd_driver_echo_request);
    constexpr size_t out = sizeof(gd_driver_echo_response);
    CHECK(gd_check_echo_lengths(in, out) == GD_CHECK_OK);
    CHECK(gd_check_echo_lengths(in, out + 8) == GD_CHECK_OK);
    CHECK(gd_check_echo_lengths(in - 1, out) == GD_CHECK_BAD_INPUT_LENGTH);
    CHECK(gd_check_echo_lengths(in + 1, out) == GD_CHECK_BAD_INPUT_LENGTH);
    CHECK(gd_check_echo_lengths(0, out) == GD_CHECK_BAD_INPUT_LENGTH);
    CHECK(gd_check_echo_lengths(in, out - 1) == GD_CHECK_OUTPUT_TOO_SMALL);

    gd_driver_echo_request request = valid_echo_request(1);
    CHECK(gd_check_echo_request(&request) == GD_CHECK_OK);

    request.header.version_minor = 7;  // minor versions are accepted
    CHECK(gd_check_echo_request(&request) == GD_CHECK_OK);

    request = valid_echo_request(1);
    request.header.size_bytes = sizeof(gd_driver_header);
    CHECK(gd_check_echo_request(&request) == GD_CHECK_BAD_HEADER_SIZE);

    request = valid_echo_request(1);
    request.header.version_major = GD_DRIVER_VERSION_MAJOR + 1;
    CHECK(gd_check_echo_request(&request) == GD_CHECK_VERSION_MISMATCH);

    for (uint64_t nonce : {0ull, 0x0123456789ABCDEFull, 0xFFFFFFFFFFFFFFFFull}) {
        gd_driver_echo_response response{};
        response.reserved = 0xDEADBEEFu;
        response.status = 0xDEADBEEFu;
        gd_fill_echo(&response, nonce);
        CHECK(response.header.size_bytes == out);
        CHECK(response.header.version_major == GD_DRIVER_VERSION_MAJOR);
        CHECK(response.nonce == nonce);
        CHECK(response.status == GD_DRIVER_ECHO_STATUS_OK);
        CHECK(response.reserved == 0u);
    }
}

bool contains(const std::vector<std::string>& lines, const std::string& text) {
    for (const auto& line : lines) {
        if (line.find(text) != std::string::npos) return true;
    }
    return false;
}

gd_driver_info_response compatible_info() {
    gd_driver_info_response info{};
    gd_fill_query_info(&info, 20261129u, GD_DRIVER_CAP_QUERY_INFO | GD_DRIVER_CAP_ECHO);
    return info;
}

void test_device_status() {
    using gd::DriverState;
    namespace err = gd::win32_error;

    CHECK(gd::classify_open_error(err::file_not_found) == DriverState::absent);
    CHECK(gd::classify_open_error(err::path_not_found) == DriverState::absent);
    CHECK(gd::classify_open_error(err::access_denied) == DriverState::access_denied);
    CHECK(gd::classify_open_error(err::invalid_parameter) == DriverState::error);
    CHECK(gd::classify_open_error(err::success) == DriverState::error);

    gd_driver_info_response info = compatible_info();
    CHECK(gd::is_compatible(info));
    info.header.version_minor = 9;  // newer minor is still compatible
    CHECK(gd::is_compatible(info));
    info = compatible_info();
    info.header.version_major = GD_DRIVER_VERSION_MAJOR + 1;
    CHECK(!gd::is_compatible(info));
    info = compatible_info();
    info.header.size_bytes = 8;
    CHECK(!gd::is_compatible(info));
    info = compatible_info();
    info.capabilities = GD_DRIVER_CAP_ECHO;  // QUERY_INFO capability is mandatory
    CHECK(!gd::is_compatible(info));

    CHECK(gd::describe_capabilities(0) == "none");
    CHECK(gd::describe_capabilities(GD_DRIVER_CAP_QUERY_INFO | GD_DRIVER_CAP_ECHO) == "QUERY_INFO, ECHO");
    CHECK(gd::describe_capabilities(GD_DRIVER_CAP_ECHO | 0x100u) == "ECHO, 0x00000100");

    CHECK(std::string(gd::to_string(DriverState::access_denied)) == "access denied");

    gd::DriverDiagnostics d;
    std::vector<std::string> lines = gd::describe(d);
    CHECK(lines.size() == 1 && lines[0] == "Driver: checking...");

    d.state = DriverState::connected;
    d.info = compatible_info();
    d.echo_ok = true;
    d.round_trip_ms = 0.25;
    d.probe_count = 7;
    lines = gd::describe(d);
    CHECK(contains(lines, "Driver: connected"));
    CHECK(contains(lines, "Protocol: 1.0   Build: 20261129"));
    CHECK(contains(lines, "Capabilities: QUERY_INFO, ECHO"));
    CHECK(contains(lines, "Echo: OK (0.250 ms round trip)"));
    CHECK(contains(lines, "Probes: 7"));

    d.echo_ok = false;
    CHECK(contains(gd::describe(d), "Echo: not supported"));

    d = {};
    d.state = DriverState::absent;
    d.probe_count = 3;
    lines = gd::describe(d);
    CHECK(contains(lines, "Driver: not loaded"));
    CHECK(contains(lines, "works without it"));
    CHECK(contains(lines, "Probes: 3"));

    d.state = DriverState::access_denied;
    CHECK(contains(gd::describe(d), "Run the viewer as administrator"));

    d.state = DriverState::incompatible;
    d.info = compatible_info();
    d.info.header.version_major = 2;
    d.info.header.version_minor = 1;
    CHECK(contains(gd::describe(d), "incompatible protocol 2.1 (expected 1.x)"));

    d.state = DriverState::error;
    d.last_error = err::invalid_data;
    CHECK(contains(gd::describe(d), "Win32 error 13"));
}

// ------------------------------------------------------------ Phase 5

bool near_equal(float a, float b, float tolerance = 1e-4f) { return std::fabs(a - b) <= tolerance; }

void test_math() {
    using namespace gd::math;
    const Vec3 eye{0.0f, 0.0f, -10.0f};
    const Mat4 view = look_to_lh(eye, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f});
    const Mat4 projection = perspective_fov_lh(1.5707963f, 16.0f / 9.0f, 1.0f, 100.0f);
    const Mat4 view_projection = multiply(view, projection);

    // A point straight ahead projects to the centre.
    Vec4 clip = transform_point({0.0f, 0.0f, 0.0f}, view_projection);
    CHECK(clip.w > 0.0f && near_equal(clip.x / clip.w, 0.0f) && near_equal(clip.y / clip.w, 0.0f));

    // Near plane maps to depth 0, far plane to depth 1.
    clip = transform_point({0.0f, 0.0f, -9.0f}, view_projection);
    CHECK(near_equal(clip.z / clip.w, 0.0f));
    clip = transform_point({0.0f, 0.0f, 90.0f}, view_projection);
    CHECK(near_equal(clip.z / clip.w, 1.0f));

    // +X is right and +Y is up on screen (positive NDC); behind the eye has w <= 0.
    clip = transform_point({1.0f, 1.0f, 0.0f}, view_projection);
    CHECK(clip.x / clip.w > 0.0f && clip.y / clip.w > 0.0f);
    clip = transform_point({0.0f, 0.0f, -20.0f}, view_projection);
    CHECK(clip.w < 0.0f);

    // With a 90 degree vertical FOV, a point at 45 degrees up lands on the top edge.
    clip = transform_point({0.0f, 10.0f, 0.0f}, view_projection);
    CHECK(near_equal(clip.y / clip.w, 1.0f));

    CHECK(multiply(identity(), view) == view);
    const Vec3 f = forward_from_yaw_pitch(0.0f, 0.0f);
    CHECK(near_equal(f.x, 0.0f) && near_equal(f.y, 0.0f) && near_equal(f.z, 1.0f));
}

std::vector<std::uint8_t> encoded_sim_snapshot(std::uint32_t entities = 4, std::uint64_t sequence = 9) {
    gd::sim::Config config;
    config.entity_count = entities;
    gd::sim::Simulation sim(config);
    for (int i = 0; i < 30; ++i) sim.step();
    std::vector<std::uint8_t> bytes;
    gd::telemetry::encode_snapshot(sim.snapshot(sequence), bytes);
    return bytes;
}

template <typename T>
std::vector<std::uint8_t> with_field(std::vector<std::uint8_t> bytes, std::size_t offset, T value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(T));
    return bytes;
}

constexpr std::size_t kHdr = sizeof(gd_telemetry_header);
constexpr std::size_t kFix = kHdr;  // snapshot fixed part follows the header
constexpr std::size_t entity_offset(std::size_t index) {
    return kHdr + sizeof(gd_telemetry_snapshot) + index * sizeof(gd_telemetry_entity);
}

gd::telemetry::DecodeError decode(const std::vector<std::uint8_t>& bytes, std::uint32_t max = 256) {
    gd::telemetry::Snapshot out;
    return gd::telemetry::decode_snapshot(bytes, max, out);
}

void test_codec() {
    using gd::telemetry::DecodeError;
    namespace t = gd::telemetry;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    // Round trip.
    gd::sim::Simulation sim(gd::sim::Config{});
    for (int i = 0; i < 10; ++i) sim.step();
    const t::Snapshot original = sim.snapshot(42);
    std::vector<std::uint8_t> bytes;
    t::encode_snapshot(original, bytes);
    CHECK(bytes.size() == kHdr + sizeof(gd_telemetry_snapshot) + 64 * sizeof(gd_telemetry_entity));
    t::Snapshot decoded;
    CHECK(t::decode_snapshot(bytes, 256, decoded) == DecodeError::ok);
    CHECK(decoded.sequence == 42 && decoded.ticks == 10);
    CHECK(decoded.entities.size() == 64);
    CHECK(decoded.view == original.view && decoded.projection == original.projection);
    CHECK(decoded.entities[5].name == original.entities[5].name);
    CHECK(decoded.entities[5].center == original.entities[5].center);
    std::vector<std::uint8_t> again;
    t::encode_snapshot(decoded, again);
    CHECK(again == bytes);

    // A full 256-entity snapshot fits the message limit and decodes.
    CHECK(decode(encoded_sim_snapshot(256)) == DecodeError::ok);
    CHECK(decode(encoded_sim_snapshot(0)) == DecodeError::ok);

    // Hello round trip and type checks.
    std::vector<std::uint8_t> hello_bytes;
    t::encode_hello(GD_TELEMETRY_HELLO, 0, t::Hello{128, 0}, hello_bytes);
    gd_telemetry_header header{};
    t::Hello hello;
    CHECK(t::decode_hello(hello_bytes, GD_TELEMETRY_HELLO, header, hello) == DecodeError::ok && hello.max_entities == 128);
    CHECK(t::decode_hello(hello_bytes, GD_TELEMETRY_HELLO_ACK, header, hello) == DecodeError::bad_type);
    CHECK(decode(hello_bytes) == DecodeError::bad_type);
    t::encode_hello(GD_TELEMETRY_HELLO, 0, t::Hello{128, 0}, hello_bytes, 2);
    CHECK(t::decode_hello(hello_bytes, GD_TELEMETRY_HELLO, header, hello) == DecodeError::version_mismatch);
    CHECK(header.version_major == 2);  // header still reported for the error message

    // Malformed frames.
    const std::vector<std::uint8_t> good = encoded_sim_snapshot(4);
    CHECK(decode(good) == DecodeError::ok);
    CHECK(decode(std::vector<std::uint8_t>(good.begin(), good.begin() + 20)) == DecodeError::truncated);
    CHECK(decode(std::vector<std::uint8_t>(good.begin(), good.end() - 1)) == DecodeError::truncated);
    std::vector<std::uint8_t> longer = good;
    longer.push_back(0);
    CHECK(decode(longer) == DecodeError::bad_length);
    CHECK(decode(std::vector<std::uint8_t>(GD_TELEMETRY_MAX_MESSAGE_BYTES + 1, 0)) == DecodeError::too_large);
    CHECK(decode(with_field(good, offsetof(gd_telemetry_header, magic), 0x12345678u)) == DecodeError::bad_magic);
    CHECK(decode(with_field(good, offsetof(gd_telemetry_header, version_major), std::uint16_t{2})) ==
          DecodeError::version_mismatch);
    CHECK(decode(with_field(good, offsetof(gd_telemetry_header, version_minor), std::uint16_t{9})) == DecodeError::ok);
    CHECK(decode(with_field(good, offsetof(gd_telemetry_header, message_type), 7u)) == DecodeError::bad_type);
    CHECK(decode(with_field(good, offsetof(gd_telemetry_header, payload_bytes), 1000000u)) == DecodeError::truncated);

    // Entity count must match the payload and respect the negotiated limit.
    CHECK(decode(with_field(good, kFix + offsetof(gd_telemetry_snapshot, entity_count), 5u)) == DecodeError::bad_length);
    CHECK(decode(with_field(good, kFix + offsetof(gd_telemetry_snapshot, entity_count), 300u)) ==
          DecodeError::too_many_entities);
    CHECK(decode(good, 3) == DecodeError::too_many_entities);
    CHECK(decode(good, 4) == DecodeError::ok);

    // Snapshot field validation.
    CHECK(decode(with_field(good, kFix + offsetof(gd_telemetry_snapshot, reserved), 1u)) == DecodeError::bad_reserved);
    CHECK(decode(with_field(good, kFix + offsetof(gd_telemetry_snapshot, viewport_width), 0u)) == DecodeError::bad_value);
    CHECK(decode(with_field(good, kFix + offsetof(gd_telemetry_snapshot, viewport_height), 20000u)) ==
          DecodeError::bad_value);
    CHECK(decode(with_field(good, kFix + offsetof(gd_telemetry_snapshot, camera_position), nan)) ==
          DecodeError::non_finite);
    CHECK(decode(with_field(good, kFix + offsetof(gd_telemetry_snapshot, view) + 4 * 5, inf)) ==
          DecodeError::non_finite);
    CHECK(decode(with_field(good, kFix + offsetof(gd_telemetry_snapshot, fov_y), 0.0f)) == DecodeError::bad_value);
    CHECK(decode(with_field(good, kFix + offsetof(gd_telemetry_snapshot, fov_y), 3.5f)) == DecodeError::bad_value);
    CHECK(decode(with_field(good, kFix + offsetof(gd_telemetry_snapshot, near_z), -1.0f)) == DecodeError::bad_value);
    CHECK(decode(with_field(good, kFix + offsetof(gd_telemetry_snapshot, far_z), 0.05f)) == DecodeError::bad_value);

    // Entity field validation (entity index 2).
    const std::size_t e = entity_offset(2);
    CHECK(decode(with_field(good, e + offsetof(gd_telemetry_entity, reserved), 1u)) == DecodeError::bad_reserved);
    CHECK(decode(with_field(good, e + offsetof(gd_telemetry_entity, name_bytes), std::uint16_t{33})) ==
          DecodeError::bad_name);
    CHECK(decode(with_field(good, e + offsetof(gd_telemetry_entity, name), std::uint8_t{0x01})) == DecodeError::bad_name);
    CHECK(decode(with_field(good, e + offsetof(gd_telemetry_entity, name), std::uint8_t{0xC3})) == DecodeError::bad_name);
    CHECK(decode(with_field(good, e + offsetof(gd_telemetry_entity, health), nan)) == DecodeError::non_finite);
    CHECK(decode(with_field(good, e + offsetof(gd_telemetry_entity, velocity) + 8, -inf)) == DecodeError::non_finite);
    CHECK(decode(with_field(good, e + offsetof(gd_telemetry_entity, health), 150.0f)) == DecodeError::bad_value);
    CHECK(decode(with_field(good, e + offsetof(gd_telemetry_entity, health), -1.0f)) == DecodeError::bad_value);
    CHECK(decode(with_field(good, e + offsetof(gd_telemetry_entity, max_health), 0.0f)) == DecodeError::bad_value);
    CHECK(decode(with_field(good, e + offsetof(gd_telemetry_entity, dimensions) + 4, 0.0f)) == DecodeError::bad_value);
    CHECK(decode(with_field(good, e + offsetof(gd_telemetry_entity, id), 1u)) == DecodeError::duplicate_id);

    // UTF-8 name rules.
    const auto utf8 = [](const char* text) { return t::is_valid_utf8_name(std::span<const char>(text, std::strlen(text))); };
    CHECK(utf8("Red-001"));
    CHECK(utf8("Z\xC3\xBCrich"));            // two-byte sequence
    CHECK(utf8("\xE2\x82\xAC"));             // euro sign
    CHECK(!utf8("\xC0\xAF"));                // overlong
    CHECK(!utf8("\xED\xA0\x80"));            // surrogate
    CHECK(!utf8("\xF4\x90\x80\x80"));        // above U+10FFFF
    CHECK(!utf8("a\x7F"));                   // DEL
    CHECK(!utf8("\xC2\x85"));                // C1 control
    CHECK(!utf8("\xE2\x82"));                // truncated sequence

    // Long names are truncated on a UTF-8 boundary when encoding.
    t::Snapshot named = original;
    named.entities.resize(1);
    named.entities[0].name = std::string(31, 'x') + "\xC3\xBC";  // 33 bytes; the 2-byte char would straddle
    t::encode_snapshot(named, bytes);
    CHECK(t::decode_snapshot(bytes, 256, decoded) == DecodeError::ok && decoded.entities[0].name == std::string(31, 'x'));
}

void test_simulation() {
    gd::sim::Config config;
    config.seed = 7;
    gd::sim::Simulation a(config), b(config);
    for (int i = 0; i < 600; ++i) {
        a.step();
        b.step();
    }
    CHECK(a.ticks() == 600);
    CHECK(a.checksum() == b.checksum());  // determinism

    std::vector<std::uint8_t> bytes_a, bytes_b;
    gd::telemetry::encode_snapshot(a.snapshot(1), bytes_a);
    gd::telemetry::encode_snapshot(b.snapshot(1), bytes_b);
    CHECK(bytes_a == bytes_b);

    config.seed = 8;
    gd::sim::Simulation c(config);
    for (int i = 0; i < 600; ++i) c.step();
    CHECK(c.checksum() != a.checksum());

    // Long run: everything stays in the arena, health in range, snapshots valid.
    bool in_bounds = true, health_ok = true, decodes = true;
    for (int i = 0; i < 60 * 120; ++i) {
        a.step();
        if (i % 600 == 0) {
            gd::telemetry::encode_snapshot(a.snapshot(static_cast<std::uint64_t>(i)), bytes_a);
            gd::telemetry::Snapshot out;
            decodes = decodes && gd::telemetry::decode_snapshot(bytes_a, 256, out) == gd::telemetry::DecodeError::ok;
        }
    }
    for (const auto& e : a.entities()) {
        const float half = a.config().arena_half_extent;
        in_bounds = in_bounds && std::fabs(e.center.x) <= half && std::fabs(e.center.z) <= half;
        health_ok = health_ok && e.health >= 0.0f && e.health <= e.max_health;
    }
    CHECK(in_bounds);
    CHECK(health_ok);
    CHECK(decodes);

    // Entity count is clamped to the protocol maximum; ids are 1..N.
    config.entity_count = 1000;
    gd::sim::Simulation big(config);
    CHECK(big.entities().size() == GD_TELEMETRY_MAX_ENTITIES);
    CHECK(big.entities().front().id == 1 && big.entities().back().id == GD_TELEMETRY_MAX_ENTITIES);

    // The camera looks at the arena centre: it projects to the middle of the viewport.
    const gd::telemetry::Snapshot s = a.snapshot(0);
    const gd::math::Vec4 clip = gd::math::transform_point({0.0f, 0.0f, 0.0f}, gd::math::multiply(s.view, s.projection));
    CHECK(clip.w > 0.0f && near_equal(clip.x / clip.w, 0.0f, 1e-3f) && near_equal(clip.y / clip.w, 0.0f, 1e-3f));
}

// ------------------------------------------------------------ Phase 6

// Camera at the origin looking along +Z, 90 degree vertical FOV, square
// 1000x1000 viewport at (0, 0): NDC (x, y) maps to (500 + 500x, 500 - 500y).
struct TestCamera {
    gd::math::Mat4 view_projection;
    gd::view::Viewport viewport{0.0f, 0.0f, 1000.0f, 1000.0f};
    TestCamera() {
        const auto view = gd::math::look_to_lh({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f});
        view_projection = gd::math::multiply(view, gd::math::perspective_fov_lh(1.5707963f, 1.0f, 1.0f, 100.0f));
    }
};

void test_projection() {
    using namespace gd::view;
    const TestCamera cam;

    // letterbox: wide window gets pillars, tall window gets bars.
    Viewport v = letterbox(1920.0f, 1000.0f, 16.0f / 9.0f);
    CHECK(near_equal(v.height, 1000.0f) && near_equal(v.width, 1777.7778f, 0.01f) && near_equal(v.x, 71.1111f, 0.01f));
    v = letterbox(800.0f, 800.0f, 16.0f / 9.0f);
    CHECK(near_equal(v.width, 800.0f) && near_equal(v.height, 450.0f) && near_equal(v.y, 175.0f));
    v = letterbox(0.0f, 600.0f, 1.0f);
    CHECK(v.width == 0.0f);

    // ndc_to_screen corners (+y up in NDC, down on screen).
    ScreenPoint p = ndc_to_screen(-1.0f, 1.0f, 0.0f, cam.viewport);
    CHECK(near_equal(p.x, 0.0f) && near_equal(p.y, 0.0f));
    p = ndc_to_screen(1.0f, -1.0f, 0.0f, {10.0f, 20.0f, 100.0f, 50.0f});
    CHECK(near_equal(p.x, 110.0f) && near_equal(p.y, 70.0f));

    // Centre, edges, behind, beyond far.
    auto q = project_point({0.0f, 0.0f, 10.0f}, cam.view_projection, cam.viewport);
    CHECK(q && near_equal(q->x, 500.0f) && near_equal(q->y, 500.0f));
    q = project_point({9.999f, 0.0f, 10.0f}, cam.view_projection, cam.viewport);  // just inside the right edge
    CHECK(q && near_equal(q->x, 1000.0f, 0.1f) && near_equal(q->y, 500.0f));
    q = project_point({0.0f, 5.0f, 10.0f}, cam.view_projection, cam.viewport);  // up is up
    CHECK(q && q->y < 500.0f);
    CHECK(!project_point({11.0f, 0.0f, 10.0f}, cam.view_projection, cam.viewport));  // just outside
    CHECK(!project_point({0.0f, 0.0f, -5.0f}, cam.view_projection, cam.viewport));   // behind
    CHECK(!project_point({0.0f, 0.0f, 0.5f}, cam.view_projection, cam.viewport));    // inside near plane
    CHECK(!project_point({0.0f, 0.0f, 150.0f}, cam.view_projection, cam.viewport));  // beyond far
    q = project_point({0.0f, 0.0f, 1.0f}, cam.view_projection, cam.viewport);
    CHECK(q && near_equal(q->depth, 0.0f));

    // Segment clipping against the near plane.
    auto s = project_segment({0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, -10.0f}, cam.view_projection, cam.viewport);
    CHECK(s.has_value());
    CHECK(!project_segment({0.0f, 0.0f, -2.0f}, {1.0f, 0.0f, -10.0f}, cam.view_projection, cam.viewport));
    s = project_segment({-1.0f, -1.0f, 2.0f}, {-1.0f, -1.0f, -4.0f}, cam.view_projection, cam.viewport);
    CHECK(s && std::isfinite(s->x1) && std::isfinite(s->y1));  // clipped end is finite

    // Boxes: fully visible box matches its corners' projection.
    auto r = project_box({0.0f, 0.0f, 10.0f}, {2.0f, 2.0f, 2.0f}, cam.view_projection, cam.viewport);
    CHECK(r.has_value());
    if (r) {
        // Nearest face at z = 9: half-size 1 -> 500 +- 500/9.
        CHECK(near_equal(r->left, 500.0f - 500.0f / 9.0f, 0.05f) && near_equal(r->right, 500.0f + 500.0f / 9.0f, 0.05f));
        CHECK(near_equal(r->top, 500.0f - 500.0f / 9.0f, 0.05f) && near_equal(r->bottom, 500.0f + 500.0f / 9.0f, 0.05f));
    }
    // Box straddling the camera plane: finite rect, clipped to the viewport.
    r = project_box({0.0f, 0.0f, 0.5f}, {1.0f, 1.0f, 4.0f}, cam.view_projection, cam.viewport);
    CHECK(r.has_value());
    if (r) {
        CHECK(std::isfinite(r->left) && std::isfinite(r->right) && std::isfinite(r->top) && std::isfinite(r->bottom));
        CHECK(r->left >= 0.0f && r->right <= 1000.0f && r->top >= 0.0f && r->bottom <= 1000.0f);
        CHECK(r->width() > 500.0f);  // the near part fills most of the view
    }
    // Entirely behind, entirely off to the side.
    CHECK(!project_box({0.0f, 0.0f, -10.0f}, {2.0f, 2.0f, 2.0f}, cam.view_projection, cam.viewport));
    CHECK(!project_box({50.0f, 0.0f, 10.0f}, {2.0f, 2.0f, 2.0f}, cam.view_projection, cam.viewport));
    // Partly off the right edge: clipped to the viewport.
    r = project_box({10.0f, 0.0f, 10.0f}, {2.0f, 2.0f, 2.0f}, cam.view_projection, cam.viewport);
    CHECK(r && near_equal(r->right, 1000.0f) && r->left < 1000.0f);

    // Corner layout used by kBoxEdges: every edge joins corners differing in one bit.
    bool edges_ok = true;
    for (const auto& e : kBoxEdges) {
        const int diff = e[0] ^ e[1];
        edges_ok = edges_ok && (diff == 1 || diff == 2 || diff == 4);
    }
    CHECK(edges_ok);
    const auto corners = box_corners({1.0f, 2.0f, 3.0f}, {2.0f, 4.0f, 6.0f});
    CHECK(corners[0].x == 0.0f && corners[0].y == 0.0f && corners[0].z == 0.0f);
    CHECK(corners[7].x == 2.0f && corners[7].y == 4.0f && corners[7].z == 6.0f);
}

void test_interpolation() {
    using namespace gd::view;
    constexpr float pi = 3.14159265f;

    CHECK(near_equal(lerp_angle(0.0f, 1.0f, 0.5f), 0.5f));
    CHECK(near_equal(std::fabs(lerp_angle(pi - 0.1f, -pi + 0.1f, 0.5f)), pi, 1e-3f));  // across the seam
    CHECK(near_equal(lerp_angle(-pi + 0.1f, pi - 0.1f, 0.25f), -pi + 0.05f, 1e-3f));

    CHECK(interpolation_alpha(100, 102, 0.0) == 0.0f);
    CHECK(near_equal(interpolation_alpha(100, 102, 1.0 / 60.0), 0.5f));
    CHECK(interpolation_alpha(100, 102, 1.0) == 1.0f);   // late: hold at latest
    CHECK(interpolation_alpha(100, 100, 0.01) == 1.0f);  // no span
    CHECK(interpolation_alpha(100, 102, -1.0) == 0.0f);

    gd::sim::Config config;
    config.entity_count = 8;
    gd::sim::Simulation sim(config);
    const gd::telemetry::Snapshot a = sim.snapshot(1);
    for (int i = 0; i < 2; ++i) sim.step();
    const gd::telemetry::Snapshot b = sim.snapshot(2);

    RenderFrame f0 = interpolate(&a, b, 0.0f);
    RenderFrame f1 = interpolate(&a, b, 1.0f);
    RenderFrame fh = interpolate(&a, b, 0.5f);
    const auto find = [](const RenderFrame& f, std::uint32_t id) {
        for (const auto& e : f.entities) if (e.id == id) return e;
        return RenderEntity{};
    };
    const RenderEntity e0 = find(f0, 3), e1 = find(f1, 3), eh = find(fh, 3);
    CHECK(near_equal(e0.center.x, a.entities[2].center[0]) && near_equal(e1.center.x, b.entities[2].center[0]));
    CHECK(near_equal(eh.center.x, (e0.center.x + e1.center.x) * 0.5f));
    CHECK(near_equal(f1.camera_position.x, b.camera_position[0]) && near_equal(f0.camera_position.x, a.camera_position[0]));
    CHECK(f1.view_projection == gd::math::multiply(f1.view, f1.projection));
    CHECK(fh.entities.size() == 8);

    // Sorted far to near.
    bool sorted = true;
    for (std::size_t i = 1; i < fh.entities.size(); ++i) sorted = sorted && fh.entities[i - 1].distance >= fh.entities[i].distance;
    CHECK(sorted);

    // No previous snapshot, or an entity new in `latest`: uses latest state.
    const RenderFrame solo = interpolate(nullptr, b, 0.3f);
    CHECK(near_equal(find(solo, 3).center.x, b.entities[2].center[0]));
    gd::telemetry::Snapshot fewer = a;
    fewer.entities.erase(fewer.entities.begin() + 2);  // id 3 missing before
    CHECK(near_equal(find(interpolate(&fewer, b, 0.3f), 3).center.x, b.entities[2].center[0]));
}

// ------------------------------------------------------------ Phase 7

// Camera at the origin looking along +Z (yaw 0, pitch 0).
gd::view::RenderFrame frame_with(std::initializer_list<gd::view::RenderEntity> entities) {
    gd::view::RenderFrame frame;
    frame.camera_position = {0.0f, 0.0f, 0.0f};
    frame.camera_yaw = 0.0f;
    frame.camera_pitch = 0.0f;
    frame.view = gd::math::look_to_lh({0, 0, 0}, {0, 0, 1}, {0, 1, 0});
    frame.projection = gd::math::perspective_fov_lh(1.5707963f, 1.0f, 0.1f, 500.0f);
    frame.view_projection = gd::math::multiply(frame.view, frame.projection);
    frame.entities = entities;
    return frame;
}

gd::view::RenderEntity at(std::uint32_t id, std::uint16_t team, gd::math::Vec3 center) {
    gd::view::RenderEntity e;
    e.id = id;
    e.team = team;
    e.center = center;
    e.dimensions = {1.0f, 2.0f, 1.0f};
    e.max_health = 100.0f;
    e.health = 100.0f;
    return e;
}

constexpr float kDeg = 3.14159265f / 180.0f;

gd::math::Vec3 at_angle(float degrees, float distance) {
    return {std::sin(degrees * kDeg) * distance, 0.0f, std::cos(degrees * kDeg) * distance};
}

void test_targeting() {
    using namespace gd::target;
    const gd::math::Vec3 eye{0, 0, 0}, ahead{0, 0, 1};

    CHECK(near_equal(angular_offset(eye, ahead, {0, 0, 5}), 0.0f));
    CHECK(near_equal(angular_offset(eye, ahead, {5, 0, 0}), 90.0f * kDeg));
    CHECK(near_equal(angular_offset(eye, ahead, {0, 0, -5}), 180.0f * kDeg, 1e-3f));
    CHECK(near_equal(angular_offset(eye, ahead, {0, 0, 0}), 180.0f * kDeg, 1e-3f));  // no direction
    CHECK(near_equal(angular_offset(eye, {0, 0, 7}, at_angle(10, 20)), 10.0f * kDeg, 1e-4f));  // forward need not be unit

    Config config;  // 15 degree half angle, 150 m
    // Smallest angle wins regardless of distance.
    Selection s = select(frame_with({at(1, 1, at_angle(10, 20)), at(2, 2, at_angle(3, 90)), at(3, 1, at_angle(-6, 30))}),
                         config);
    CHECK(s.target && s.target->id == 2);
    CHECK(s.candidates.size() == 3 && s.candidates[1].id == 3 && s.candidates[2].id == 1);
    CHECK(near_equal(s.target->angle, 3.0f * kDeg, 1e-4f) && near_equal(s.target->distance, 90.0f, 1e-3f));

    // Outside the cone, beyond range, and behind are excluded.
    s = select(frame_with({at(1, 1, at_angle(16, 20)), at(2, 1, at_angle(1, 151)), at(3, 1, at_angle(180, 10))}), config);
    CHECK(!s.target && s.candidates.empty());
    s = select(frame_with({at(1, 1, at_angle(14.9f, 20)), at(2, 1, at_angle(1, 149))}), config);
    CHECK(s.candidates.size() == 2);

    // Equal angle: nearer wins. Equal angle and distance: lower id wins.
    s = select(frame_with({at(5, 1, at_angle(4, 60)), at(4, 1, at_angle(4, 40))}), config);
    CHECK(s.target && s.target->id == 4);
    s = select(frame_with({at(9, 1, at_angle(4, 40)), at(7, 1, at_angle(-4, 40)), at(8, 1, at_angle(4, 40))}), config);
    CHECK(s.target && s.target->id == 7);  // mirror angles are equal too

    // Team filter.
    config.team = 1;
    s = select(frame_with({at(1, 2, at_angle(0, 20)), at(2, 1, at_angle(8, 20))}), config);
    CHECK(s.target && s.target->id == 2 && s.candidates.size() == 1);
    config.team = 0;

    // A narrower cone, an empty frame, an entity at the camera.
    config.half_angle = 2.0f * kDeg;
    s = select(frame_with({at(1, 1, at_angle(3, 20))}), config);
    CHECK(!s.target);
    config = Config{};
    CHECK(!select(frame_with({}), config).target);
    CHECK(!select(frame_with({at(1, 1, {0, 0, 0})}), config).target);

    // Determinism: same input, same output.
    const auto frame = frame_with({at(3, 1, at_angle(5, 30)), at(1, 2, at_angle(-5, 30)), at(2, 1, at_angle(2, 80))});
    const Selection a = select(frame, config), b = select(frame, config);
    bool same = a.candidates.size() == b.candidates.size();
    for (std::size_t i = 0; same && i < a.candidates.size(); ++i) same = a.candidates[i].id == b.candidates[i].id;
    CHECK(same && a.target->id == 2);

    // Smoothing factor.
    CHECK(smoothing_alpha(8.0f, 0.0f) == 0.0f);
    CHECK(smoothing_alpha(8.0f, -1.0f) == 0.0f);
    CHECK(smoothing_alpha(0.0f, 1.0f) == 0.0f);
    CHECK(smoothing_alpha(8.0f, 10.0f) > 0.9999f);
    const float one = smoothing_alpha(8.0f, 0.1f);
    const float half = smoothing_alpha(8.0f, 0.05f);
    CHECK(near_equal(one, 1.0f - (1.0f - half) * (1.0f - half), 1e-6f));  // two half steps == one step

    // Frame-rate independence: 1 s at 30, 60, and 144 Hz end at the same place.
    const auto run = [](int hz) {
        ReticleSmoother r;
        for (int i = 0; i < hz; ++i) r.update(Vec2{0.5f, -0.25f}, 4.0f, 1.0f / static_cast<float>(hz));
        return r.position();
    };
    const Vec2 p30 = run(30), p60 = run(60), p144 = run(144);
    CHECK(near_equal(p30.x, p60.x, 1e-4f) && near_equal(p60.x, p144.x, 1e-4f));
    CHECK(near_equal(p30.y, p144.y, 1e-4f));
    CHECK(near_equal(p60.x, 0.5f * (1.0f - std::exp(-4.0f)), 1e-4f));  // analytic: 1 - e^(-lambda t)

    // No target: returns to the centre. Trail is bounded and oldest first.
    ReticleSmoother r;
    for (int i = 0; i < 120; ++i) r.update(Vec2{0.8f, 0.8f}, 8.0f, 1.0f / 60.0f);
    CHECK(r.position().x > 0.79f);
    for (int i = 0; i < 240; ++i) r.update(std::nullopt, 8.0f, 1.0f / 60.0f);
    CHECK(std::fabs(r.position().x) < 1e-3f && std::fabs(r.position().y) < 1e-3f);
    const auto trail = r.trail();
    CHECK(trail.size() == ReticleSmoother::kTrailLength);
    CHECK(std::fabs(trail.back().x) <= std::fabs(trail.front().x));
    r.reset();
    CHECK(r.trail().empty() && r.position().x == 0.0f);

    // to_ndc: centre, off-screen, behind.
    const auto f = frame_with({});
    const auto c = to_ndc({0, 0, 10}, f.view_projection);
    CHECK(c && near_equal(c->x, 0.0f) && near_equal(c->y, 0.0f));
    CHECK(!to_ndc({50, 0, 10}, f.view_projection));
    CHECK(!to_ndc({0, 0, -10}, f.view_projection));
}

// ------------------------------------------------------------ Phase 8

void test_perf_stats() {
    using gd::perf::LatencyHistogram;
    using gd::perf::percentile;

    std::vector<double> empty;
    CHECK(percentile(empty, 50) == 0.0);
    std::vector<double> one{7.0};
    CHECK(percentile(one, 0) == 7.0 && percentile(one, 99) == 7.0);

    // Nearest rank on 1..100: p50 -> 50, p95 -> 95, p99 -> 99, p100 -> 100, p0 -> 1.
    std::vector<double> v;
    for (int i = 100; i >= 1; --i) v.push_back(static_cast<double>(i));  // unsorted input
    CHECK(percentile(v, 50) == 50.0);
    CHECK(percentile(v, 95) == 95.0);
    CHECK(percentile(v, 99) == 99.0);
    CHECK(percentile(v, 100) == 100.0);
    CHECK(percentile(v, 0) == 1.0);
    CHECK(percentile(v, 150) == 100.0);  // clamped
    std::vector<double> four{4.0, 1.0, 3.0, 2.0};
    CHECK(percentile(four, 50) == 2.0 && percentile(four, 75) == 3.0 && percentile(four, 76) == 4.0);

    LatencyHistogram h;
    CHECK(h.total() == 0 && h.mean() == 0.0 && h.fraction_below(1.0) == 1.0);
    for (double ms : {0.1, 0.4, 0.7, 1.5, 3.0, 40.0}) h.add(ms);
    CHECK(h.total() == 6);
    CHECK(h.count(0) == 2 && h.count(1) == 1 && h.count(2) == 1 && h.count(3) == 1 && h.count(7) == 1);
    CHECK(h.max() == 40.0);
    CHECK(near_equal(static_cast<float>(h.mean()), 45.7f / 6.0f, 1e-4f));
    CHECK(near_equal(static_cast<float>(h.fraction_below(1.0)), 0.5f));
    CHECK(near_equal(static_cast<float>(h.fraction_below(32.0)), 5.0f / 6.0f));
    h.add(0.5);  // boundary goes to the next bucket (upper bounds are exclusive)
    CHECK(h.count(1) == 2);
}

#if defined(_WIN32)
bool handle_is_open(HANDLE handle) {
    DWORD flags = 0;
    return GetHandleInformation(handle, &flags) != FALSE;
}

void test_unique_handle() {
    HANDLE raw = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    CHECK(raw != nullptr);
    {
        gd::UniqueHandle owner(raw);
        CHECK(owner.valid() && handle_is_open(raw));

        gd::UniqueHandle moved(std::move(owner));
        CHECK(!owner.valid());
        CHECK(moved.get() == raw && handle_is_open(raw));

        gd::UniqueHandle assigned;
        assigned = std::move(moved);
        CHECK(!moved.valid() && assigned.get() == raw);
    }
    CHECK(!handle_is_open(raw));  // closed exactly once by the last owner

    HANDLE second = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    gd::UniqueHandle owner(second);
    owner.reset();
    CHECK(!owner.valid() && !handle_is_open(second));

    gd::UniqueHandle empty;
    CHECK(!empty.valid());
    empty.reset();  // resetting an empty handle is a no-op
    CHECK(!empty.valid());

    gd::DeviceClient client;
    CHECK(!client.is_open());
    gd_driver_info_response info{};
    CHECK(client.query_info(info) == gd::win32_error::invalid_handle);  // unopened client fails cleanly
}
#endif

}  // namespace

int main() {
    test_goldsrc_demo_metadata();
    test_telemetry_header();
    test_query_info();
    test_echo();
    test_device_status();
    test_math();
    test_codec();
    test_simulation();
    test_projection();
    test_interpolation();
    test_targeting();
    test_perf_stats();
#if defined(_WIN32)
    test_unique_handle();
#endif

    if (g_failures != 0) {
        std::fprintf(stderr, "CommonTests: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("CommonTests: %d checks passed\n", g_checks);
    return 0;
}

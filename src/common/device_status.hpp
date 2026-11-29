#ifndef GD_COMMON_DEVICE_STATUS_HPP
#define GD_COMMON_DEVICE_STATUS_HPP

// Portable (no Windows headers): driver probe results, their classification,
// and the text shown in the viewer's diagnostics panel. Unit-tested in
// CommonTests; filled in on Windows by gd::probe_driver (device_client.hpp).

#include <cstdint>
#include <string>
#include <vector>

#include "gd_driver_protocol.h"

namespace gd {

enum class DriverState : std::uint8_t {
    not_checked,    // no probe has completed yet
    connected,      // opened, compatible QUERY_INFO, ECHO (if supported) round-tripped
    absent,         // device name not found: driver not installed or not running
    access_denied,  // device exists but this user may not open it
    incompatible,   // driver answered with a protocol this build does not speak
    error,          // any other failure; see DriverDiagnostics::last_error
};

// Win32 error codes used by the classification, so this header stays portable.
namespace win32_error {
inline constexpr std::uint32_t success = 0;
inline constexpr std::uint32_t invalid_function = 1;
inline constexpr std::uint32_t file_not_found = 2;
inline constexpr std::uint32_t path_not_found = 3;
inline constexpr std::uint32_t access_denied = 5;
inline constexpr std::uint32_t invalid_handle = 6;
inline constexpr std::uint32_t invalid_data = 13;
inline constexpr std::uint32_t invalid_parameter = 87;
inline constexpr std::uint32_t insufficient_buffer = 122;
inline constexpr std::uint32_t revision_mismatch = 1306;
}  // namespace win32_error

struct DriverDiagnostics {
    DriverState state = DriverState::not_checked;
    std::uint32_t last_error = win32_error::success;  // Win32 error of the failing step
    gd_driver_info_response info{};                   // valid when QUERY_INFO succeeded
    bool echo_ok = false;                             // ECHO returned the nonce with status OK
    double round_trip_ms = 0.0;                       // ECHO round trip
    std::uint64_t probe_count = 0;                    // maintained by the caller
};

[[nodiscard]] DriverState classify_open_error(std::uint32_t win32_error) noexcept;
[[nodiscard]] bool is_compatible(const gd_driver_info_response& info) noexcept;
[[nodiscard]] const char* to_string(DriverState state) noexcept;
[[nodiscard]] std::string describe_capabilities(std::uint32_t capabilities);
// Panel lines, ASCII only.
[[nodiscard]] std::vector<std::string> describe(const DriverDiagnostics& diagnostics);

}  // namespace gd

#endif

#include "device_status.hpp"

#include <cstdio>

namespace gd {

DriverState classify_open_error(std::uint32_t error) noexcept {
    switch (error) {
    case win32_error::file_not_found:
    case win32_error::path_not_found:
        return DriverState::absent;
    case win32_error::access_denied:
        return DriverState::access_denied;
    default:
        return DriverState::error;
    }
}

bool is_compatible(const gd_driver_info_response& info) noexcept {
    return info.header.size_bytes == sizeof(gd_driver_info_response) &&
           info.header.version_major == GD_DRIVER_VERSION_MAJOR &&
           (info.capabilities & GD_DRIVER_CAP_QUERY_INFO) != 0;
}

const char* to_string(DriverState state) noexcept {
    switch (state) {
    case DriverState::not_checked: return "not checked";
    case DriverState::connected: return "connected";
    case DriverState::absent: return "absent";
    case DriverState::access_denied: return "access denied";
    case DriverState::incompatible: return "incompatible";
    case DriverState::error: return "error";
    }
    return "unknown";
}

std::string describe_capabilities(std::uint32_t capabilities) {
    constexpr std::uint32_t known = GD_DRIVER_CAP_QUERY_INFO | GD_DRIVER_CAP_ECHO;
    std::string text;
    const auto add = [&text](const char* name) {
        if (!text.empty()) text += ", ";
        text += name;
    };
    if ((capabilities & GD_DRIVER_CAP_QUERY_INFO) != 0) add("QUERY_INFO");
    if ((capabilities & GD_DRIVER_CAP_ECHO) != 0) add("ECHO");
    if (const std::uint32_t unknown = capabilities & ~known; unknown != 0) {
        char buffer[16];
        std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned>(unknown));
        add(buffer);
    }
    return text.empty() ? std::string("none") : text;
}

std::vector<std::string> describe(const DriverDiagnostics& d) {
    std::vector<std::string> lines;
    char buffer[160];

    switch (d.state) {
    case DriverState::not_checked:
        lines.emplace_back("Driver: checking...");
        return lines;
    case DriverState::connected:
        lines.emplace_back("Driver: connected");
        std::snprintf(buffer, sizeof(buffer), "Protocol: %u.%u   Build: %u",
                      static_cast<unsigned>(d.info.header.version_major),
                      static_cast<unsigned>(d.info.header.version_minor),
                      static_cast<unsigned>(d.info.build_id));
        lines.emplace_back(buffer);
        lines.emplace_back("Capabilities: " + describe_capabilities(d.info.capabilities));
        if (d.echo_ok) {
            std::snprintf(buffer, sizeof(buffer), "Echo: OK (%.3f ms round trip)", d.round_trip_ms);
            lines.emplace_back(buffer);
        } else {
            lines.emplace_back("Echo: not supported by this driver");
        }
        break;
    case DriverState::absent:
        lines.emplace_back("Driver: not loaded");
        lines.emplace_back("Optional: the viewer works without it.");
        break;
    case DriverState::access_denied:
        lines.emplace_back("Driver: access denied");
        lines.emplace_back("Run the viewer as administrator for driver diagnostics.");
        break;
    case DriverState::incompatible:
        std::snprintf(buffer, sizeof(buffer), "Driver: incompatible protocol %u.%u (expected %u.x)",
                      static_cast<unsigned>(d.info.header.version_major),
                      static_cast<unsigned>(d.info.header.version_minor),
                      static_cast<unsigned>(GD_DRIVER_VERSION_MAJOR));
        lines.emplace_back(buffer);
        break;
    case DriverState::error:
        std::snprintf(buffer, sizeof(buffer), "Driver: error (Win32 error %u)",
                      static_cast<unsigned>(d.last_error));
        lines.emplace_back(buffer);
        break;
    }

    std::snprintf(buffer, sizeof(buffer), "Probes: %llu", static_cast<unsigned long long>(d.probe_count));
    lines.emplace_back(buffer);
    return lines;
}

}  // namespace gd

#include "protocol.hpp"

namespace gd {

bool is_compatible_header(const gd_telemetry_header& header) noexcept {
    return header.magic == GD_TELEMETRY_MAGIC &&
           header.version_major == GD_TELEMETRY_VERSION_MAJOR &&
           header.message_type >= GD_TELEMETRY_HELLO &&
           header.message_type <= GD_TELEMETRY_SNAPSHOT &&
           header.payload_bytes <=
               GD_TELEMETRY_MAX_MESSAGE_BYTES - sizeof(gd_telemetry_header);
}

}  // namespace gd

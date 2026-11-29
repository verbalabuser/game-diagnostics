#ifndef GD_COMMON_PROTOCOL_HPP
#define GD_COMMON_PROTOCOL_HPP

#include "gd_telemetry_protocol.h"

namespace gd {

[[nodiscard]] bool is_compatible_header(const gd_telemetry_header& header) noexcept;

}  // namespace gd

#endif

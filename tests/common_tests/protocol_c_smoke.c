#include "gd_driver_protocol.h"
#include "gd_telemetry_protocol.h"

int main(void) {
    gd_telemetry_hello hello = {GD_TELEMETRY_MAX_ENTITIES, 0};
    gd_driver_header header = {sizeof(gd_driver_header), GD_DRIVER_VERSION_MAJOR,
                               GD_DRIVER_VERSION_MINOR};
    return hello.max_entities == 256u && header.size_bytes == 8u ? 0 : 1;
}

#if defined(_KERNEL_MODE)
#include <ntddk.h>
#else
#include <string.h>
#endif

#include "gd_validate.h"

static void gd_fill_header(gd_driver_header* header, size_t size_bytes) {
    header->size_bytes = (uint32_t)size_bytes;
    header->version_major = (uint16_t)GD_DRIVER_VERSION_MAJOR;
    header->version_minor = (uint16_t)GD_DRIVER_VERSION_MINOR;
}

gd_check gd_check_query_info(size_t input_bytes, size_t output_bytes) {
    if (input_bytes != 0) return GD_CHECK_BAD_INPUT_LENGTH;
    if (output_bytes < sizeof(gd_driver_info_response)) return GD_CHECK_OUTPUT_TOO_SMALL;
    return GD_CHECK_OK;
}

void gd_fill_query_info(gd_driver_info_response* response, uint32_t build_id,
                        uint32_t capabilities) {
    memset(response, 0, sizeof(*response));
    gd_fill_header(&response->header, sizeof(*response));
    response->build_id = build_id;
    response->capabilities = capabilities;
}

gd_check gd_check_echo_lengths(size_t input_bytes, size_t output_bytes) {
    if (input_bytes != sizeof(gd_driver_echo_request)) return GD_CHECK_BAD_INPUT_LENGTH;
    if (output_bytes < sizeof(gd_driver_echo_response)) return GD_CHECK_OUTPUT_TOO_SMALL;
    return GD_CHECK_OK;
}

gd_check gd_check_echo_request(const gd_driver_echo_request* request) {
    if (request->header.size_bytes != sizeof(*request)) return GD_CHECK_BAD_HEADER_SIZE;
    if (request->header.version_major != GD_DRIVER_VERSION_MAJOR) return GD_CHECK_VERSION_MISMATCH;
    return GD_CHECK_OK;
}

void gd_fill_echo(gd_driver_echo_response* response, uint64_t nonce) {
    memset(response, 0, sizeof(*response));
    gd_fill_header(&response->header, sizeof(*response));
    response->nonce = nonce;
    response->status = GD_DRIVER_ECHO_STATUS_OK;
    response->reserved = 0;
}

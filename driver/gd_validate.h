#ifndef GD_VALIDATE_H
#define GD_VALIDATE_H

/*
 * Pure request validation and response construction for GdDiag IOCTLs.
 * Shared by the kernel driver and the user-mode CommonTests so the request
 * rules in gd_driver_protocol.h can be tested without loading the driver.
 * No allocation, no I/O, no kernel or Win32 calls.
 */

#if !defined(_KERNEL_MODE)
#include <stddef.h>
#endif

#include "gd_driver_protocol.h"

#if defined(__cplusplus)
extern "C" {
#endif

typedef enum gd_check {
    GD_CHECK_OK = 0,
    GD_CHECK_BAD_INPUT_LENGTH,
    GD_CHECK_OUTPUT_TOO_SMALL,
    GD_CHECK_BAD_HEADER_SIZE,
    GD_CHECK_VERSION_MISMATCH
} gd_check;

gd_check gd_check_query_info(size_t input_bytes, size_t output_bytes);
void gd_fill_query_info(gd_driver_info_response* response, uint32_t build_id,
                        uint32_t capabilities);

gd_check gd_check_echo_lengths(size_t input_bytes, size_t output_bytes);
/* `request` must be a private copy: METHOD_BUFFERED input and output share
   one system buffer, so filling the response overwrites the request. */
gd_check gd_check_echo_request(const gd_driver_echo_request* request);
void gd_fill_echo(gd_driver_echo_response* response, uint64_t nonce);

#if defined(__cplusplus)
}
#endif

#endif

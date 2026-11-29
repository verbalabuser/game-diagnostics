#ifndef GD_DRIVER_PROTOCOL_H
#define GD_DRIVER_PROTOCOL_H

#if defined(_KERNEL_MODE)
/* The WDK kernel CRT has no <stdint.h>; MSVC's user-mode one conflicts with
   km\crt\crtdefs.h, so define the fixed-width types used by this contract. */
typedef unsigned __int16 uint16_t;
typedef unsigned __int32 uint32_t;
typedef unsigned __int64 uint64_t;
#else
#include <stdint.h>
#endif

#define GD_DRIVER_VERSION_MAJOR 1u
#define GD_DRIVER_VERSION_MINOR 0u
#define GD_DRIVER_WIN32_PATH L"\\\\.\\GdDiag"

typedef struct gd_driver_header {
    uint32_t size_bytes;
    uint16_t version_major;
    uint16_t version_minor;
} gd_driver_header;

typedef struct gd_driver_info_response {
    gd_driver_header header;
    uint32_t build_id;
    uint32_t capabilities;
} gd_driver_info_response;

typedef struct gd_driver_echo_request {
    gd_driver_header header;
    uint64_t nonce;
} gd_driver_echo_request;

typedef struct gd_driver_echo_response {
    gd_driver_header header;
    uint64_t nonce;
    uint32_t status;
    uint32_t reserved;
} gd_driver_echo_response;

/* gd_driver_info_response.capabilities bits. */
#define GD_DRIVER_CAP_QUERY_INFO 0x00000001u
#define GD_DRIVER_CAP_ECHO 0x00000002u

/* gd_driver_echo_response.status values. */
#define GD_DRIVER_ECHO_STATUS_OK 0u

/*
 * Request rules (NTSTATUS / Win32 error seen by DeviceIoControl):
 *   QUERY_INFO: input must be empty; output >= sizeof(gd_driver_info_response).
 *   ECHO: input == sizeof(gd_driver_echo_request), header.size_bytes equal to
 *         that size and header.version_major == GD_DRIVER_VERSION_MAJOR;
 *         output >= sizeof(gd_driver_echo_response).
 *   Wrong input length or size field: STATUS_INVALID_PARAMETER / ERROR_INVALID_PARAMETER.
 *   Output too small: STATUS_BUFFER_TOO_SMALL / ERROR_INSUFFICIENT_BUFFER.
 *   Major version mismatch: STATUS_REVISION_MISMATCH / ERROR_REVISION_MISMATCH.
 *   Unknown code: STATUS_INVALID_DEVICE_REQUEST / ERROR_INVALID_FUNCTION.
 *   Handle without read access: ERROR_ACCESS_DENIED (enforced by the I/O manager).
 * Successful calls return exactly sizeof(response) bytes. Minor versions are
 * accepted as long as the fixed request size is unchanged.
 */

/* Include <winioctl.h> in user mode or <ntddk.h> in kernel mode first. */
#if defined(CTL_CODE)
#define GD_IOCTL_QUERY_INFO CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)
#define GD_IOCTL_ECHO CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_READ_ACCESS)
#endif

#if defined(__cplusplus)
static_assert(sizeof(gd_driver_header) == 8, "driver header ABI changed");
static_assert(sizeof(gd_driver_info_response) == 16, "driver info ABI changed");
static_assert(sizeof(gd_driver_echo_request) == 16, "driver request ABI changed");
static_assert(sizeof(gd_driver_echo_response) == 24, "driver response ABI changed");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(gd_driver_header) == 8, "driver header ABI changed");
_Static_assert(sizeof(gd_driver_info_response) == 16, "driver info ABI changed");
_Static_assert(sizeof(gd_driver_echo_request) == 16, "driver request ABI changed");
_Static_assert(sizeof(gd_driver_echo_response) == 24, "driver response ABI changed");
#endif

#endif

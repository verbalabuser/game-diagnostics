#ifndef GD_DRIVER_H
#define GD_DRIVER_H

/* Kernel-only internals. Include after <ntddk.h> and <wdf.h>. */

#include "gd_driver_protocol.h"
#include "gd_validate.h"

#define GD_DRIVER_NT_DEVICE_NAME L"\\Device\\GdDiag"
#define GD_DRIVER_DOS_DEVICE_NAME L"\\DosDevices\\GdDiag"

/* Protected DACL: generic-all for LocalSystem and built-in Administrators only. */
#define GD_DRIVER_DEVICE_SDDL L"D:P(A;;GA;;;SY)(A;;GA;;;BA)"

#define GD_DRIVER_BUILD_ID 20261129u
#define GD_DRIVER_CAPABILITIES (GD_DRIVER_CAP_QUERY_INFO | GD_DRIVER_CAP_ECHO)

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS GdCreateControlDevice(_In_ WDFDRIVER driver);

EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL GdEvtIoDeviceControl;

#endif

#include <ntddk.h>
#include <wdf.h>

#include "gd_driver.h"

static NTSTATUS GdStatusFromCheck(gd_check check) {
    switch (check) {
    case GD_CHECK_OK:
        return STATUS_SUCCESS;
    case GD_CHECK_OUTPUT_TOO_SMALL:
        return STATUS_BUFFER_TOO_SMALL;
    case GD_CHECK_VERSION_MISMATCH:
        return STATUS_REVISION_MISMATCH;
    case GD_CHECK_BAD_INPUT_LENGTH:
    case GD_CHECK_BAD_HEADER_SIZE:
    default:
        return STATUS_INVALID_PARAMETER;
    }
}

static NTSTATUS GdHandleQueryInfo(WDFREQUEST request, size_t input_bytes, size_t output_bytes,
                                  ULONG_PTR* bytes_written) {
    PVOID output;
    NTSTATUS status = GdStatusFromCheck(gd_check_query_info(input_bytes, output_bytes));
    if (!NT_SUCCESS(status)) return status;

    status = WdfRequestRetrieveOutputBuffer(request, sizeof(gd_driver_info_response), &output, NULL);
    if (!NT_SUCCESS(status)) return status;

    gd_fill_query_info((gd_driver_info_response*)output, GD_DRIVER_BUILD_ID, GD_DRIVER_CAPABILITIES);
    *bytes_written = sizeof(gd_driver_info_response);
    return STATUS_SUCCESS;
}

static NTSTATUS GdHandleEcho(WDFREQUEST request, size_t input_bytes, size_t output_bytes,
                             ULONG_PTR* bytes_written) {
    gd_driver_echo_request request_copy;
    PVOID buffer;
    NTSTATUS status = GdStatusFromCheck(gd_check_echo_lengths(input_bytes, output_bytes));
    if (!NT_SUCCESS(status)) return status;

    status = WdfRequestRetrieveInputBuffer(request, sizeof(request_copy), &buffer, NULL);
    if (!NT_SUCCESS(status)) return status;

    /* METHOD_BUFFERED: input and output are the same system buffer. Copy the
       request before validating it and before anything writes the response. */
    RtlCopyMemory(&request_copy, buffer, sizeof(request_copy));
    status = GdStatusFromCheck(gd_check_echo_request(&request_copy));
    if (!NT_SUCCESS(status)) return status;

    status = WdfRequestRetrieveOutputBuffer(request, sizeof(gd_driver_echo_response), &buffer, NULL);
    if (!NT_SUCCESS(status)) return status;

    gd_fill_echo((gd_driver_echo_response*)buffer, request_copy.nonce);
    *bytes_written = sizeof(gd_driver_echo_response);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID GdEvtIoDeviceControl(WDFQUEUE queue, WDFREQUEST request, size_t output_buffer_length,
                          size_t input_buffer_length, ULONG io_control_code) {
    NTSTATUS status;
    ULONG_PTR bytes_written = 0;

    UNREFERENCED_PARAMETER(queue);

    switch (io_control_code) {
    case GD_IOCTL_QUERY_INFO:
        status = GdHandleQueryInfo(request, input_buffer_length, output_buffer_length, &bytes_written);
        break;
    case GD_IOCTL_ECHO:
        status = GdHandleEcho(request, input_buffer_length, output_buffer_length, &bytes_written);
        break;
    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    if (!NT_SUCCESS(status)) bytes_written = 0;
    WdfRequestCompleteWithInformation(request, status, bytes_written);
}

_Use_decl_annotations_
NTSTATUS GdCreateControlDevice(WDFDRIVER driver) {
    DECLARE_CONST_UNICODE_STRING(nt_name, GD_DRIVER_NT_DEVICE_NAME);
    DECLARE_CONST_UNICODE_STRING(dos_name, GD_DRIVER_DOS_DEVICE_NAME);
    DECLARE_CONST_UNICODE_STRING(sddl, GD_DRIVER_DEVICE_SDDL);
    PWDFDEVICE_INIT device_init;
    WDFDEVICE device;
    WDF_IO_QUEUE_CONFIG queue_config;
    NTSTATUS status;

    device_init = WdfControlDeviceInitAllocate(driver, &sddl);
    if (device_init == NULL) return STATUS_INSUFFICIENT_RESOURCES;

    WdfDeviceInitSetDeviceType(device_init, FILE_DEVICE_UNKNOWN);
    /* Apply the DACL to opens of names below the device (\\.\GdDiag\x) too. */
    WdfDeviceInitSetCharacteristics(device_init, FILE_DEVICE_SECURE_OPEN, FALSE);
    WdfDeviceInitSetIoType(device_init, WdfDeviceIoBuffered);

    status = WdfDeviceInitAssignName(device_init, &nt_name);
    if (!NT_SUCCESS(status)) {
        WdfDeviceInitFree(device_init);
        return status;
    }

    /* On failure the control-device init is still owned by the driver. */
    status = WdfDeviceCreate(&device_init, WDF_NO_OBJECT_ATTRIBUTES, &device);
    if (!NT_SUCCESS(status)) {
        WdfDeviceInitFree(device_init);
        return status;
    }

    status = WdfDeviceCreateSymbolicLink(device, &dos_name);
    if (!NT_SUCCESS(status)) goto delete_device;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue_config, WdfIoQueueDispatchSequential);
    queue_config.EvtIoDeviceControl = GdEvtIoDeviceControl;
    status = WdfIoQueueCreate(device, &queue_config, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) goto delete_device;

    WdfControlFinishInitializing(device);
    return STATUS_SUCCESS;

delete_device:
    /* Also removes the symbolic link and any queue parented to the device. */
    WdfObjectDelete(device);
    return status;
}

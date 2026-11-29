#include <ntddk.h>
#include <wdf.h>

#include "gd_driver.h"

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_UNLOAD GdEvtDriverUnload;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#endif

_Use_decl_annotations_
NTSTATUS DriverEntry(PDRIVER_OBJECT driver_object, PUNICODE_STRING registry_path) {
    WDF_DRIVER_CONFIG config;
    WDFDRIVER driver;
    NTSTATUS status;

    WDF_DRIVER_CONFIG_INIT(&config, WDF_NO_EVENT_CALLBACK);
    config.DriverInitFlags = WdfDriverInitNonPnpDriver;
    config.EvtDriverUnload = GdEvtDriverUnload;

    status = WdfDriverCreate(driver_object, registry_path, WDF_NO_OBJECT_ATTRIBUTES, &config, &driver);
    if (!NT_SUCCESS(status)) return status;

    /* On failure, returning the error lets KMDF delete the driver object and
       every child it owns. */
    return GdCreateControlDevice(driver);
}

_Use_decl_annotations_
VOID GdEvtDriverUnload(WDFDRIVER driver) {
    /* The control device, its symbolic link and queue are KMDF children of the
       driver object and are deleted by the framework. Nothing is allocated
       outside KMDF, so there is nothing else to release. */
    UNREFERENCED_PARAMETER(driver);
}

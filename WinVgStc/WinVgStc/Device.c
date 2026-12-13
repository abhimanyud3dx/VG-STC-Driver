/*++

Module Name:

    device.c

Abstract:

    Samsung VG-STC TV camera firmware-loader driver (UMDF 2).

    The cameras (VG-STC2000/3000/4000/5000) contain only a bootloader.
    This driver binds to the bootloader PIDs (04e8:2059/205c/2061/2065),
    uploads the model firmware from %SystemRoot%\System32\drivers\WinVgStc
    into camera RAM from a work item queued on D0 entry, and the camera
    then re-enumerates under its loaded PID as a standard UVC webcam
    handled by the inbox Windows camera driver.

    Protocol logic is shared with the user-mode loader via tvcam_core.h
    (keep the two copies in sync). Reverse-engineered upstream by
    Ondrej Zary (samsung-tvcam-fwloader, GPL-3.0).

Environment:

    User-mode Driver Framework 2

--*/

#include "driver.h"
#include "device.tmh"
#include <stdlib.h>
#include <strsafe.h>

/* ------------------------------------------------------------------ */
/* WDF transport for tvcam_core                                       */
/* ------------------------------------------------------------------ */
typedef struct _WDF_TRANSPORT {
    WDFUSBDEVICE UsbDevice;
    NTSTATUS LastStatus;
} WDF_TRANSPORT;

static int
WinVgStcControlTransfer(
    _In_ void *Ctx,
    _In_ uint8_t BmRequestType,
    _In_ uint8_t BRequest,
    _In_ uint16_t WValue,
    _In_ uint16_t WIndex,
    _In_reads_bytes_opt_(Length) const uint8_t *Data,
    _In_ uint16_t Length
    )
{
    WDF_TRANSPORT *transport = (WDF_TRANSPORT *)Ctx;
    WDF_USB_CONTROL_SETUP_PACKET setupPacket;
    WDF_MEMORY_DESCRIPTOR memoryDescriptor;
    PWDF_MEMORY_DESCRIPTOR memory = NULL;
    WDF_REQUEST_SEND_OPTIONS sendOptions;
    ULONG bytesTransferred = 0;
    NTSTATUS status;

    WDF_USB_BMREQUEST_RECIPIENT recipient =
        (BmRequestType & 0x1f) == TVCAM_REQ_RECIP_INTERFACE
            ? BmRequestToInterface
            : BmRequestToDevice;

    if ((BmRequestType & 0x60) == TVCAM_REQ_TYPE_VENDOR) {
        WDF_USB_CONTROL_SETUP_PACKET_INIT_VENDOR(&setupPacket,
                                                 BmRequestHostToDevice,
                                                 recipient,
                                                 BRequest,
                                                 WValue,
                                                 WIndex);
    } else {
        WDF_USB_CONTROL_SETUP_PACKET_INIT_CLASS(&setupPacket,
                                                BmRequestHostToDevice,
                                                recipient,
                                                BRequest,
                                                WValue,
                                                WIndex);
    }

    if (Data != NULL && Length > 0) {
        WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&memoryDescriptor,
                                          (PVOID)Data,
                                          Length);
        memory = &memoryDescriptor;
    }

    WDF_REQUEST_SEND_OPTIONS_INIT(&sendOptions,
                                  WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&sendOptions,
                                         WDF_REL_TIMEOUT_IN_MS(5000));

    status = WdfUsbTargetDeviceSendControlTransferSynchronously(
        transport->UsbDevice,
        WDF_NO_HANDLE,
        &sendOptions,
        &setupPacket,
        memory,
        &bytesTransferred);

    transport->LastStatus = status;
    if (!NT_SUCCESS(status)) {
        return -1;
    }
    //
    // A no-data transfer reports 0 bytes; the core treats any
    // non-negative result as success for those.
    //
    return (int)bytesTransferred;
}

/* ------------------------------------------------------------------ */
/* Firmware file, installed by the INF next to the driver             */
/* ------------------------------------------------------------------ */
static PUCHAR
WinVgStcReadFirmware(
    _In_ const struct tvcam_camera *Camera,
    _Out_ size_t *Length
    )
{
    CHAR path[MAX_PATH];
    DWORD expanded = ExpandEnvironmentStringsA(
        "%SystemRoot%\\System32\\drivers\\WinVgStc\\", path, sizeof(path));
    if (expanded == 0 || expanded >= sizeof(path)) {
        return NULL;
    }
    if (FAILED(StringCchCatA(path, sizeof(path), Camera->firmware))) {
        return NULL;
    }

    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        TraceEvents(TRACE_LEVEL_ERROR, TRACE_DEVICE,
                    "Cannot open firmware %s, error %lu",
                    path, GetLastError());
        return NULL;
    }

    LARGE_INTEGER size;
    PUCHAR buffer = NULL;
    DWORD read = 0;
    if (GetFileSizeEx(file, &size) &&
        size.QuadPart > 0 && size.QuadPart <= 4 * 1024 * 1024) {
        buffer = (PUCHAR)malloc((size_t)size.QuadPart);
        if (buffer != NULL &&
            (!ReadFile(file, buffer, (DWORD)size.QuadPart, &read, NULL) ||
             read != (DWORD)size.QuadPart)) {
            free(buffer);
            buffer = NULL;
        }
    }
    CloseHandle(file);

    if (buffer != NULL) {
        *Length = read;
    }
    return buffer;
}

/* ------------------------------------------------------------------ */
/* Upload work item: ~21k control transfers for AIT models, so this   */
/* must not block D0 entry / PnP start.                               */
/* ------------------------------------------------------------------ */
VOID
WinVgStcEvtUploadFirmware(
    _In_ WDFWORKITEM WorkItem
    )
{
    WDFDEVICE device = WdfWorkItemGetParentObject(WorkItem);
    PDEVICE_CONTEXT context = DeviceGetContext(device);
    const struct tvcam_camera *camera = context->Camera;
    size_t fwLength = 0;
    PUCHAR firmware;
    WDF_TRANSPORT transport;
    int rc;

    if (camera == NULL || context->AlreadyLoaded) {
        return;
    }

    firmware = WinVgStcReadFirmware(camera, &fwLength);
    if (firmware == NULL) {
        TraceEvents(TRACE_LEVEL_ERROR, TRACE_DEVICE,
                    "%s: firmware file missing/unreadable", camera->name);
        return;
    }
    if (!tvcam_firmware_looks_valid(camera->type, firmware, fwLength)) {
        TraceEvents(TRACE_LEVEL_ERROR, TRACE_DEVICE,
                    "%s: firmware failed sanity check (%lu bytes)",
                    camera->name, (ULONG)fwLength);
        free(firmware);
        return;
    }

    transport.UsbDevice = context->UsbDevice;
    transport.LastStatus = STATUS_SUCCESS;
    rc = tvcam_upload(WinVgStcControlTransfer, &transport,
                      camera->type, firmware, fwLength);
    free(firmware);

    if (rc == TVCAM_OK) {
        TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE,
                    "%s: firmware uploaded, camera will re-enumerate "
                    "as UVC device", camera->name);
    } else {
        TraceEvents(TRACE_LEVEL_ERROR, TRACE_DEVICE,
                    "%s: upload failed, stage %d, NTSTATUS 0x%x",
                    camera->name, rc, transport.LastStatus);
    }
}

NTSTATUS
WinVgStcEvtDeviceD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState
    )
{
    PDEVICE_CONTEXT context = DeviceGetContext(Device);

    UNREFERENCED_PARAMETER(PreviousState);

    //
    // Upload once per arrival. D0 can re-enter on resume; by then a
    // loaded camera has re-enumerated under a different PID and this
    // driver instance is gone. AlreadyLoaded covers the theoretical
    // same-PID case (VG-STC3000 loaded PID is undocumented upstream).
    //
    if (context->Camera != NULL && !context->AlreadyLoaded &&
        InterlockedExchange(&context->UploadAttempted, 1) == 0 &&
        context->UploadWorkItem != NULL) {
        WdfWorkItemEnqueue(context->UploadWorkItem);
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
NTSTATUS
WinVgStcCreateDevice(
    _Inout_ PWDFDEVICE_INIT DeviceInit
    )
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnpPowerCallbacks;
    WDF_OBJECT_ATTRIBUTES deviceAttributes;
    PDEVICE_CONTEXT deviceContext;
    WDFDEVICE device;
    NTSTATUS status;

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpPowerCallbacks);
    pnpPowerCallbacks.EvtDevicePrepareHardware =
        WinVgStcEvtDevicePrepareHardware;
    pnpPowerCallbacks.EvtDeviceD0Entry = WinVgStcEvtDeviceD0Entry;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnpPowerCallbacks);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&deviceAttributes, DEVICE_CONTEXT);

    status = WdfDeviceCreate(&DeviceInit, &deviceAttributes, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    deviceContext = DeviceGetContext(device);
    deviceContext->Camera = NULL;
    deviceContext->AlreadyLoaded = FALSE;
    deviceContext->UploadAttempted = 0;
    deviceContext->UploadWorkItem = NULL;

    WDF_WORKITEM_CONFIG workItemConfig;
    WDF_WORKITEM_CONFIG_INIT(&workItemConfig, WinVgStcEvtUploadFirmware);
    WDF_OBJECT_ATTRIBUTES_INIT(&deviceAttributes);
    deviceAttributes.ParentObject = device;
    status = WdfWorkItemCreate(&workItemConfig, &deviceAttributes,
                               &deviceContext->UploadWorkItem);
    if (!NT_SUCCESS(status)) {
        TraceEvents(TRACE_LEVEL_ERROR, TRACE_DEVICE,
                    "WdfWorkItemCreate failed 0x%x", status);
        return status;
    }

    status = WdfDeviceCreateDeviceInterface(device,
                                            &GUID_DEVINTERFACE_WinVgStc,
                                            NULL);
    if (NT_SUCCESS(status)) {
        status = WinVgStcQueueInitialize(device);
    }
    return status;
}

NTSTATUS
WinVgStcEvtDevicePrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourceList,
    _In_ WDFCMRESLIST ResourceListTranslated
    )
{
    NTSTATUS status;
    PDEVICE_CONTEXT pDeviceContext;
    WDF_USB_DEVICE_SELECT_CONFIG_PARAMS configParams;
    USB_DEVICE_DESCRIPTOR deviceDescriptor;
    UCHAR numInterfaces;

    UNREFERENCED_PARAMETER(ResourceList);
    UNREFERENCED_PARAMETER(ResourceListTranslated);

    pDeviceContext = DeviceGetContext(Device);

    if (pDeviceContext->UsbDevice == NULL) {
#if UMDF_VERSION_MINOR >= 25
        WDF_USB_DEVICE_CREATE_CONFIG createParams;
        WDF_USB_DEVICE_CREATE_CONFIG_INIT(&createParams,
                                          USBD_CLIENT_CONTRACT_VERSION_602);
        status = WdfUsbTargetDeviceCreateWithParameters(
            Device, &createParams, WDF_NO_OBJECT_ATTRIBUTES,
            &pDeviceContext->UsbDevice);
#else
        status = WdfUsbTargetDeviceCreate(Device,
                                          WDF_NO_OBJECT_ATTRIBUTES,
                                          &pDeviceContext->UsbDevice);
#endif
        if (!NT_SUCCESS(status)) {
            TraceEvents(TRACE_LEVEL_ERROR, TRACE_DEVICE,
                        "WdfUsbTargetDeviceCreate failed 0x%x", status);
            return status;
        }
    }

    WDF_USB_DEVICE_SELECT_CONFIG_PARAMS_INIT_MULTIPLE_INTERFACES(
        &configParams, 0, NULL);
    status = WdfUsbTargetDeviceSelectConfig(pDeviceContext->UsbDevice,
                                            WDF_NO_OBJECT_ATTRIBUTES,
                                            &configParams);
    if (!NT_SUCCESS(status)) {
        TraceEvents(TRACE_LEVEL_ERROR, TRACE_DEVICE,
                    "WdfUsbTargetDeviceSelectConfig failed 0x%x", status);
        return status;
    }

    WdfUsbTargetDeviceGetDeviceDescriptor(pDeviceContext->UsbDevice,
                                          &deviceDescriptor);
    pDeviceContext->Camera = tvcam_find_camera(deviceDescriptor.idVendor,
                                               deviceDescriptor.idProduct);
    if (pDeviceContext->Camera == NULL) {
        TraceEvents(TRACE_LEVEL_ERROR, TRACE_DEVICE,
                    "Unsupported device %04x:%04x",
                    deviceDescriptor.idVendor,
                    deviceDescriptor.idProduct);
        return STATUS_NOT_SUPPORTED;
    }

    //
    // Bootloader interface counts: AIT models expose 4, the MAX
    // model 1. Loaded firmware exposes 6. If we ever bind to an
    // already-loaded camera, do not upload again (avoids a
    // re-enumeration loop if a model keeps its PID after loading).
    //
    numInterfaces =
        WdfUsbTargetDeviceGetNumInterfaces(pDeviceContext->UsbDevice);
    pDeviceContext->AlreadyLoaded =
        (pDeviceContext->Camera->type == TVCAM_AIT)
            ? (numInterfaces > 4)
            : (numInterfaces > 1);

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE,
                "%s (04e8:%04x), %u interfaces, alreadyLoaded=%d",
                pDeviceContext->Camera->name,
                pDeviceContext->Camera->product,
                numInterfaces,
                pDeviceContext->AlreadyLoaded);

    return STATUS_SUCCESS;
}

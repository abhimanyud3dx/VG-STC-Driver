/*++

Module Name:

    device.h

Abstract:

    Samsung VG-STC TV camera firmware-loader driver (UMDF 2).
    Binds only to the bootloader PIDs; on D0 entry it uploads the
    camera firmware to RAM, the camera re-enumerates as a UVC
    webcam, and this driver unloads. No user-mode loader to run.

Environment:

    User-mode Driver Framework 2

--*/

#include "tvcam_core.h"

EXTERN_C_START

typedef struct _DEVICE_CONTEXT
{
    WDFUSBDEVICE UsbDevice;
    const struct tvcam_camera *Camera;  // identified in PrepareHardware
    BOOLEAN AlreadyLoaded;              // interface count says FW is up
    LONG UploadAttempted;               // upload once per arrival
    WDFWORKITEM UploadWorkItem;

} DEVICE_CONTEXT, *PDEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT, DeviceGetContext)

NTSTATUS
WinVgStcCreateDevice(
    _Inout_ PWDFDEVICE_INIT DeviceInit
    );

EVT_WDF_DEVICE_PREPARE_HARDWARE WinVgStcEvtDevicePrepareHardware;
EVT_WDF_DEVICE_D0_ENTRY WinVgStcEvtDeviceD0Entry;
EVT_WDF_WORKITEM WinVgStcEvtUploadFirmware;

EXTERN_C_END

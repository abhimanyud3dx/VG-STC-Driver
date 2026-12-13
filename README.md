# Samsung VG-STC TV Camera Driver (Windows)

Supported cameras: **VG-STC2000, VG-STC3000, VG-STC4000, VG-STC5000**
(the Skype TV cameras). They contain only a bootloader - firmware
must be uploaded to RAM on every plug-in, after which the camera
re-enumerates as a standard UVC webcam + microphone.

There are two ways to make that automatic. **Option A works today;
Option B is a real driver but needs Microsoft signing to install.**

## Option A - auto-load service (recommended, installable today)

Source: https://github.com/abhimanyud3dx/samsung-tvcam-fwloader
(see `README-WINDOWS.md` there).

1. Plug the camera in. With [Zadig](https://zadig.akeo.ie/)
   (Options → List All Devices), bind **only the bootloader device**
   to **WinUSB**:

   | Camera | Bind this | Never bind (loaded UVC) |
   |---|---|---|
   | VG-STC2000 | `04e8:2059` | `04e8:205a` |
   | VG-STC3000 | `04e8:205c` | unknown yet |
   | VG-STC4000 | `04e8:2061` | `04e8:2062` |
   | VG-STC5000 | `04e8:2065` | `04e8:2066` |

   Do not replace drivers for other `04e8` devices (phones, the
   loaded camera) - that breaks them.
2. Run `install.ps1` as Administrator from the release folder.
   This installs an auto-start service; firmware now loads on every
   plug-in and at boot. Nothing to run manually ever again.
3. Open Windows Camera / Zoom / Teams - camera and mic should be
   there. Log: `%ProgramData%\VG-STC-FWLoader\loader.log`.

The old `VG-STC-FWLoader v1.0.zip` in this repo is the previous
manual loader, kept for reference.

## Option B - UMDF driver (`WinVgStc/`)

A real UMDF 2 driver: binds the bootloader PIDs in its INF, uploads
the model firmware from a work item on D0 entry
(`Device.c`, protocol shared via `tvcam_core.h`), and the camera
re-enumerates as UVC under the inbox driver. No Zadig, no service -
*if* it can be installed.

**Signing is the catch.** Stock Windows 10/11 will not install an
unsigned driver package. To deploy Option B you need one of:

- **Test signing** (development only): build with Visual Studio +
  WDK, `bcdedit /set testsigning on`, install the test-signed
  package with `pnputil /add-driver WinVgStc.inf /install`.
- **Microsoft attestation signing** (distribution): EV code-signing
  certificate + Partner Center hardware submission. This is the
  only route to a normal double-click install for other people.

Until then Option A is the practical driver-equivalent: one-time
WinUSB binding + service, then plug-and-play.

## Credits

- Original Linux firmware loader and protocol:
  [Ondrej Zary](https://github.com/ondrej-zary/samsung-tvcam-fwloader)
  (GPL-3.0)
- Windows port, service and UMDF driver: Abhimanyu
- Firmware blobs are Samsung's, extracted from TV software upstream.

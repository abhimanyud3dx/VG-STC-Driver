WinVgStc - Samsung VG-STC TV camera firmware-loader driver (UMDF 2)

Binds the bootloader PIDs USB\VID_04E8&PID_2059/205C/2061/2065.
On D0 entry a work item uploads the model firmware (installed by
the INF to %SystemRoot%\System32\drivers\WinVgStc) to camera RAM;
the camera re-enumerates as a UVC webcam under the inbox driver.

Build: Visual Studio + WDK, open ..\WinVgStc.sln, build x64.
Install (test-signed dev machine only):
  bcdedit /set testsigning on   (reboot)
  pnputil /add-driver WinVgStc.inf /install
Distribution requires Microsoft attestation signing.
See the repo README for the installable-today service alternative.

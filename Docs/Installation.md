# Installation

AlderLakeAudio 0.1.0 supports only the validated Intel x86_64 macOS Sequoia
configuration: Intel 8086:51C8, subsystem 1462:13FE, Realtek ALC256
10EC:0256 / 1462:13FE, layout 200, and the verified two-channel Alder Lake
PDM microphone topology.

## Prerequisites

Use OpenCore with Lilu before AppleALC, followed by the supplied AppleALC.kext
and TGLDmic.kext. Set AppleALC layout-id to `200`. Enable the TGLDmic service
boot argument required by the bundled driver: `-tgldmicmsisvc`. Do not install
another AppleALC build alongside this AppleALC.kext. Do not install the kexts
through this package and do not allow the package to modify EFI.

Copy `Kexts/AppleALC.kext` and `Kexts/TGLDmic.kext` to a recovery-safe OpenCore
EFI configuration, update `Kernel -> Add`, and reboot only after preserving a
known-working EFI. The supplied kexts are not live-loadable replacements.

## Userspace installation

After booting the matching kext pair, open `AlderLakeAudio.pkg` with Installer.
The package verifies Intel x86_64, Darwin 24, and the Alder Lake controller. It
installs the TGLDmic HAL plug-in, `audioservice`, and one LaunchAgent. Log out
and back in if no Aqua session exists during installation. The LaunchAgent then
starts at login. AudioService only reads headset status and changes the default
input when the physical jack state changes. AppleHDA retains output switching.

## Upgrade and removal

Install a newer `AlderLakeAudio.pkg` over a prior version. It replaces only
project-owned userspace paths. Run `Uninstall-AlderLakeAudio.pkg` to stop the
service for the active console user and remove the HAL, service, LaunchAgent,
and project receipt. It never changes EFI or removes kexts. Remove the two
kexts from the recovery-safe OpenCore configuration separately, then reboot.

## Known limitations

TRRS detection uses read-only pin sense with one bounded recheck. A state with
insufficient microphone evidence is treated as headphones or unknown, never as
confirmed headset microphone availability. TRS and sleep/wake need physical
validation on the target. Changing the default input can interrupt an active
Voice Memos recording; AudioService does not create a virtual microphone.

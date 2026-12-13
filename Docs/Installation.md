# Installation

AlderLakeAudio supports the validated Intel x86_64 macOS Sequoia 15.x
configuration: Intel 8086:51C8 with PCI subsystem 1462:13FE, Realtek ALC256
10EC:0256 / 1462:13FE, AppleALC layout 200, and the verified two-channel Alder
Lake PDM microphone topology.

## OpenCore prerequisites

Install the release `AppleALC.kext` and `TGLDmic.kext` through OpenCore before
installing the userspace package. Put Lilu before AppleALC, use layout-id `200`,
and retain `-tgldmicmsisvc` in boot arguments. Do not install another AppleALC
build alongside this AppleALC.kext.

Use a recovery-safe EFI configuration. The package never mounts or edits EFI,
OpenCore configuration, kernel collections, or system security settings. The
kexts are not live-replacement components. Reboot after changing EFI.

## Install, upgrade, and repair

Open `AlderLakeAudio.pkg` with the macOS Installer. The native Installer shows
its license terms, checks Intel x86_64, macOS Sequoia, and the supported audio
controller/subsystem, then installs the HAL, AudioService, LaunchAgent, legal
materials, and removal utility on the local system volume.

A restart is required after fresh installation, an upgrade, or a same-version
reinstallation. Reinstalling the same package is the supported repair method
for missing or damaged project-owned userspace files. Installing a newer
package replaces the project-owned HAL bundle and userspace payload without
changing EFI.

The package is unsigned and not notarized. If macOS asks for approval, use the
standard Sequoia System Settings privacy and security controls to approve the
Installer. Do not disable Gatekeeper or lower system security settings.

## Removal

Run the installed utility from Terminal:

```sh
sudo "/Library/Application Support/AlderLakeAudio/uninstall.sh"
```

It stops project-owned AudioService jobs it can find in active GUI domains,
removes the LaunchAgent, HAL plug-in, AudioService, legal materials, removal
utility, and package receipt. Restart macOS after removal. It does not remove
AppleALC.kext or TGLDmic.kext from OpenCore; remove those separately from the
recovery-safe EFI configuration and reboot.

## Background item

AudioService runs as one user LaunchAgent at
`/Library/LaunchAgents/com.asaadkhan.alderlakeaudio.service.plist`. macOS may
show one Allow in the Background notification after installation or a meaningful
update. The service label and executable path remain stable across ordinary
boots. If notifications repeat without an installation or update, collect the
output of `sudo sfltool dumpbtm` and the AudioService unified log before
changing any Background Task Management settings.

## Builds and releases

Verify the SHA-256 checksum published with the release archive before use.
Build from source on Intel macOS Sequoia with Xcode 16.3 or the explicitly
selected CI toolchain:

```sh
./Scripts/build.sh
```

The build creates `AlderLakeAudio-<version>-Sequoia-x86_64.zip` with the two
OpenCore kexts, one native userspace installer, installation guide, licence,
notice, third-party licences, release manifest, and checksums.

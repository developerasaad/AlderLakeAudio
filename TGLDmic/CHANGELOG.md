# Changelog

Changes to TGLDmic within AlderLakeAudio. The release history of the whole project is in [../CHANGELOG.md](../CHANGELOG.md).

## AlderLakeAudio 0.1.4

- `-tgldmicservice` enables the capture service. `-tgldmicmsisvc` is still accepted for the same service; both are read in one place, so setting both has the same effect as setting one.
- `MsiDmicProfile.hpp` is now `DmicHardwareProfile.hpp` (namespace `DmicHardware`), and the MSI-prefixed members, functions and constants are renamed after what they do, for example `captureServiceEnabled`, `hardwareMatched` and `kTGLDmicProfileDmicHardware`. The test files `host_capture_script.cpp`, `test_hardware_profile.py` and `fixtures/supported-hardware-nhlt.bin` replace their MSI-named predecessors; the NHLT table bytes are unchanged.
- Log messages, failure reasons and the `AccessPolicy` value use operational terms (`capture-service-setup`, `restricted DSP register access`). The registry key names, the interface version (3), the getInfo layout, profile id 3, the device UIDs and the bundle identifiers are unchanged.

## AlderLakeAudio 0.1.2

- The kext matches only the Alder Lake controller `8086:51C8`. Before, it matched eight Intel controllers.
- Removed the Acer Aspire 5 profile, the Tiger Lake and Comet Lake paths, their firmware symbols, boot arguments and diagnostic capture modes, and the access-guard policy only they used.
- The HAL accepts only the MSI 2-channel ring and publishes only the MSI device UID. The 4-channel ChannelMode preference and `tgldmic-probe` are removed.
- The interface version (3), the getInfo layout, the bundle identifiers and `-tgldmicmsisvc` are unchanged. Profile ids 1 and 2 stay reserved.
- The C++ host tests run in the build.

## Kernel extension 0.5.2, HAL plug-in 0.5.3

- Restricted to the Alder Lake controller `8086:51C8`, subsystem `1462:13FE`, with a two-channel PDM microphone.
- Embeds the pinned Intel-signed `sof-adl.ri` firmware (Sound Open Firmware 2.2.0-57864) and checks its SHA-256 before use.
- The earlier upstream history is in Git.

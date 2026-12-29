# Changelog

## 0.2.0

The bundled audio drivers are gone. AlderLakeAudio is now only AudioService, running on upstream AppleALC and IntelSSTDMIC. If you have 0.1.x installed, uninstall it and change your OpenCore setup first; `Docs/Installation.md` has the steps.

- Use upstream AppleALC 1.9.8 (layout 88) and IntelSSTDMIC 1.0.8 (layout 7) instead of the bundled AppleALC layout 200 and TGLDmic.
- Fix the missed headset mic. Pin 0x19 reports a newly inserted mic only while its input is enabled, and AppleHDA leaves it disabled when idle. AudioService now enables input briefly on insertion, and after an unplug to clear a leftover mic reading. It writes only the pin widget control of node 0x19, only when the pin is parked, and restores it only if unchanged. Earlier releases only read the codec.
- Replace the fixed 300 ms wait and 700 ms recheck with an immediate check that reads the mic pin every 10 ms for up to 2 s.
- Keep the selected input across sleep and wake unless the jack state changed.
- Find the two inputs by their AppleHDA data sources.
- Remove unused parts: output-routing rules, unused types, codec verb 0xF1C and an unread test fixture.
- Build one Swift target from the repository root.
- Publish the installer itself with a `.sha256` file. There's no ZIP archive or separate `Uninstall.sh` any more, and the old drivers' license texts no longer ship; `NOTICE` records where they are.
- Add the hardware notes and diagnostic tools.
- Tested on my laptop for plugging and unplugging. Sleep and wake are still untested.

## 0.1.4

- TGLDmic's capture service is enabled with the boot argument `-tgldmicservice`. The earlier name `-tgldmicmsisvc` is still accepted and enables the same service, so existing OpenCore configurations need no change.
- Source files, identifiers, log messages and test names describe what the code does instead of carrying an `MSI` prefix. `MsiDmicProfile.hpp` is now `DmicHardwareProfile.hpp`, and the NHLT test table is `supported-hardware-nhlt.bin` with unchanged contents. Hardware identification and capture provenance still name the MSI Modern 14 C12MO.
- AudioService logs `hardware identity verified` and reports an unsupported machine as `hardwareIdentityMismatch`.
- The TGLDmic IORegistry diagnostic keys (`Msi*`, `NhltMsiEp0Match`), the diagnostic boot arguments `-tgldmicmsiboot` and `-tgldmicmsicap`, the interface version (3), profile id 3, the device UIDs, the firmware and the IPC3 script are unchanged.

## 0.1.3
- The standalone `alc-verb` command-line tool, its GPL-licensed sources and its Xcode target are removed, together with `Tools/dump_coeff.sh`, which ran it. No release contained the tool. The AppleALC kext and its `ALCUserClient` interface are unchanged.
- AudioService's AppleALC user-client connection and hardware identity walk are rewritten from AppleALC's interface, and the provider class constant is renamed `alcUserClientProviderClass`. Behaviour is unchanged.
- `NOTICE` records the MicFix history, the rewrite and the removed GPL material.
## 0.1.2

- TGLDmic matches only the Alder Lake controller `8086:51C8`. The Acer Aspire 5, Tiger Lake and Comet Lake code paths, their firmware symbols, boot arguments and diagnostic modes are removed. The MSI capture service, its hardware gates and the kext-to-HAL interface are unchanged.
- The TGLDmic HAL plug-in accepts only the MSI 2-channel ring and publishes only the MSI device.
- AppleALC no longer builds the unused AppleALCU variant. The AppleALC kext code is unchanged.
- The TGLDmic C++ host tests run in every build.
- Copyright headers and `NOTICE` record the origin of each file: upstream code keeps its BSD-3-Clause license, and project-added files are covered by `LICENSE`.

## 0.1.1

First public release.

- Audio for the MSI Modern 14 C12MO on macOS Sequoia: internal speakers, headphones and headsets with native output switching, the internal digital microphone, the headset microphone and automatic input selection.
- AppleALC is specialized for the Realtek ALC256 with layout 200 on the Intel Alder Lake controller (`8086:51C8`, subsystem `1462:13FE`).
- TGLDmic is specialized for the Alder Lake digital microphone and embeds the pinned Intel-signed `sof-adl.ri` firmware.
- AudioService is a single LaunchAgent that selects the default input from read-only codec queries.
- Native installer with welcome, license and conclusion pages written as RTF, a macOS and hardware check, and a required restart.
- `uninstall.sh` is installed with the package and is also included in the release archive as `Uninstall.sh`. It removes only what AlderLakeAudio installed.
- Lilu and MacKernelSDK are fetched once at pinned revisions into `.dependencies/`, or into the location set by `ALDERLAKE_AUDIO_DEPS`.
- GitHub Actions builds and verifies every change and publishes tagged releases with a SHA-256 checksum.

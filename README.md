# AlderLakeAudio

Audio for the MSI Modern 14 C12MO running macOS Sequoia with OpenCore.

I started this project to get the speakers, headphone jack and both microphones working together on this laptop. It uses a custom AppleALC layout for the Realtek ALC256, an adaptation of TGLDmic for the internal digital microphone, and a background service to switch between the two microphones.

**[Download the latest release](https://github.com/developerasaad/AlderLakeAudio/releases/latest)**

## Status and supported hardware

AlderLakeAudio is **tested and working on the MSI Modern 14 C12MO running macOS Sequoia**. It is built for that one configuration and does not support Alder Lake laptops in general.

| Requirement | Value |
|---|---|
| Computer | MSI Modern 14 C12MO (board MS-14J1) |
| HD Audio controller | Intel Alder Lake PCH-P, PCI ID `8086:51C8`, subsystem `1462:13FE` |
| Codec | Realtek ALC256, `10EC:0256`, subsystem `1462:13FE` |
| Architecture | Intel x86_64 |
| macOS | Sequoia 15.x |
| Boot loader | OpenCore |

The installer and the background service both check the controller and codec identity. They refuse to run on other hardware.

## Working audio

- Internal speakers
- 3.5 mm jack output, with native switching between the speakers and the jack
- Internal digital microphone
- Headset microphone on the 3.5 mm jack
- Automatic input selection: the headset microphone when one is detected on the jack, otherwise the internal microphone

## How it works

The internal microphone on this laptop is connected to the Intel Smart Sound DSP, not to the Realtek codec. An AppleALC layout can handle the speakers, headphone jack and headset microphone, but it cannot drive the internal digital microphone on its own.

AppleALC and AppleHDA handle the analog audio. TGLDmic boots the Intel DSP firmware and exposes the internal microphone to CoreAudio. AudioService detects whether a headset microphone is connected and changes the default input accordingly.

## Installation

Installation has two parts: two kernel extensions loaded by OpenCore, and one macOS installer package. Full details are in [Docs/Installation.md](Docs/Installation.md).

1. Download `AlderLakeAudio-<version>-Sequoia-x86_64.zip` and its `.sha256` file from [Releases](https://github.com/developerasaad/AlderLakeAudio/releases/latest). Verify the download and extract it:

   ```sh
   shasum -a 256 -c AlderLakeAudio-<version>-Sequoia-x86_64.zip.sha256
   ```

2. Add the kernel extensions to your OpenCore EFI folder. Copy `Kexts/AppleALC.kext` and `Kexts/TGLDmic.kext` to `EFI/OC/Kexts`, then configure `config.plist`:

   - `Kernel` > `Add`: load Lilu first, then `AppleALC.kext`, then `TGLDmic.kext`. Lilu is a separate download.
   - Remove any other AppleALC, AppleALCU or VoodooHDA kext, and any other audio layout injection.
   - `DeviceProperties` > `Add`: on the HD Audio controller (normally `PciRoot(0x0)/Pci(0x1F,0x3)`), set `layout-id` to `200` as the data value `C8000000`. The boot argument `alcid=200` is an equivalent alternative.
   - `NVRAM` > `Add` > `7C436110-AB2A-4BBB-A880-FE41995C9F82` > `boot-args`: add `-tgldmicservice`. The microphone driver stays inactive without it. Configurations that already use the earlier name `-tgldmicmsisvc` keep working and need no change.

   Keep a working backup EFI before changing OpenCore, then restart.

3. Open `AlderLakeAudio.pkg`. The installer is not signed with an Apple Developer ID and is not notarized, so macOS blocks the first launch. Open **System Settings > Privacy & Security** and choose **Open Anyway**. Do not disable Gatekeeper or other security settings.

4. Accept the license, install, and restart macOS when the installer asks.

The package installs the microphone plug-in and the background service. It never changes EFI, OpenCore or macOS security settings.

After the first installation, macOS may show one **Allow in the Background** notification for AlderLakeAudio. Allow it.

## Updating and repairing

To update, replace both kexts in your OpenCore EFI folder with the versions from the new release, run the new `AlderLakeAudio.pkg`, and restart.

To repair missing or damaged userspace files, run the same release's `AlderLakeAudio.pkg` again and restart. Reinstalling does not change EFI.

## Uninstallation

To remove the userspace components, run this command in Terminal:

```sh
sudo "/Library/Application Support/AlderLakeAudio/uninstall.sh"
```

If the installed copy is missing, run `Uninstall.sh` from the extracted release archive instead:

```sh
sudo ./Uninstall.sh
```

Then remove the OpenCore changes yourself. The uninstaller never edits EFI.

1. Delete the `AppleALC.kext` and `TGLDmic.kext` files and their `Kernel` > `Add` entries.
2. Remove the `layout-id` value `200` and the `-tgldmicservice` boot argument (or `-tgldmicmsisvc`, its earlier name).
3. Restore your previous AppleALC kext and configuration, if you had one.
4. Restart macOS.

See [Docs/Installation.md](Docs/Installation.md) for details.

## Known limitations

- Only the hardware in the table above is supported. Other Alder Lake systems, other codecs and other subsystem IDs are not.
- Only macOS Sequoia is supported. Other macOS versions are not.
- The kernel extensions require OpenCore. They are not installed by the package and cannot be loaded without it.
- The installer package is not signed with a Developer ID and is not notarized.
- Switching the default input device can interrupt a recording that is already in progress, for example in Voice Memos.
- The 3.5 mm jack has been tested only with wired earphones that include a microphone. Headphones without a microphone, standalone microphones and other headsets have not been tested.

## Components

| Component | What's included |
|---|---|
| [AppleALC](AppleALC/README.md) | Upstream kext with custom layout 200, platform and pin configurations for the MSI. The kernel extension source is unchanged from its upstream baseline. |
| [TGLDmic](TGLDmic/README.md) | Adapted from TGLDmic-Enhanced, with the hardware profile and capture path tailored to this laptop. Includes the kernel extension and CoreAudio HAL plug-in. |
| AudioService | A background service that reads codec pin state and selects the default input. It does not capture or modify audio. |
| Installer and build scripts | Package the components together and handle installation, hardware checks and release builds. |

[Docs/Architecture.md](Docs/Architecture.md) describes how the parts interact.

## Building from source

Most users should install the official release. Build requirements, dependency handling and the release process are in [Docs/Building.md](Docs/Building.md).

## Acknowledgements and licensing

AlderLakeAudio builds on the work of others:

- [AppleALC](https://github.com/acidanthera/AppleALC), [Lilu](https://github.com/acidanthera/Lilu) and [MacKernelSDK](https://github.com/acidanthera/MacKernelSDK) by vit9696 and the Acidanthera contributors.
- [TGLDmic](https://github.com/labrouss/TGLDmic) by Konstantinos (labrouss) and contributors, and [TGLDmic-Enhanced](https://github.com/rodrigosalesf/TGLDmic-Enhanced) by rodrigosalesf, which already implemented Alder Lake digital microphone support for the Acer Aspire 5.
- [Sound Open Firmware](https://github.com/thesofproject/sof-bin) by Intel and the SOF community.
- [MicFix](https://github.com/WingLim/MicFix) by WingLim, an early technical reference for AudioService. [NOTICE](NOTICE) records which parts it influenced and how they were rewritten.

AlderLakeAudio's original code is source-available. The third-party components retain their own licenses.

Official compiled releases may be installed and used for personal, non-commercial use. The original source code and documentation of this project, including the files it added to TGLDmic and its modifications to TGLDmic files, are copyright (c) 2026 Asaad Khan, all rights reserved. AppleALC, TGLDmic and the Intel firmware keep their own licenses. [NOTICE](NOTICE) lists which parts come from which project. See also [LICENSE](LICENSE) and [LICENSES](LICENSES/).

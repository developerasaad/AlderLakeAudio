# TGLDmic-Enhanced — Acer Aspire 5 Intel SST Digital Microphone for macOS

**Alder Lake Hackintosh internal microphone fix · Acer Aspire 5 A515-57 · Intel Smart Sound Technology (SST) · Realtek ALC256 · macOS Tahoe**

[Download final release v1.0.0](https://github.com/rodrigosalesf/TGLDmic-Enhanced/releases/tag/v1.0.0) | [Português (Brasil)](README.pt-BR.md) | [Installation](docs/INSTALL-ACER.md) | [Changelog](CHANGELOG.md)

TGLDmic-Enhanced is an unofficial open-source kernel extension and CoreAudio HAL plug-in for the internal digital microphone (DMIC) on the Acer Aspire 5 A515-57 with Intel Alder Lake-H. It addresses the common Hackintosh problem where AppleALC enables speakers but the built-in microphone is missing, silent or cannot be used by Siri and Dictation. The microphone array is connected to the Intel Smart Sound DSP rather than directly to the Realtek HDA codec. The driver boots Intel-signed Sound Open Firmware (SOF) and exposes its PCM capture as a standard macOS input.

## Validated hardware and software

| Item | Validated configuration |
|---|---|
| Laptop | Acer Aspire 5 A515-57 |
| CPU | Intel Core i5-12450H (12th Gen Alder Lake-H) |
| Intel SST PCI | 8086:51C8 |
| PCI subsystem | 1025:1616 (Acer) |
| HDA codec | Realtek ALC256 (10EC:0256) |
| HDA configuration | AppleALC 1.9.9, layout-id 56, SimpleHDA 1.0.2 |
| macOS | Tahoe 26.7.3, build 25G342, x86_64 |
| Bootloader | OpenCore |
| Graphics coexistence | WhateverXe Enhanced 0.8.6 loaded during tests |
| DSP | Intel cAVS 2.5, SOF 2.2.0-57864, IPC3 ABI 3.22.1 |
| Input | 2 channels, 48 kHz, S32_LE DMA; Float32 stereo CoreAudio |
| Release | v1.0.0 bundle: kext 0.5.2, HAL 0.5.3 |

**Exact hardware match required for Alder Lake.** Other Acer Aspire 5 models, other ALC256 laptops, Raptor Lake, Alder Lake-P/U/N and other macOS versions are not certified by this release. Original Tiger Lake / Comet Lake code is retained but not revalidated by this project.

## What works on the reference laptop

- Internal microphone recognized as Built-in / Internal Microphone (TGLDmic), native input source `imic`.
- Real voice recording and playback, clean audio by user evaluation.
- Input level meter, software volume and mute.
- Siri when activated manually, and macOS Dictation.
- Internal speakers alongside microphone capture, including observed concurrent HDA output activity.
- On-demand DSP boot, repeated capture sessions and clean DSP power-down.
- Native 48 kHz stereo profile derived from the reference laptop's Linux SOF IPC3 evidence (not the HP four-channel profile).

## Known limitations — read before installing

- 3.5 mm headphone jack exhibited crackle / did not work correctly in RC2; not investigated or fixed. This is a microphone driver, not an ALC256 headphone fix.
- Hands-free “Hey Siri” setting was absent on the reference Hackintosh; manual Siri works. Wake-word activation is not supported or promised.
- Sleep/wake, long-duration recording, all apps and other hardware were not validated. No guarantee of exclusive HDA descriptor ownership; a kernel driver shares the audio controller with existing drivers. Use a backup bootable EFI; do not unload the kext live.
- HAL is ad-hoc signed, not Apple-notarized. This project does not require additional changes to SIP/TCC/AMFI in the validated configuration. Do not disable protections merely to force installation.
- No automatic system microphone selection or background recording. macOS permissions still apply.

## Install

Download **TGLDmic-Enhanced-v1.0.0-Acer.zip** from [Releases](https://github.com/rodrigosalesf/TGLDmic-Enhanced/releases). Extract it. Verify the checksum and follow [the full guide](docs/INSTALL-ACER.md).

1. Back up your working EFI; use a bootable test EFI first.
2. Add the bundled `TGLDmic.kext` to `EFI/OC/Kexts` and enable it in OpenCore `Kernel > Add` after AppleALC (normal OC Snapshot). Do not replace your audio or graphics kexts.
3. Add `-tgldmicadlsvc` to existing boot-args. Remove conflicting TGLDmic diagnostic flags such as `-tgldmicadlcap`, `-tgldmicadlboot` and `-tgldmicoff`. Reboot; allow at least 30 seconds for observation.
4. From the extracted directory run `bash install.sh` to install the CoreAudio HAL. It verifies the loaded kernel service and package checksums, and backs up an existing HAL before replacement.
5. In System Settings > Sound > Input choose **Internal Microphone (TGLDmic)**. Grant microphone access to apps normally.

Remove via `bash uninstall.sh`, then boot your original EFI (or remove/disable TGLDmic and its boot argument). `-tgldmicoff` is the emergency disable flag. Keep an EFI backup; no live kext unload.

## How it works

PDM microphones → Intel SST DSP (SOF IPC3) → HDA DMA ring → TGLDmic.kext → read-only IOUserClient → TGLDmic.driver → CoreAudio apps.

The Acer profile uses two channels, 8-byte frames, a 65,536-byte ring and 16,384-byte periods. The kernel restricts the Acer service to root or the dedicated CoreAudio user; the HAL preserves normal app permission flow. The input-source selector advertises `imic` via public CoreAudio APIs. No Apple identity spoof or proprietary Windows driver binary is distributed.

## Build / development

On Intel macOS with Xcode CLI tools and MacKernelSDK:
```sh
python3 tools/verify-adl-firmware.py /tmp/sof-adl.ri --fetch
make -C kext SDK=/path/to/MacKernelSDK FW_ADL=/tmp/sof-adl.ri
make -C hal
```
See [architecture](docs/ARCHITECTURE.md), [RC1](docs/ACER-RC1.md), [RC2](docs/ACER-RC2.md), [RC3](docs/ACER-RC3.md). The final bundle preserves the physically validated RC2 kernel and RC3 HAL source. Build and host checks do not replace hardware validation.

## Troubleshooting / search keywords

Acer Aspire 5 A515-57 microphone not working macOS; Acer Aspire 5 Hackintosh microphone fix; ALC256 internal mic not detected; Intel SST microphone macOS Tahoe; Intel Smart Sound Technology digital microphone; Alder Lake DMIC macOS; 8086:51C8 1025:1616; AppleALC layout-id 56 no microphone; SimpleHDA internal mic; CoreAudio HAL; SOF IPC3; Siri microphone Hackintosh; macOS Dictation; OpenCore laptop microphone; i5-12450H microphone; microfone interno Acer Aspire 5 Hackintosh; microfone ALC256 não funciona macOS.

## Credits and licensing

Enhanced development: [rodrigosalesf](https://github.com/rodrigosalesf). Original [TGLDmic by labrouss](https://github.com/labrouss/TGLDmic) and contributors; [Sound Open Firmware](https://github.com/thesofproject), Intel, Linux SOF; [Acidanthera](https://github.com/acidanthera) (MacKernelSDK, OpenCore, AppleALC); [LatSOFAudio](https://github.com/shubhambanekar/LatSOFAudio) and acp6x-pdm-macos for CoreAudio selector research. Original BSD-3-Clause [LICENSE](LICENSE) retained. Intel SOF binaries remain under their separate Intel license; distribution includes applicable license texts. Unofficial project, not affiliated with Apple, Intel, Acer or Realtek.

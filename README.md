# AlderLakeAudio

Audio for the MSI Modern 14 C12MO running macOS Sequoia with OpenCore.

I started this project to get the speakers, headphone jack and both microphones working together on this laptop. Releases up to 0.1.4 did that with their own AppleALC layout and digital microphone driver. Upstream AppleALC and IntelSSTDMIC cover the drivers now, so what's left is a small background service. It switches between the internal and headset microphones and works around one codec quirk that made headsets show up as headphones.

**[Download the latest release](https://github.com/developerasaad/AlderLakeAudio/releases/latest)**

If you have 0.1.x installed, follow [Moving from 0.1.x](Docs/Installation.md#moving-from-01x) first. The old driver stack is on the [`legacy`](https://github.com/developerasaad/AlderLakeAudio/tree/legacy) branch.

## Requirements

| | |
|---|---|
| Computer | MSI Modern 14 C12MO (MS-14J1) |
| HD Audio controller | Intel Alder Lake PCH-P, `8086:51C8`, subsystem `1462:13FE` |
| Codec | Realtek ALC256, `10EC:0256`, subsystem `1462:13FE` |
| macOS | Sequoia, Intel x86_64 |

Installed through OpenCore:

- [Lilu](https://github.com/acidanthera/Lilu) 1.7.3
- [AppleALC](https://github.com/acidanthera/AppleALC) 1.9.8, layout 88, with codec verbs enabled (`alcverbs=1` boot argument or `alc-verbs` device property)
- [IntelSSTDMIC](https://github.com/qqaoshi888/IntelSSTDMIC) 1.0.8, `-sstdmiclayout=7`

These are the versions I tested. There was no Lilu 1.7.3 release at the time, so I used the [Dortania nightly build](https://github.com/dortania/build-repo/releases/tag/Lilu-0249c3a) of commit `0249c3a`.

The installer and the service both check the hardware and refuse to run on anything else.

## What the service does

AppleALC handles the speakers, headphone jack and headset mic. IntelSSTDMIC brings up the internal digital mic. AudioService watches the jack and selects the default input:

- headset plugged in: headset mic
- headphones or nothing: internal mic

It doesn't touch the output, doesn't record audio, leaves an external input alone and keeps a built-in input you picked yourself until the jack changes.

On this laptop the headset mic pin only reports a newly plugged mic while input is enabled on it, and AppleHDA leaves it disabled when idle. The service enables it briefly to check, then puts it back. [Docs/Hardware.md](Docs/Hardware.md) has the measurements.

## Installation

1. Set up the drivers in OpenCore and check that both microphones show up.
2. Download the `.pkg` and its `.sha256` file from [Releases](https://github.com/developerasaad/AlderLakeAudio/releases/latest) and check them with `shasum -a 256 -c`.
3. Open the package and restart.

[Docs/Installation.md](Docs/Installation.md) has the details.

To remove the service:

```sh
sudo "/Library/Application Support/AlderLakeAudio/uninstall.sh"
```

The package and uninstaller never touch EFI, OpenCore or the drivers.

## Known limitations

- Only the hardware above is supported.
- I've only tested wired earphones with a mic. Headphones without a mic and other headsets are untested.
- Sleep and wake haven't been tested with 0.2.0.
- Switching the default input can interrupt a recording that's already running.
- The installer isn't signed with a Developer ID or notarized.

## Building

You need macOS with Xcode. I use Xcode 16.3.

```sh
swift test
Scripts/build.sh
```

`build.sh` runs the tests, builds the x86_64 service, creates the installer in `release/`, verifies it and writes its checksum. To check a package again:

```sh
Scripts/verify-pkg.sh release/AlderLakeAudio-<version>-Sequoia-x86_64.pkg
```

The version in `VERSION` has to match `AudioService/ProjectVersion.swift`.

Releases come from the **Build and release** workflow on GitHub, which runs the same script. I start it manually, and it only publishes from `main`.

## Layout

| Path | Contents |
|---|---|
| `AudioService/` | The service: `Audio`, `Hardware`, `Jack` and `Routing` |
| `Tests/` | Unit tests |
| `Packaging/` | Installer, LaunchAgent and uninstaller |
| `Scripts/` | Build and verification scripts |
| `Diagnostics/` | Tools I used to investigate the codec |
| `Docs/` | Architecture, installation and hardware notes |

## Licensing

The code is source-available, not open source. Official releases may be installed and used for personal, non-commercial use. See [LICENSE](LICENSE).

Lilu, AppleALC and IntelSSTDMIC are separate projects under their own licenses, and I'm not affiliated with them. [NOTICE](NOTICE) records what earlier releases included and how AudioService relates to [MicFix](https://github.com/WingLim/MicFix) by WingLim, an early technical reference.

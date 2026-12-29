# Installing AlderLakeAudio

The package installs only the AudioService background service. The audio drivers are separate, and the package never changes OpenCore, EFI, kexts or audio plug-ins.

## Before you start

It only works on the MSI Modern 14 C12MO (HD Audio `8086:51C8`, subsystem `1462:13FE`, Realtek ALC256) with macOS Sequoia on Intel.

Keep a working backup of your EFI. I test driver changes on a temporary EFI on a USB stick first.

If you have AlderLakeAudio 0.1.x installed, run its uninstaller first and keep a copy of its EFI and package in case you want to go back. The new installer refuses to replace it, or to install while the TGLDmic HAL plug-in is present.

## 1. Set up the drivers

In OpenCore:

- Load Lilu 1.7.3, AppleALC 1.9.8 and IntelSSTDMIC 1.0.8. There was no Lilu 1.7.3 release when I tested, so I used the [Dortania nightly build](https://github.com/dortania/build-repo/releases/tag/Lilu-0249c3a) of commit `0249c3a`.
- Set the AppleALC layout to 88.
- Enable AppleALC's codec verbs with the `alcverbs=1` boot argument or the `alc-verbs` device property. The service can't run without them.
- Add the `-sstdmiclayout=7` boot argument.
- Disable any other AppleALC or TGLDmic entries so only one driver handles each audio path.

Restart and check that **Internal Microphone** and **Line In** both show up and record.

## 2. Install the service

Check the download, open `AlderLakeAudio.pkg` and restart:

```sh
shasum -a 256 -c AlderLakeAudio-<version>-Sequoia-x86_64.zip.sha256
```

The package isn't signed with a Developer ID or notarized, so macOS may block it the first time. Allow it in **System Settings > Privacy & Security**. Don't turn off Gatekeeper.

To see which inputs the service picked up, without changing anything:

```sh
"/Library/Application Support/AlderLakeAudio/audioservice" status
```

## The codec write

The service writes one codec register, the pin control of the headset mic pin (node `0x19`). It enables input for up to 2 seconds to detect a newly plugged mic, or briefly to clear a leftover reading after an unplug, then puts it back.

## Updating

Run the new package and restart. It replaces the installed service.

## Removing

```sh
sudo "/Library/Application Support/AlderLakeAudio/uninstall.sh"
```

`Uninstall.sh` in the release archive is the same script. It removes only the service and its own files. Restart afterwards. The drivers stay in OpenCore until you remove them yourself.

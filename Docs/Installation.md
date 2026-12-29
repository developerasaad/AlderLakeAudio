# Installing AlderLakeAudio

The package installs only the AudioService background service. The audio drivers are separate, and the package never changes OpenCore, EFI, kexts or audio plug-ins.

It only works on the MSI Modern 14 C12MO (HD Audio `8086:51C8`, subsystem `1462:13FE`, Realtek ALC256) with macOS Sequoia on Intel.

Keep a working backup of your EFI. I test driver changes on a temporary EFI on a USB stick first.

## Moving from 0.1.x

0.1.x shipped its own AppleALC and TGLDmic. The new package refuses to install over it, so remove it first:

1. Keep a copy of your EFI and the 0.1.4 release in case you want to go back.
2. Run the old uninstaller:

   ```sh
   sudo "/Library/Application Support/AlderLakeAudio/uninstall.sh"
   ```

3. In OpenCore, delete the old `AppleALC.kext` and `TGLDmic.kext` and their `Kernel` > `Add` entries. Remove layout `200` (`layout-id` or `alcid=200`) and the `-tgldmicservice` or `-tgldmicmsisvc` boot argument.
4. Set up the upstream drivers as below.

## 1. Set up the drivers

In OpenCore:

- Load [Lilu](https://github.com/acidanthera/Lilu) 1.7.3, [AppleALC](https://github.com/acidanthera/AppleALC) 1.9.8 and [IntelSSTDMIC](https://github.com/qqaoshi888/IntelSSTDMIC) 1.0.8. There was no Lilu 1.7.3 release when I tested, so I used the [Dortania nightly build](https://github.com/dortania/build-repo/releases/tag/Lilu-0249c3a) of commit `0249c3a`.
- Set the AppleALC layout to 88: `layout-id` `58000000` on the HD Audio controller, or `alcid=88`.
- Enable AppleALC's codec verbs with the `alcverbs=1` boot argument or the `alc-verbs` device property. The service can't run without them.
- Add the `-sstdmiclayout=7` boot argument.
- Disable any other AppleALC or TGLDmic entries so only one driver handles each audio path.

Restart and check that **Internal Microphone** and **Line In** both show up and record.

## 2. Install the service

Download `AlderLakeAudio-<version>-Sequoia-x86_64.pkg` and its `.sha256` file from [Releases](https://github.com/developerasaad/AlderLakeAudio/releases/latest) into the same folder, then check the download:

```sh
shasum -a 256 -c AlderLakeAudio-<version>-Sequoia-x86_64.pkg.sha256
```

Open the package, then restart. It isn't signed with a Developer ID or notarized, so macOS blocks it the first time. Allow it in **System Settings > Privacy & Security** with **Open Anyway**. Don't turn off Gatekeeper.

macOS may show an **Allow in the Background** notification after the first restart. Allow it.

To see which inputs the service picked up, without changing anything:

```sh
"/Library/Application Support/AlderLakeAudio/audioservice" status
```

## The codec write

The service writes one codec register, the pin control of the headset mic pin (node `0x19`). It enables input for up to 2 seconds to detect a newly plugged mic, or briefly to clear a leftover reading after an unplug, then puts it back.

## Updating

Run the newer package and restart. It replaces the installed service.

## Removing

```sh
sudo "/Library/Application Support/AlderLakeAudio/uninstall.sh"
```

It removes only the service and its own files. Restart afterwards. The drivers stay in OpenCore until you remove them yourself.

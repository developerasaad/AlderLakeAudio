# Installing AlderLakeAudio

AlderLakeAudio is tested and working on the MSI Modern 14 C12MO running macOS Sequoia. It is built for that configuration only:

- Intel x86_64, macOS Sequoia 15.x, booted with OpenCore
- Intel Alder Lake PCH-P HD Audio controller, PCI ID `8086:51C8`, subsystem `1462:13FE`
- Realtek ALC256 codec, `10EC:0256`, subsystem `1462:13FE`

The installer refuses to run on other hardware or macOS versions.

A release archive contains:

| Item | Purpose |
|---|---|
| `Kexts/AppleALC.kext`, `Kexts/TGLDmic.kext` | Kernel extensions, loaded by OpenCore. |
| `AlderLakeAudio.pkg` | Native installer for the microphone plug-in and the background service. |
| `Uninstall.sh` | Standalone copy of the uninstaller that the package installs. |
| `Installation.md`, `LICENSE`, `NOTICE`, `LICENSES/` | This guide and the license material. |
| `RELEASE-MANIFEST.json` | Release version, source commit, dependency revisions and file checksums. |

## Before you start

Keep a working backup of your EFI folder. A mistake in the OpenCore configuration can prevent macOS from starting.

Download `AlderLakeAudio-<version>-Sequoia-x86_64.zip` and `AlderLakeAudio-<version>-Sequoia-x86_64.zip.sha256` into the same folder, then verify the archive:

```sh
shasum -a 256 -c AlderLakeAudio-<version>-Sequoia-x86_64.zip.sha256
```

The command must print `OK`. Extract the archive by opening it in Finder.

## Install

### 1. Configure OpenCore

The package does not mount or edit EFI. Make these changes yourself.

1. Copy `AppleALC.kext` and `TGLDmic.kext` from the `Kexts` folder to `EFI/OC/Kexts`.
2. In `config.plist`, under `Kernel` > `Add`, enable the kexts in this order: `Lilu.kext`, `AppleALC.kext`, `TGLDmic.kext`. Lilu is a separate download from the [Lilu releases](https://github.com/acidanthera/Lilu/releases); AppleALC requires it. The release was built against Lilu revision `05001c3`, recorded in `RELEASE-MANIFEST.json`.
3. Remove every other audio kext and layout source: other AppleALC or AppleALCU builds, VoodooHDA, and any previous `layout-id` or `alcid` for this codec.
4. Under `DeviceProperties` > `Add`, on the HD Audio controller (normally `PciRoot(0x0)/Pci(0x1F,0x3)`), set `layout-id` to the data value `C8000000`, which is layout 200. Setting the boot argument `alcid=200` instead has the same effect.
5. Under `NVRAM` > `Add` > `7C436110-AB2A-4BBB-A880-FE41995C9F82`, add `-tgldmicservice` to `boot-args`. The microphone driver stays inactive without it.
   Existing configurations that use the earlier name `-tgldmicmsisvc` keep working: TGLDmic accepts both names for the same service, and setting both has the same effect as setting one.
6. Restart.

The kernel extensions are not loaded live. Restart after every change to the EFI folder.

### 2. Run the installer

1. Open `AlderLakeAudio.pkg`.
2. The package is not signed with an Apple Developer ID and is not notarized, so macOS blocks it the first time. Open **System Settings > Privacy & Security** and choose **Open Anyway** for AlderLakeAudio. Do not disable Gatekeeper or lower any security setting.
3. Read and accept the license, then install.
4. Restart macOS when the installer finishes.

The installer checks for Intel x86_64, macOS Sequoia and the supported controller and subsystem. It installs only on the startup volume. It installs:

| Path | Content |
|---|---|
| `/Library/Audio/Plug-Ins/HAL/TGLDmic.driver` | CoreAudio plug-in for the internal microphone |
| `/Library/Application Support/AlderLakeAudio/` | `audioservice`, `uninstall.sh`, license files and an ownership marker |
| `/Library/LaunchAgents/com.asaadkhan.alderlakeaudio.service.plist` | Starts AudioService at login |

If TGLDmic is not loaded when you install, the installer continues and stages the files. Audio starts working after you install the kexts and restart.

### 3. Check the result

After the restart, **System Settings > Sound** shows the internal speakers and microphone. With wired earphones that include a microphone, the tested accessory, plugging them into the 3.5 mm jack switches the output to the jack and the default input to the headset microphone. Unplugging them returns the output to the speakers and the input to the internal microphone.

After the first installation or an update, macOS may show one **Allow in the Background** notification for AlderLakeAudio. Allow it. If a notification repeats on every boot without an installation or update, collect the output of `sudo sfltool dumpbtm` and open an issue.

## Update

1. Replace `AppleALC.kext` and `TGLDmic.kext` in `EFI/OC/Kexts` with the files from the new release. Keep the same `config.plist` entries.
2. Run the new `AlderLakeAudio.pkg`. It replaces the plug-in and the background service in place.
3. Restart macOS.

The kexts and the package must come from the same release.

## Repair

If the plug-in, the service or its LaunchAgent is missing or damaged, run the `AlderLakeAudio.pkg` of the release you use again and restart. Reinstalling the same version is supported and does not touch EFI.

If audio is missing after a restart, check that:

- both kexts are present in `EFI/OC/Kexts`, enabled, and listed after Lilu;
- `layout-id` is `200` and `-tgldmicservice` (or the earlier `-tgldmicmsisvc`) is in `boot-args`;
- no other AppleALC build is loaded.

## Uninstall

### 1. Remove the userspace components

Run the installed uninstaller in Terminal:

```sh
sudo "/Library/Application Support/AlderLakeAudio/uninstall.sh"
```

If the installed copy is missing, for example after an incomplete installation, run `Uninstall.sh` from the extracted release archive:

```sh
cd /path/to/AlderLakeAudio-<version>-Sequoia-x86_64
sudo ./Uninstall.sh
```

Both are the same file. It stops AudioService, then removes the LaunchAgent, the AudioService files, the license copies, the package receipt and the TGLDmic plug-in. It removes only what AlderLakeAudio installed:

- The TGLDmic plug-in is removed only when the installation marker or the package receipt shows that this package installed it. Otherwise it is left in place and the uninstaller says so.
- Files in `/Library/Application Support/AlderLakeAudio/` that the package did not install are left in place and reported.
- Unrelated audio components, EFI and OpenCore are never touched, and no security setting is changed.

The uninstaller exits with an error and reports the reason when it cannot remove something. You can run it again after fixing the problem.

### 2. Remove the OpenCore configuration

The uninstaller does not edit EFI. Make these changes yourself:

1. Delete `AppleALC.kext` and `TGLDmic.kext` from `EFI/OC/Kexts`, and delete their entries under `Kernel` > `Add`.
2. Remove the `layout-id` value `200` set for AlderLakeAudio, and remove `-tgldmicservice` (or `-tgldmicmsisvc`) from `boot-args`.
3. If you used AppleALC before, restore that kext and its `layout-id` or `alcid` setting. If you do not need Lilu for anything else, remove it too.

### 3. Restart

Restart macOS to finish the removal.

## Verify the release contents

`RELEASE-MANIFEST.json` lists the release version, the source commit, the Lilu and MacKernelSDK revisions used for the build, and the SHA-256 checksums of `AlderLakeAudio.pkg`, `Uninstall.sh` and both kext executables. To check one:

```sh
shasum -a 256 AlderLakeAudio.pkg Uninstall.sh
```

To build the release yourself, see [Building.md](https://github.com/developerasaad/AlderLakeAudio/blob/main/Docs/Building.md).

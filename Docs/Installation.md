# Installation (experimental)

This branch only installs AudioService. It does not install or modify OpenCore, EFI, kexts or audio plug-ins.

Use a backed-up temporary EFI. Install upstream Lilu 1.7.3, AppleALC 1.9.8 (layout 88) and IntelSSTDMIC 1.0.8 (`-sstdmiclayout=7`). Enable AppleALC's codec verbs with the `alcverbs=1` boot argument or the `alc-verbs` device property; the service cannot run without them. There was no Lilu 1.7.3 release at the time of testing: the tested binary is a [Dortania nightly build](https://github.com/dortania/build-repo/releases/tag/Lilu-0249c3a) of upstream commit `0249c3a`. Disable the custom AppleALC and TGLDmic entries in that temporary EFI; do not load two copies of either audio path.

The service writes one codec register, the pin widget control of the headset mic pin (node `0x19`). It enables input briefly to detect the microphone or clear a leftover reading.

Confirm the separate Internal Microphone and Line In inputs work before running the service. The `audioservice status` command lists the resolved input UIDs and their reported source IDs without changing any audio state.

For temporary testing, do not run the original and new agents simultaneously. Stop the original agent if it is loaded, and use a separate experimental executable. The installed 0.1.4 stack can still be restored using the original EFI and matching userspace components.

## Package installation

The service-only installer is for a clean installation or a previous service-only installation. It refuses to replace a legacy installation or install while a TGLDmic HAL bundle is present. If migrating later, first use the uninstaller from the legacy release and keep a recovery copy of its EFI and package. Do not manually delete an unrelated HAL bundle.

Verify the release archive checksum, open the package and restart. The package is not Developer ID signed or notarized; no security-setting changes are required by this project. No service-only release has been validated yet.

## Removal

Run:

```sh
sudo "/Library/Application Support/AlderLakeAudio/uninstall.sh"
```

The service-only uninstaller refuses legacy installations. It stops and removes the service and its own files. It does not touch upstream audio drivers or EFI. Restart afterwards.

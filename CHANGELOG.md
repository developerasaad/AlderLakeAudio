# Changelog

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

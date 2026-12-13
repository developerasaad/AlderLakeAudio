# Changelog

Changes to TGLDmic within AlderLakeAudio. The release history of the whole project is in [../CHANGELOG.md](../CHANGELOG.md).

## Kernel extension 0.5.2, HAL plug-in 0.5.3

- Restricted to the Alder Lake controller `8086:51C8`, subsystem `1462:13FE`, with a two-channel PDM microphone.
- Embeds the pinned Intel-signed `sof-adl.ri` firmware (Sound Open Firmware 2.2.0-57864) and checks its SHA-256 before use.
- The earlier upstream history is in Git.

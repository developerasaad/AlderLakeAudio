# TGLDmic

TGLDmic is the digital microphone driver used by AlderLakeAudio. It is derived from [labrouss/TGLDmic](https://github.com/labrouss/TGLDmic) through the TGLDmic-Enhanced fork, and keeps the TGLDmic name, bundle identifiers and upstream copyright notices.

The kernel extension boots the Intel audio DSP with Intel-signed Sound Open Firmware, captures the two-channel digital microphone by DMA, and the CoreAudio HAL plug-in presents it as an input device.

## Scope

This version supports one configuration:

- Intel Alder Lake PCH-P HD Audio controller, `8086:51C8`, subsystem `1462:13FE`
- cAVS 2.5 DSP, two-channel PDM microphone, IPC3 firmware `sof-adl.ri` (Sound Open Firmware 2.2.0-57864)
- macOS Sequoia on x86_64

The kext checks the controller identity and the microphone topology and does nothing on other hardware. It captures only when the boot argument `-tgldmicmsisvc` is set.

## Layout

| Path | Content |
|---|---|
| `kext/` | Kernel extension, built with `make` |
| `hal/` | CoreAudio HAL plug-in, installed by `AlderLakeAudio.pkg`; `tgldmic-probe` is a command-line diagnostic tool |
| `firmware/` | The pinned firmware; see [firmware/README.md](firmware/README.md) |
| `tests/` | Python and C++ host tests |
| `tools/` | Helper scripts, including `gen-fw.py`, which embeds the firmware |

The kext is installed through OpenCore and the HAL plug-in through the package. See [Docs/Installation.md](../Docs/Installation.md) and [Docs/Building.md](../Docs/Building.md).

## License

The upstream TGLDmic code is BSD 3-Clause, in `LICENSE`. Files added by AlderLakeAudio and its modifications to upstream files are copyright Asaad Khan and covered by the root [LICENSE](../LICENSE); each file's header says which applies, and [NOTICE](../NOTICE) has the details. The embedded firmware is Intel's and is covered by [LICENCE.Intel](firmware/LICENCE.Intel).

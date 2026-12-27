# TGLDmic

TGLDmic is the digital microphone driver used by AlderLakeAudio. It is derived from [labrouss/TGLDmic](https://github.com/labrouss/TGLDmic) through [TGLDmic-Enhanced](https://github.com/rodrigosalesf/TGLDmic-Enhanced), and keeps the TGLDmic name, bundle identifiers and upstream copyright notices.

TGLDmic-Enhanced already implements Alder Lake digital microphone support for the Acer Aspire 5 A515-57. The version here adapts that driver to the MSI Modern 14 C12MO. It does not handle speaker or headset audio; those are handled by AppleHDA with AppleALC.

The kernel extension boots the Intel audio DSP with Intel-signed Sound Open Firmware, captures the two-channel digital microphone by DMA, and the CoreAudio HAL plug-in presents it as an input device.

## Scope

This version supports one configuration:

- Intel Alder Lake PCH-P HD Audio controller, `8086:51C8`, subsystem `1462:13FE`
- cAVS 2.5 DSP, two-channel PDM microphone, IPC3 firmware `sof-adl.ri` (Sound Open Firmware 2.2.0-57864)
- macOS Sequoia on x86_64

The kext matches only the controller `8086:51C8`. It then checks the PCI subsystem, the pinned firmware and the NHLT microphone endpoint, and does nothing on other hardware. It captures only when the boot argument `-tgldmicservice` is set (the earlier name `-tgldmicmsisvc` is still accepted); without it, a matched board gets a read-only register observer. The upstream Tiger Lake, Comet Lake and Acer Aspire 5 code paths are removed.

## Layout

| Path | Content |
|---|---|
| `kext/` | Kernel extension, built with `make` |
| `hal/` | CoreAudio HAL plug-in, installed by `AlderLakeAudio.pkg` |
| `firmware/` | The pinned firmware; see [firmware/README.md](firmware/README.md) |
| `tests/` | Python and C++ host tests; `tests/run-host-tests.sh` compiles and runs the C++ tests |
| `tools/` | `gen-fw.py` embeds the firmware, `verify-adl-firmware.py` checks it, `parse-nhlt.py` reads the NHLT, `list-audio-devices.py` lists CoreAudio devices, `set-version.sh` sets the version |

The kext is installed through OpenCore and the HAL plug-in through the package. See [Docs/Installation.md](../Docs/Installation.md) and [Docs/Building.md](../Docs/Building.md).

## License

The upstream TGLDmic code is BSD 3-Clause, in `LICENSE`. Files added by AlderLakeAudio and its modifications to upstream files are copyright Asaad Khan and covered by the root [LICENSE](../LICENSE); each file's header says which applies, and [NOTICE](../NOTICE) has the details. The embedded firmware is Intel's and is covered by [LICENCE.Intel](firmware/LICENCE.Intel).

# TGLDmic

TGLDmic is the Intel DSP digital microphone driver and CoreAudio HAL plug-in
included by AlderLakeAudio for one validated Alder Lake configuration. It
retains its upstream name, bundle identifiers, copyright notices and
BSD-3-Clause licensing.

The supported path uses Intel 8086:51C8 / 1462:13FE, cAVS 2.5, a two-channel
PDM microphone, Intel-signed SOF IPC3 firmware `sof-adl.ri` 2.2.0-57864, and
macOS Sequoia on x86_64. Its DMA, firmware integrity validation, NHLT parsing,
IPC3 sequence, on-demand lifecycle, HAL interface version guard, and shared
AppleHDA-controller safeguards are retained from the validated implementation.

Only `-tgldmicmsisvc` enables capture. The kext rejects hardware that does not
meet the fixed MSI identity and topology checks. The HAL plug-in is installed
by the project package; the kext remains an OpenCore component installed
separately.

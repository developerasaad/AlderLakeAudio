# AlderLakeAudio

A small macOS background service for the MSI Modern 14 C12MO (MS-14J1). It switches between the internal microphone and the headset microphone when a 3.5 mm headset is plugged in or removed.

This branch is an experimental migration to upstream drivers. It does not bundle or build a kext or a CoreAudio HAL plug-in. The previous driver stack remains in the repository history and on main.

## Requirements

- MSI Modern 14 C12MO, Intel Alder Lake HD Audio (8086:51C8, subsystem 1462:13FE), Realtek ALC256.
- macOS Sequoia (Intel x86_64).
- [Lilu](https://github.com/acidanthera/Lilu) 1.7.3.
- [AppleALC](https://github.com/acidanthera/AppleALC) 1.9.8, layout 88, with codec verbs enabled (`alcverbs=1` boot argument or `alc-verbs` device property).
- [IntelSSTDMIC](https://github.com/qqaoshi888/IntelSSTDMIC) 1.0.8, with `-sstdmiclayout=7`.

These are the versions tested on this laptop, not a general compatibility claim. AppleALC and IntelSSTDMIC were the published release binaries. There was no Lilu 1.7.3 release at the time of testing: the tested binary is a [Dortania nightly build](https://github.com/dortania/build-repo/releases/tag/Lilu-0249c3a) of upstream commit `0249c3a`. Install the drivers separately through OpenCore.

## What it does

AppleALC handles analog audio. IntelSSTDMIC supplies the digital microphone through AppleHDA. AudioService observes the jack and selects the default input. It leaves output switching to macOS and does not record audio. It keeps an external input, and keeps a manually selected built-in input until the jack state changes, including across sleep and wake.

On this laptop, the headset microphone pin (node `0x19`) reports a newly inserted microphone only while input is enabled on the pin. AppleHDA leaves input disabled when idle, so a headset could be taken for headphones.

AudioService now enables input briefly when it finds a plug without a reported microphone, and to clear a microphone still reported after an unplug. It writes one codec register, the pin widget control of node `0x19`, only when the pin holds AppleHDA's idle value, and restores that value only if the pin is unchanged.

## Status

The microphone pin fix has not been validated on hardware. Switching latency, unplug cleanup, sleep and wake, a killed service, rapid reconnection and recording during a check remain to be tested.

In diagnostic runs with input enabled, 9 of 11 normal insertions reported the microphone. The two misses are unexplained.

Headphones without a microphone are untested. They were only emulated by holding the earphone button during insertion.

- [Installation](Docs/Installation.md)
- [Building](Docs/Building.md)
- [Architecture](Docs/Architecture.md)

See [LICENSE](LICENSE) and [NOTICE](NOTICE) for licensing and attribution. The upstream projects are independent of AlderLakeAudio.

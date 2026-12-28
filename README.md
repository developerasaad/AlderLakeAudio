# AlderLakeAudio

A small macOS background service for the MSI Modern 14 C12MO (MS-14J1). It switches between the internal microphone and the headset microphone when a 3.5 mm headset is plugged in or removed.

This branch is an experimental migration to upstream drivers. It does not bundle or build a kext or a CoreAudio HAL plug-in. The previous driver stack remains in the repository history and on main.

## Requirements

- MSI Modern 14 C12MO, Intel Alder Lake HD Audio (8086:51C8, subsystem 1462:13FE), Realtek ALC256.
- macOS Sequoia (Intel x86_64).
- [Lilu](https://github.com/acidanthera/Lilu) 1.7.3.
- [AppleALC](https://github.com/acidanthera/AppleALC) 1.9.8, layout 88, with `alcverbs=1`.
- [IntelSSTDMIC](https://github.com/qqaoshi888/IntelSSTDMIC) 1.0.8, with `-sstdmiclayout=7`.

These are the versions used in the experiment on my laptop, not a general compatibility claim. Install the drivers separately through OpenCore.

AppleALC handles analog audio. IntelSSTDMIC supplies the digital microphone through AppleHDA. AudioService only observes the jack and selects the default input. Native output switching is left alone. The service does not record audio or write codec registers.

## Status

Automatic input switching worked in the experiment when the headset microphone pin reported presence. Both the previous stack and the upstream stack missed the headset when pin 0x19 was inactive. The cause of that state transition is not established yet. This branch is not ready to replace the working installation.

Independent recording from each mic, sleep/wake, real external-input preservation and headphones without a mic still need validation.

- [Installation](Docs/Installation.md)
- [Building](Docs/Building.md)
- [Architecture](Docs/Architecture.md)

See [LICENSE](LICENSE) and [NOTICE](NOTICE) for licensing and attribution. The upstream projects are independent of AlderLakeAudio.

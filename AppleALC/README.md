# AppleALC

This directory contains the AppleALC kernel extension used by AlderLakeAudio. It is derived from [acidanthera/AppleALC](https://github.com/acidanthera/AppleALC) and keeps the AppleALC name and bundle identifier (`as.vit9696.AppleALC`).

## Scope

AppleALC patches AppleHDA at run time so that macOS drives the codec natively. This version is reduced to one configuration:

- Intel Alder Lake PCH-P HD Audio controller, `8086:51C8`, subsystem `1462:13FE`
- Realtek ALC256, `10EC:0256`, subsystem `1462:13FE`
- layout `200`, with its platform resource and pin configuration
- macOS Sequoia on x86_64

Other codecs, layouts and macOS versions that the upstream project supports are not included and are not supported here. Do not install this kext next to another AppleALC build.

AppleHDA keeps control of speaker and headphone switching and the analog headset microphone. Lilu is required and must load before AppleALC.

The controller patch for `8086:51C8` is already in upstream AppleALC. The MSI-specific changes are in layout 200, its platform and pin configurations, and the reduced build. This part of the project could use an upstream AppleALC build if the required layout and resource changes were included and validated there. The internal digital microphone still requires TGLDmic.

The AppleALC source code is unchanged from upstream. Its controller, codec, vendor and digital-audio handling work as one patching mechanism and are kept as they are; only the resources, the AppleALCU variant, the standalone `alc-verb` command-line tool and unused files are removed. AudioService sends its read-only verb queries through the `ALCUserClientProvider` and `ALCUserClient` kernel interface, which is part of the AppleALC kext.

## Use

Install the kext through OpenCore as described in [Docs/Installation.md](../Docs/Installation.md). Set `layout-id` to `200` on the HD Audio controller. The build is described in [Docs/Building.md](../Docs/Building.md).

## Upstream credits

- [Apple](https://www.apple.com) for macOS
- [Onyx The Black Cat](https://github.com/gdbinit/onyx-the-black-cat) by [fG!](https://reverse.put.as) for the base of the kernel patcher
- [capstone](https://github.com/aquynh/capstone) by [Nguyen Anh Quynh](https://github.com/aquynh) for the disassembler module
- [toleda](https://github.com/toleda), [Mirone](https://github.com/Mirone) and certain others for audio patches and layouts
- [Pike R. Alpha](https://github.com/Piker-Alpha) for [lzvn](https://github.com/Piker-Alpha/LZVN) decompression and certain HDMI patches
- [07151129](https://github.com/07151129) for some code parts and suggestions
- [roddy20](https://github.com/roddy20) for training and research dumps to a patching of codecs
- [vit9696](https://github.com/vit9696) for writing the software and maintaining it
- [Andrey1970AppleLife](https://github.com/Andrey1970AppleLife), [vandroiy2013](https://github.com/vandroiy2013) for maintaining the codec database

## License

AppleALC is licensed under the BSD 3-Clause license in `LICENSE.txt`. Copyright (c) 2016-2017, vit9696.

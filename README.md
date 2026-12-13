# AlderLakeAudio

AlderLakeAudio is a hardware-specialized macOS Sequoia audio implementation
for Intel Alder Lake P/U HD Audio controller `8086:51C8`, PCI subsystem
`1462:13FE`, and Realtek ALC256 codec `10EC:0256` / `1462:13FE` on x86_64.
The validated reference board is MS-14J1 REV 1.0. This is source-available,
not an open-source grant for the project-owned code.

## Components

- **AppleALC** retains AppleALC identity and provides only ALC256 layout 200,
  its matching platform resource, target pin configuration, and the Alder Lake
  controller resource.
- **TGLDmic** retains TGLDmic identity and provides the verified cAVS 2.5 IPC3
  digital microphone path with pinned Intel SOF 2.2 firmware.
- **AudioService** is one LaunchAgent executable. It observes the jack through
  read-only AppleALC HDA verbs and directly hands debounced state to one
  CoreAudio input-routing controller. It does not capture audio, change codec
  state, or manage output routing.

AppleHDA continues to own speaker/headphone switching. TGLDmic continues to
own digital microphone capture.

## Validated behaviour and limits

The imported baseline has evidence for internal speakers, headphone playback,
native output switching, internal PDM capture, headset-microphone capture,
and repeated TGLDmic capture sessions. AudioService preserves the input-only
routing model. The installed classifier defaults to bounded read-only pin
sense, so unconfirmed microphone presence is never presented as a headset mic.

Physical regression validation of the consolidated kexts, package upgrade,
TRS/TRRS distinction, sleep/wake, Bluetooth/USB coexistence, and Voice Memos
active-recording behaviour remains **NOT TESTED** for this repository build.
Changing the default input can interrupt an active Voice Memos recording.

## Build and install

Run `./Scripts/build.sh` on Intel macOS Sequoia with Xcode 16.3 and network
access for pinned Lilu and MacKernelSDK dependencies. The script produces a
versioned archive under `release/`. Follow `Docs/Installation.md` for separate
OpenCore kext installation and native userspace package installation.

## Licensing

Project-owned AudioService, packaging, build, and documentation code is
reserved to Asaad Khan. AppleALC, TGLDmic and firmware remain under their
respective terms. See `LICENSE`, `NOTICE`, and `LICENSES/`.

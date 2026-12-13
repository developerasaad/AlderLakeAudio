# AlderLakeAudio

AlderLakeAudio is a hardware-specialized macOS Sequoia audio implementation
for Intel Alder Lake P/U HD Audio controller `8086:51C8`, PCI subsystem
`1462:13FE`, and Realtek ALC256 codec `10EC:0256` / `1462:13FE` on x86_64.
The validated reference board is MS-14J1 REV 1.0. This is source-available,
not an open-source grant for project-owned code.

## Components

- **AppleALC** retains AppleALC identity and supplies ALC256 layout 200, the
  matching platform resource, pin configuration, and Alder Lake controller
  resource.
- **TGLDmic** retains TGLDmic identity and supplies the verified cAVS 2.5 IPC3
  digital microphone path with pinned Intel SOF 2.2 firmware.
- **AudioService** is one LaunchAgent executable. It observes the jack with
  read-only AppleALC HDA verbs and passes debounced state directly to CoreAudio
  input routing. It does not capture audio, change codec state, or manage
  output routing.

AppleHDA continues to own native speaker/headphone switching. TGLDmic continues
to own digital microphone capture.

## Validated functionality

The target hardware has validated internal speaker playback, headphone
playback, native output switching, internal digital microphone capture,
headset microphone capture, and automatic input routing. The classifier uses
bounded read-only pin sense, so unconfirmed microphone presence is never
reported as a confirmed headset microphone.

TRS classification, sleep/wake, Bluetooth and USB coexistence, and active
Voice Memos recording during default-input changes remain areas for focused
hardware validation. Changing the default input can interrupt an active Voice
Memos recording.

## Install and build

Install the OpenCore kexts separately, then use the single native
`AlderLakeAudio.pkg` userspace installer. It presents license terms and requires
a restart. The installer never modifies EFI. See [Installation](Docs/Installation.md).

Build on Intel macOS Sequoia with the selected Xcode toolchain:

```sh
./Scripts/build.sh
```

Dependencies are resolved once into `.dependencies/` by default. Set
`ALDERLAKE_AUDIO_DEPS` to override that location. AppleALC, Lilu,
and TGLDmic all consume the same pinned MacKernelSDK checkout. The build does
not place SDK copies or dependency symlinks inside component directories.

Pull requests and ordinary source pushes build and validate without publishing.
A version increase committed to `main` is the automatic release signal: the
workflow creates `v<VERSION>` against the exact validated commit and publishes
the archive and checksum. To publish an existing unpublished version, use the
**Build and release** workflow’s manual dispatch form and enable publication.
The version input must match `VERSION` when supplied.

The workflow refuses an existing published release or a tag pointing to another
commit. An interrupted draft may be repaired only when its tag points to the
validated commit. GitHub-hosted builds do not replace physical audio validation.

## Licensing

Official compiled releases may be installed and used for personal,
non-commercial use. Project-owned source remains reserved to Asaad Khan.
AppleALC, TGLDmic, and firmware remain subject to their respective terms. See
[LICENSE](LICENSE), [NOTICE](NOTICE), and [LICENSES](LICENSES/).

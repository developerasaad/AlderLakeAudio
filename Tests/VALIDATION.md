# Validation status

| Check | Result | Evidence |
|---|---|---|
| AppleALC specialized x86_64 build | PASS | Local Xcode 16.3 build after resource reduction |
| TGLDmic ADL-only firmware build | PASS | Local Xcode 16.3 build with pinned `sof-adl.ri` |
| TGLDmic host regression suite | PASS | 16 Python regression cases |
| AudioService unit and source no-write tests | PASS | 91 XCTest cases |
| AudioService ad-hoc signature | PASS | Stable identifier and strict `codesign` verification |
| Native installer package structure | PASS | Distribution, resources, payload, preinstall, and removal utility inspected |
| Native Installer GUI and license interaction | NOT TESTED | Requires an explicit interactive Installer session |
| Installer upgrade, repair, downgrade, and removal | NOT TESTED | Requires a controlled physical installation fixture |
| Clean standalone release build | PASS | Fresh Git checkout built with an isolated dependency cache |
| GitHub Actions build | PASS | [Run 49129086526](https://github.com/developerasaad/AlderLakeAudio/actions/runs/49129086526) built and uploaded artifacts on `macos-15-intel` |
| Internal speaker / headphone playback | PASS | Verified on the target hardware |
| Internal PDM recording | PASS | Verified on the target hardware |
| Headset microphone and automatic routing | PASS | Verified on the target hardware |
| TRS classification, sleep/wake, and Bluetooth/USB coexistence | NOT TESTED | Requires focused physical validation |

The USB recovery EFI contains the current AppleALC and TGLDmic kext pair. The
running userspace installation and AudioService were not modified by this
release-infrastructure work.

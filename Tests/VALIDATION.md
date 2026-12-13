# Validation status

| Check | Result | Evidence |
|---|---|---|
| AppleALC specialized x86_64 build | PASS | Local Xcode 16.3 build after resource reduction |
| TGLDmic ADL-only firmware build | PASS | Local Xcode 16.3 build with pinned `sof-adl.ri` |
| TGLDmic host regression suite | PASS | 16 Python regression cases after firmware cleanup |
| AudioService unit and source no-write tests | PASS | 91 XCTest cases |
| AudioService release executable | PASS | Included in project release build |
| Native installer package structure | PASS | Payload, preinstall, and scoped uninstall scripts inspected |
| Clean standalone release build | PASS | Fresh Git checkout built with an isolated dependency cache |
| Internal speaker / headphone playback | NOT TESTED | Requires recovery-safe target EFI deployment |
| Internal PDM recording | NOT TESTED | Requires physical target validation |
| Headset microphone / TRS / TRRS routing | NOT TESTED | Requires physical target validation |
| Sleep/wake and Bluetooth/USB coexistence | NOT TESTED | Requires physical target validation |

No running EFI, installed HAL plug-in, or LaunchAgent was modified during this
repository work.

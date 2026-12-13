# MSIRoutingCoordinator

Routing_Coordinator for the MSI Modern 14 C12MO (task 11.7, Requirement 10).

Task 11.1 (`evidence/native-routing-assessment.md`) found that native CoreAudio
cannot move the default input between the DMIC (`TGLDmic_InternalMic_P3_UID`,
TGLDmic HAL) and the headset mic (AppleHDA input, node 0x19), and cannot fall
back when an external default disappears (Req 10.7). The owner chose Option A:
layout 200 has one AppleHDA output, and AppleHDA switches its data source
(`ispk` / `hdpn`) on jack presence.

**Input only (1.1.0, task 11.7 rework, owner direction).** Output is native
AppleHDA/macOS. The coordinator manages the default input (DMIC or headset
mic) and never sets, reads or listens to the default output or the default
system output. macOS handles output, including the fallback when an external
output disappears. It never sets a data source. This is an owner-directed
divergence from Req 10.1–10.4, 10.7 and 10.9 for the output direction; see
`evidence/routing-model.md`, "Input-only coordinator".

## How it works

`RoutingCore.reduceRoute` is a line-for-line Swift port of `tools/routing.py`
(the reference model). `Tests/RoutingCoreTests/ReducerVectorTests.swift` checks
it against 1000 vectors that `tools/gen_routing_vectors.py` produced from the
Python model. `tools/tests/test_routing_vectors.py` checks that the vectors are
current. The reducer keeps its output rules for those tests; the coordinator
issues only `coordinatorAction(x)`, a `CoordinatorAction` with `setInput` and
no output field. The pending-target model (`Pending.swift`, mirror of
`tools/routing_pending.py`, fixture schema `/2`) is input-only.

| Event | `jackChanged` passed to the reducer |
|---|---|
| `com.msi.jackagent.jackstate` Darwin notification (MSIJackAgent) | true if the state differs from the last one processed, else false (10.15) |
| CoreAudio: default input changed, device list changed, coreaudiod restarted | false: only a missing default input is repaired (10.7); a manual local choice is kept (10.8) |
| Start (login, launchd) and wake | true: the table is applied to the physical jack state (12.1, 12.2) |

The Jack_State is read from the payload MSIJackAgent writes before it posts
(`~/Library/Application Support/MSIJackAgent/state.json`, else
`/var/run/com.msi.jackagent/state.json`). A missing payload, or one written
before the current boot, is read as Unknown, which moves no valid default.

Local devices are identified by UID (10.12), never by list index:

| Role | Identity | Live (Stage B, layout 200) |
|---|---|---|
| headset mic | the single `AppleHDAEngineInput:1F,3,0,1,*` device with input streams | "Built-in Line Input" `AppleHDAEngineInput:1F,3,0,1,0:1`, source `line`, no jackIsConnected; the only AppleHDA input (no 0x12) |
| DMIC | `TGLDmic_InternalMic_P3_UID` | "Internal Microphone (TGLDmic)", source `imic` |
| output (informational, never set) | the AppleHDA output listing `ispk` or `hdpn` (`JackAgentCore.resolveCombinedOutput`; AppleHDA lists only the current source) | "Built-in Output" `AppleHDAEngineOutput:1F,3,0,1,1:0` |
| other local | every other `AppleHDAEngine{Input,Output}:1F,3,0,1,*`, and `TGLDmic_InternalMic_UID` | none |

The input roles do not depend on the output role: they resolve the same
whether the output is found, ambiguous or absent. A split listing (Layout_41,
or layout 200 before Option A: one output with `ispk`, another with `hdpn`)
resolves the output as ambiguous, and neither device is a target
(`ResolverTests.testLayout41SplitDevicesAreLocalButNotTargets`). An unresolved input role
(not published yet, two candidates, or layout rolled back) gets a placeholder
UID that CoreAudio never publishes. The reducer never selects it (12.7).

**Bounded retry (10.14).** After a jack transition, start or wake, an input
target that is not published is retried at 0.5, 1.0, 1.5, 2.0 and 2.5 s, and
on every CoreAudio notification until the pending-target deadline (start 15 s,
wake 5 s, jack 3 s). It stops when the target is set, when someone else
changes the default input (a manual selection wins, 10.8; the coordinator's own
change is recognised as an echo), or when a newer transition arrives. At the
deadline the failure is logged as `routing failure: ...`. Outputs are never
retried.

**Writes (12.6, input-only).** `CoreAudioSystem.setDefaultInput` is the only
write and its selector is fixed. `make check-nowrite` fails if
`DefaultOutputDevice`, `DefaultSystemOutputDevice` or their codes (`'dOut'`,
`'sOut'`) appear in `Sources/`, if there is more than one
`AudioObjectSetPropertyData`, or if a mute, volume or data-source property is
used.

**No audio stream (10.13).** Only AudioObject property get/set/listen calls are
used. `make check-nostream` fails the build if any IOProc, AudioUnit,
AudioQueue or AVFoundation API appears in `Sources/`.

**CPU (12.8).** There is no polling. Notifications in one main-queue turn are
coalesced into one evaluation (one device-list read plus the reducer).

## Build and test

```
make            # check-nostream, check-nowrite, then swift build -c release --arch x86_64
make test       # check-vectors (Python), check-nostream, check-nowrite, plutil, swift test
.build/x86_64-apple-macosx/release/MSIRoutingCoordinator status   # read-only dry run
```

`status` prints the devices with their locality and output data sources, the
Jack_State, the default input, the resolved input roles, and the input the
coordinator would set now and on a transition to each Jack_State. It states
that output is not managed. It sets nothing and reads no output default.

Current artifact (`scripts/build-all.sh`, 2026-12-13, not installed):
`build-artifacts/routing-coordinator/MSIRoutingCoordinator` 1.1.0, SHA-256
`561663cb686a76570b9516f9d052479362491e218a639e82adc7c78620468332`, source
digest `85533edd7da7e554de66ec99df5e33263115b4cda5baa8576c36aba538beea23`.

The package depends on `../jack-agent` (`JackAgentCore` library product) for
`JackState` and the combined-output identity.

## Install (task 14.1)

`scripts/install.sh` (task 14.1) installs the binary to
`/Library/Application Support/MSIAudio/bin/MSIRoutingCoordinator` and
`com.msi.routingcoordinator.plist` to `/Library/LaunchAgents/` (both root-owned),
then runs `launchctl bootstrap gui/<console uid> ...`.
JackSwitch must stay disabled (task 2.3): two agents setting defaults would
fight. Logs go to the unified log, subsystem `com.msi.routingcoordinator`
(task 13.2; every line rate-limited to one per 60 s per text):
`log show --last 1h --predicate 'subsystem == "com.msi.routingcoordinator"'`.
Earlier builds wrote `/tmp/com.msi.routingcoordinator.log`, which had no size bound.

## Checks for hardware validation (15.2)

The 1.1.0 coordinator has not run on hardware; both agents are disabled. Only
`status` (read-only) has been run on Stage B: it resolves the headset mic
`AppleHDAEngineInput:1F,3,0,1,0:1` and the DMIC, with the output listing
`ispk` and, plugged, `hdpn`.

1. `status` lists the headset mic and the DMIC as found, and "output: NOT
   MANAGED".
2. Insert a headset: the default input becomes the headset mic within 1 s.
   The default output is whatever AppleHDA/macOS chose; the coordinator logs no
   output change. Headphones: input DMIC. Removal: input DMIC.
3. With a USB mic as default input, a plug or unplug does not change it (10.6).
   Unplugging the USB mic restores the DMIC or headset mic per Jack_State
   (10.7). Output fallback (Bluetooth off) is macOS's own.
4. Pick the headset mic manually while unplugged: it stays until the next plug
   change (10.8).
5. Sleep and wake with a headset in: input = headset mic within 5 s (12.2).
6. Log in with a headset in: input = headset mic within 15 s (12.1).
7. Average CPU of the process under 0.5 % over 10 minutes idle (12.8).

# MSIJackAgent

The MSI Modern 14 C12MO **Jack_Event_Path** user-space agent (task 6.6),
version 2.1.0: **observational**, with an owner-selected plug policy
(default `any-plug-headset`). It reads the combo-jack pin sense through
AppleALC's HDA-verb user client (`ALCUserClientProvider`) and publishes
`Jack_State` (Unplugged, Headphones, Headset, Unknown) for the routing
coordinator. It writes no codec state: GET verbs only. AppleHDA owns codec
state, speaker muting and output switching.

Full design: `evidence/jack-agent-design.md`.

## Rules

- **GET verbs only.** Every verb goes through
  `JackAgentCore.ReadOnlyVerbConduit`, which refuses anything except
  `GET_PIN_SENSE` 0xF09, `GET_PIN_WIDGET_CONTROL` 0xF07 (logging) and
  `GET_CONFIGURATION_DEFAULT` 0xF1C (diagnostics) with payload 0. A refused
  command never reaches the user client. `make check-nowrite` and
  `SourceNoWriteTests` fail if the sources contain a SET opcode (0x7xx, 0x3xx,
  0x5xx, 0x4xx), `setPinCtl`, `setEAPD` or a COEF helper.
- **Triggers, no polling:** the data-source or `JackIsConnected` change on the
  AppleHDA combined output "Built-in Output" (found by UID / built-in
  transport, `ispk` or `hdpn`), boot/login and wake. The data source never
  decides the state.
- **Classification from pin sense, by plug policy** (`--plug-policy`):
  - `any-plug-headset` (**default**; the LaunchAgent plist passes it
    explicitly): 300 ms after the last trigger read 0x21 and 0x19. 0x21
    present → Headset, absent → Unplugged, failed → Unknown and one logged
    failure. 0x19 is logged as evidence and never decides. No re-check: 2
    reads, decided in about 300 ms. Owner decision: the owner's only plug is
    4-pole earphones, and passive 0x19 sense missed their mic while the jack
    input was idle (pin-ctl 0x04). **A 3-pole plug is also reported as
    Headset**, so the coordinator would switch the input to a jack with no
    mic. This diverges from Req 5.2 and 10.2 (`evidence/jack-agent-design.md`
    section 5a).
  - `pin-sense` (for 3-pole plugs): 300 ms after the last trigger read 0x21
    and 0x19. 0x21 absent → Unplugged; 0x21 and 0x19 present → Headset; 0x21
    present, 0x19 absent → re-read 0x19 once 700 ms later (present → Headset,
    absent → Headphones). A failed read → Unknown and one logged failure. At
    most 3 reads, 1000 ms.
  - To switch the installed agent to `pin-sense`, change the last
    `ProgramArguments` entry in `com.msi.jackagent.plist`, run
    `scripts/build-all.sh`, then reinstall (install.sh installs only the
    plist recorded in `BUILD-MANIFEST.json`).
- **Debounce and publish:** 300 ms same-state coalescing; each transition is
  published as the Darwin notification `com.msi.jackagent.jackstate` plus
  `state.json` (schema `com.msi.jackagent.jackstate/1`, unchanged).
- **MSI gate:** no verb unless the identity is `8086:51C8 / 1462:13FE /
  0x10EC0256 / 0x146213FE / layout 200` (mirrors `tools/msi_gate.py`).
- **Unverified:** a 3-pole (TRS) plug has not been tested. Whether 0x19 stays
  absent for TRS is unknown. `any-plug-headset` has not yet run end to end
  with the coordinator on hardware.

## Verify before any install: `observe`

```sh
cd forks/jack-agent
swift build -c release
.build/release/MSIJackAgent observe --seconds 120                          # any-plug-headset
.build/release/MSIJackAgent observe --seconds 120 --plug-policy pin-sense  # 0x21/0x19 rule
```

`observe` uses the same gate, listeners and classification, prints the active
plug policy first, then each
trigger, the raw 0x21/0x19 sense values, the pin-ctl of 0x21/0x19/0x14, the
data source and the resulting Jack_State with timestamps, publishes nothing
(no notification, no `state.json`), and exits after N seconds (default 120),
removing its listeners. Plug and unplug during the run. It needs AppleALC's
verb user client (`alc-verbs` property or `alcverbs=1`).

## Commands

```
MSIJackAgent start [--plug-policy P]                  the LaunchAgent mode (publishes)
MSIJackAgent observe [--seconds N] [--plug-policy P]  foreground check, publishes nothing
MSIJackAgent version | help
P = any-plug-headset (default) | pin-sense
```

The LaunchAgent runs `start --plug-policy any-plug-headset`.

## Layout

```
Sources/JackAgentCore/   pure logic (Foundation only): GET-verb allowlist and
                         conduit, observational classifier and plug policy,
                         command-line parsing, combined-output
                         resolver, debounce, MSI gate, lifecycle bounds,
                         listener registry, log rate limiter.
Sources/MSIJackAgent/    the executable: CoreAudio listener, verb client
                         (transport of the conduit), IORegistry identity,
                         power/wake, publication, observe mode.
Tests/JackAgentCoreTests unit tests (no hardware), including the refusal and
                         source no-write tests.
.backup-pre-observational/  Sources/Tests/Makefile/README/NOTICE before the
                         observational rework (with SHA256SUMS).
com.msi.jackagent.plist  LaunchAgent plist (installed only by scripts/install.sh).
NOTICE                   MicFix / ComboJack / Linux attribution.
```

## Build & test

```sh
make                # check-nowrite, then release build
make test           # check-nowrite, then swift test
make check-nowrite  # source check only
make swiftc         # direct swiftc fallback (no SwiftPM)
```

Only public macOS SDK frameworks (CoreAudio, IOKit, CoreFoundation,
Foundation), so the Command Line Tools are enough.
`forks/routing-coordinator` links `JackAgentCore` (JackState, combined-output
resolver, listener registry, log rate limiter).

## Logs

Unified log, subsystem `com.msi.jackagent`:
`log show --last 1h --predicate 'subsystem == "com.msi.jackagent"'`. Every
line is rate-limited to once per 60 s per text (Req 12.4). `observe` prints to
stdout.

## Attribution

The user-client conduit is derived in part from MicFix (© WingLim). Versions
up to 1.0.0 also used ComboJack and Linux Realtek COEF facts, removed in 2.0.0.
See `NOTICE`.

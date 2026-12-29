# Hardware notes

These are the measurements behind the mic pin write. Everything here comes from my MSI Modern 14 C12MO (MS-14J1) in December 2026. I don't know how any of it behaves on other boards.

## Test setup

| | |
|---|---|
| HD Audio controller | `8086:51C8`, subsystem `1462:13FE` |
| Codec | Realtek ALC256, `10EC:0256`, subsystem `1462:13FE` |
| macOS | Sequoia 15.8.3, AppleHDA 600.2 |
| Drivers | AppleALC 1.9.8 (layout 88), IntelSSTDMIC 1.0.8 (layout 7), Lilu 1.7.3 nightly |

The codec nodes that matter:

- `0x21`: headphone pin of the 3.5 mm jack. Its pin sense says whether something is plugged in.
- `0x19`: headset mic pin of the same jack. Under layout 88 its config default is `0x02811020` and it sends unsolicited responses with tag 5.

The internal mic is a digital array on the Intel DSP, not on the codec. macOS shows the two inputs as AppleHDA data sources `line` (headset) and `imic` (internal). The combined output lists only its current data source, `ispk` or `hdpn`, so the service matches it on either one.

## The mic pin control

Pin widget control is read with verb `0xF07` and written with `0x707`.

| Bit | Meaning |
|---|---|
| 5 | Input enable |
| 2:0 | VREF: `000` Hi-Z, `001` 50%, `010` ground, `100` 80% |

I've seen four values on `0x19`: `0x02` and `0x04` with input off, `0x22` and `0x24` with input on. `0x707` replaces the whole byte. There's no way to set one bit atomically.

## The missed headset

Sometimes a headset showed up as headphones because `0x19` pin sense stayed absent.

In 68 insertions logged on 28 December:

| Input on `0x19` | Mic detected |
|---|---|
| Enabled | 46 of 46 |
| Disabled | 0 of 22 |

The old layout 200 stack had the same miss on 13 December with the pin at `0x04`.

A controlled write confirmed it. With a headset in and the pin at `0x02`, sense stayed absent for 2 s. Writing `0x22` made it present after 615 ms. Writing `0x02` back left it present until I unplugged about 40 s later. Then I reinserted five times at `0x02` without writing, and all five were missed.

Recording also "fixes" detection, because AppleHDA enables input when a stream starts. In three recordings from idle, sense turned present 593 to 616 ms after AppleHDA wrote `0x24`. After the last one it stayed present for 119 s after the codec powered down.

The node being in D3 didn't stop detection, and ground VREF (`0x22`) was enough. The HDA specification doesn't require input enable for presence detect. This is just what this codec does.

## What AppleHDA does with the pin

AppleHDA writes the same register and knows nothing about the service. I watched it with `pinwatch`. Nothing else in those runs was writing the pin, so I attribute these writes to AppleHDA.

| When | Pin control |
|---|---|
| Headset stream starts from idle | `0x02` to `0x04`, then `0x24` about 500 ms later |
| Going idle | `0x24` to `0x22`, then `0x02` about 500 ms later, and the node goes to D3 |
| Insertion, unplug, stream stop | No write |

- It goes idle 10 or 15 s after an unplug, and about 31 s after a recording with the headset left in.
- `kAudioDevicePropertyDeviceIsRunningSomewhere` turns true about 500 ms after the `0x04` write, so it can't warn that AppleHDA is about to use the pin.
- AppleALC's layout 88 boot and wake verbs never write this register.
- The pin isn't always parked. After one boot it stayed at `0x22` for several minutes.

That's why the service only takes the pin from `0x02` and only restores it if it still reads `0x22`. It writes `0x22` rather than `0x24` because AppleHDA writes `0x24` next when a stream starts from `0x04`, and the two writers would look the same.

## Leftover mic reading

With input off, `0x19` can keep reporting a mic after the plug is gone. I saw it with nothing plugged once on its own and after 2 of 5 unplugs in one diagnostic run. Writing `0x22` cleared it by the first read, 7 to 13 ms later. That's the unplug cleanup.

## Detection timings

From the service log of the last test run on 29 December, times measured from the jack event:

| Case | Result |
|---|---|
| Headset, pin parked, with the write | 7 insertions, 639 to 648 ms |
| Headset, input already on, no write | 5 insertions, 586 to 601 ms |
| Unplug cleanup | 2 unplugs, leftover cleared in 11 to 12 ms, about 37 ms after the event |
| Headphones result | 5 insertions, about 2 s (the full deadline) |

I didn't record which insertions in that run had the earphone button held, so I can't say whether any of the five headphones results were misses.

Releases up to 0.1.4 waited 300 ms and rechecked 700 ms later, about 1.07 s in total, and still missed when input was off.

## Headset or headphones?

I only have earphones with a mic. To fake plain headphones I held the centre button during insertion, then enabled input and watched `0x19`.

| Case | Mic reported |
|---|---|
| Normal insertion | 9 of 11 |
| Button held during insertion | 0 of 10 |
| Nothing plugged | Never turned on by a write |

So the pin looks like it senses the mic contact rather than copying the jack switch, but I can't call it proven:

- I couldn't confirm that the button really grounds the mic contact. The recording while holding it didn't show a clear drop in level.
- The two missed normal insertions are unexplained. The write read back correctly and the headset stayed in.
- I haven't tried a real 3-pole plug.

## Linux on this laptop

Checked against Linux 6.12 (`adc2186`):

- No quirk matches `1462:13FE`, so Realtek's headset-mode code never runs on this board.
- The generic parser treats `0x19` as a normal mic jack and keeps its input enabled (`0x24`).
- The ALC256 shutdown path leaves the mic pin alone (`alc_headset_mic_no_shutup`).
- The CTIA/OMTP check on COEF `0x46` only picks a wiring type. It has no "no mic" result.

## Things that didn't work

**Linux's CTIA/OMTP coefficient sequence.** On 13 December a probe with a headset in wrote COEFs `0x1b`, `0x06`, `0x45` and `0x49`, COEFEX `0x57` and the mic pin control, then read the mic as absent. Its cleanup never ran because of a separate bug. After that AppleHDA stopped seeing unplugs and the output stayed on headphones until a reboot. The left-over jack coefficients are the likely cause. I don't write vendor coefficients any more.

**Treating every plug as a headset.** It works with my earphones, but plain headphones would move the input to a mic that isn't there.

**Rechecking later.** A second read 700 ms after the first one doesn't help while input is off.

**Keeping input enabled all the time,** like Linux does. It leaves the codec modified and AppleHDA rewrites the pin on its own schedule anyway.

**Opening a recording stream** so AppleHDA enables the pin. The service shouldn't record.

I also looked for a CoreAudio property that would make AppleHDA enable the pin and didn't find one. A driver fork or a new kext isn't needed for a single verb.

### From the old layout 200 stack

These only mattered with my custom AppleALC layout, which layout 88 replaces:

- AppleHDA created no input device for `0x19` typed as a jack mic. It had to be typed as Line In.
- Starting a recording from cold put a bias transient on the mic path (+0.54 of full scale, settling after about 7.5 s) that saturated the ADC at high gain. Layout 41's LineIn DSP chain with its high-pass filter and a pin boost of 1 instead of 3 fixed it.

## Still untested

- Sleep and wake with this version of the service.
- Killing the service while it holds the pin. The pin stays at `0x22`, and I haven't checked whether AppleHDA restores it.
- Rapid plugging and unplugging, measured properly.
- Recording while an insertion check is running.
- Headphones without a mic, standalone mics and other headsets.

## Tools

The diagnostic tools are in [Diagnostics](../Diagnostics). They aren't part of the package. Build one with `swiftc`:

```sh
swiftc -O -o /tmp/pinwatch Diagnostics/pinwatch.swift
/tmp/pinwatch 60
```

| Tool | What it does | Writes to the codec |
|---|---|---|
| `pinwatch.swift` | Prints every change on the mic pin, jack senses, codec power and CoreAudio state | No |
| `mictest.swift` | Records an input and prints its level per second | No |
| `pintest.swift` | Reproduces the miss: enables input with a headset in and times detection | `0x19` only |
| `discriminate.swift` | Guided headset versus held-button test. Has `--dry-run` and `--simulate` | `0x19` only |

The codec tools need AppleALC's verbs enabled. Stop the service before running one of the two that write:

```sh
launchctl bootout gui/$UID/com.asaadkhan.alderlakeaudio.service
```

And start it again afterwards:

```sh
launchctl bootstrap gui/$UID /Library/LaunchAgents/com.asaadkhan.alderlakeaudio.service.plist
```

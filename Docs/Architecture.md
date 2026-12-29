# Architecture

AlderLakeAudio is scoped to the coordination service. AppleALC and IntelSSTDMIC are external runtime dependencies, not forks maintained here.

- AppleALC layout 88: speakers, headphones, analog headset input.
- IntelSSTDMIC layout 7: internal digital mic through AppleHDA.
- AudioService: input selection.

Before sending a codec command, the service checks the PCI identity, the ALC256 codec and subsystem IDs and layout 88, and refuses to run on a mismatch. It reaches the codec through AppleALC's user client.

## Input selection

The service resolves the two AppleHDA inputs by their controller UID prefix and input data-source IDs (`imic` and `line`). Device names and enumeration order are not used. Missing or ambiguous roles are not selected.

| Jack state | Meaning | Selected input |
|---|---|---|
| `headset` | Headphone and mic presence | Headset mic |
| `headphones` | Headphone presence only | Internal mic |
| `unplugged` | No headphone presence | Internal mic |
| `unknown` | A codec read failed | No change |

Selection happens when the jack state changes. An external default input is kept, and so is a manual built-in choice while the state is unchanged. A missing default input is replaced. Wake reads the jack again and applies selection only if the state differs from the last known one. The service never sets an output device.

## Jack detection

The service reads the jack on native output data-source and jack-connection notifications, when the output device reappears, at start and after wake. Node `0x21` reports headphone presence and node `0x19` reports headset microphone presence. There is no idle polling and no recording.

On this codec a newly inserted microphone is reported only while input enable (bit 5 of pin widget control) is set on `0x19`. In 68 insertions logged on 28 December 2026, 46 of 46 with input enabled reported the microphone and 0 of 22 with input disabled did. AppleHDA parks the pin at `0x02`, input disabled, when idle. With input disabled, the pin can also keep reporting a microphone after the plug is removed.

| First read | Action |
|---|---|
| Both present, or both absent | Publish `headset` or `unplugged` without writing. |
| Headphone only | Insertion check. If the pin reads `0x02`, write `0x22`. Read `0x19` every 10 ms until it reports presence (`headset`) or 2 s have passed (`headphones`). With any other pin value, read without writing. |
| Mic only | Unplug cleanup. If the pin reads `0x02`, write `0x22`, read `0x19` until absent or for 200 ms, and publish `unplugged`. With any other pin value, publish `unplugged` without writing. |

The check acts on the first event, with no settle delay. Every result is logged with its timing. The interval and bounds are start values to be tuned by hardware validation.

A further event during an insertion check reads `0x21` again. An unplug ends the check. Sleep, stop and fatal errors end a check or cleanup and restore the pin.

## The shared codec register

The only codec write is `SET_PIN_WIDGET_CONTROL` (`0x707`) on node `0x19`, with the value `0x22` or `0x02`. The other codec commands are reads of pin sense (`0xF09`) and pin widget control (`0xF07`).

AppleHDA writes the same register and does not coordinate with the service. The service therefore:

- claims the pin only if it reads `0x02`, and confirms the write by reading it back;
- stops writing as soon as the pin reads anything other than `0x22`;
- writes `0x02` back only if it claimed the pin and it still reads `0x22`.

The codec has no atomic update, so an AppleHDA write between a read and the service's write can be overwritten.

## Known edge cases

- If a headset is swapped for headphones during sleep, while the service is not running, or faster than the service reads the jack, a leftover mic reading can make the headphones appear as `headset` until they are unplugged.
- An insertion shortly before AppleHDA parks the pin is not claimed and can read as `headphones` until the next insertion or recording.
- A service killed while it has the pin claimed leaves it at `0x22`. Whether AppleHDA restores it has not been measured.

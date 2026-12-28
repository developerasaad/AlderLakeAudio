# Architecture

AlderLakeAudio is now scoped to the coordination service. AppleALC and IntelSSTDMIC are external runtime dependencies, not forks maintained here.

- AppleALC layout 88: speakers, headphones, analog headset input.
- IntelSSTDMIC layout 7: internal digital mic through AppleHDA.
- AudioService: input routing.

The service listens to native output data-source and jack connection notifications, reads the supported ALC256 pins through AppleALC's user client and selects the CoreAudio default input. It resolves the two AppleHDA inputs using their controller UID prefix and input data-source IDs (`imic` and `line`). Device names and enumeration order are not used. Missing or ambiguous roles are not selected. Manual and external selections are handled by the existing routing state machine.

## Jack detection

Pin 0x21 reports headphone presence; pin 0x19 reports headset microphone presence. The existing observation schedule waits 300 ms and, when necessary, rechecks the mic after a further 700 ms. No continuous polling or recording is performed. The codec interface remains read-only.

On 28 December the upstream experiment switched in about 1.1 s on insertion and 0.3 s on removal. Fourteen insertions held at least 1.1 s succeeded when the mic pin was active. Other insertions were missed when it was inactive, including on the original stack. Recording once appeared to reactivate the pin; the cause and a corrective mechanism remain unverified.

Do not treat an empty mic sense as proof that the accessory has no microphone when the mic pin is inactive. The existing classifier still has this limitation. Before any release, establish the relationship between pin control, sense, power state and VREF on the physical machine. Do not introduce silent recording, assume every plug has a mic, or send speculative codec writes.

## Validation remaining

Use the temporary EFI for testing, not the working installation. Check both physical capture paths, pin-off insertions, latency, quick replugs, sleep/wake, external inputs and headphones without a mic. Compare with the previous stack. No release until the shared detection fault is understood and reliability is established.

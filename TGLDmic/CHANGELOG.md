# Changelog

## v1.0.0 — Acer Aspire 5 A515-57 final project release (2026-11-29)

Final distribution of hardware-validated RC2 kernel 0.5.2 + RC3 HAL 0.5.3, with no changes to the capture code. Exact Acer PCI/subsystem profile, pinned Intel SOF firmware, stereo IPC3 DMA, on-demand DSP, CoreAudio input, gain/mute, native imic source, manual Siri and Dictation. Bilingual documentation, complete ZIP, checksums, installer and removal/rollback. P2 crackle, missing hands-free Siri setting, untested sleep/wake and other models remain limitations.

### RC3
Native input-source selector, model name, CoreAudio property inspection. Physical verification: built-in input, clean voice recording, manual Siri, Dictation, speakers; eight capture generations observed without quarantine at collection.

### RC2
Continuous on-demand stereo PCM capture and HAL integration. Physical verification: voice, input meter, gain, mute, speakers, repeated pipeline boot and teardown. P2 failure reported.

### RC1
Physical PCI profile, pinned SOF 2.2, ABI gate, Linux-derived IPC3 setup, two-channel DMA. Hardware report: FW_READY, 31 successful IPCs and 396136 stereo frames, power-down and gating restored.

Earlier upstream history is retained in Git.

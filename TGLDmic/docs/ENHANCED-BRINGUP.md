# TGLDmic-Enhanced — Alder Lake bring-up

Baseline: upstream TGLDmic 0.5.0, commit d13dafa48fe618db743a0b6fac77ad238fdaf3a1.
Upstream: https://github.com/labrouss/TGLDmic . Retain original BSD-3-Clause notices and Intel firmware terms.

Target: Acer Aspire A515-57 / i5-12450H / macOS Tahoe; DMIC reported by owner. PCI 8086:51c8 is a hypothesis pending physical discovery. Do not assume subsystem, codec, channel count, IPC or topology.

## E1 discovery
- [x] Fork and pin baseline.
- [x] Add passive hardware collection tool.
- [ ] Confirm real PCI/subsystem IDs and NHLT, SOF firmware/ABI/topology on Linux.
- [ ] Run baseline build and regression tests.
- [ ] Verify active HDA driver on Tahoe.

Run from Linux live environment: `sudo bash tools/collect-enhanced-hardware.sh`.
Run from macOS: `bash tools/collect-enhanced-hardware.sh`.
Review outputs before sharing. No recording, PCI writes, MMIO dumps or module reload.
Linux kernel logs may be restricted; missing evidence is not a pass.

## E2 platform support
- Separate Alder Lake platform from TGL/CML; identify physical PCI config before considering spoof.
- Add exact confirmed PCI match and observer-only path; block firmware selection fallback on unsupported hardware.
- Add Intel production-signed sof-adl.ri IPC3 with pinned provenance/hash and verified redistribution terms.
- Test platform matching and firmware selection; preserve existing platform behavior.

## E3 boot and IPC
- Compare Linux SOF intel/pci-tgl.c, hda-loader.c and platform masks with upstream.
- Verify DMA address mapping, ROM state, SPIB, no-snoop and mailbox ABI.
- Never reset shared HDA controller; verify stream ownership, cleanup and bounded retries.
- Hardware gate: FW_READY using correct firmware and no audio output regression.
- No boot/service tests until discovery, spare EFI and rollback path are ready.

## E4–E9
E4: capture specific NHLT/topology/IPC sequence; validate PCM and channels.
E5: validate HAL, privacy, CoreAudio and coexistence with existing audio driver.
E6: power management, recovery, concurrency and repeated sleep/wake testing.
E7: optional audio quality improvements after measured baseline.
E8: reproducible installer, uninstall and stable release after physical validation.
E9: expand to other Intel platforms only with verified hardware.

## Current status
ADL-P candidate 8086:51c8 now matches and is isolated in a PCI-only observer (no BAR mapping, DMA, IPC, timers or firmware boot). Existing boot overrides cannot select legacy firmware for this physical ID. Check IORegistry properties EnhancedObserverOnly, FirmwareBootAllowed and PciSubsystemVendorDeviceId. No hardware compatibility or firmware boot success claimed. Source contract tests and CI workflow added; execution results must be checked. Use a spare EFI, not the production EFI, even for observer tests.
References: https://github.com/torvalds/linux/blob/master/sound/soc/sof/intel/pci-tgl.c ; https://github.com/thesofproject/sof-bin ; https://github.com/itsyvintsyspider/OhMyDSP .

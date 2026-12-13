# Package 02 — staged validation

Status: development only. No Alder Lake DSP boot or capture is enabled.

1. On Ubuntu live USB run `sudo bash tools/collect-enhanced-hardware.sh`.
2. Inspect `NHLT.bin` with `python3 tools/parse-nhlt.py <capture-dir>/NHLT.bin`. Review results; the parser only declares endpoints and formats, not physical mic count or PDM clock.
3. Confirm the Linux SOF driver, IPC protocol, firmware/ABI, topology and PCM device. Capture working microphone IPC using a reviewed adaptation of upstream linux/capture-sof-dmic.sh, with MMIO/BAR/debugfs modes disabled. Do not reuse the HP replay on Acer.
4. Check CI source, host, and macOS Intel build results. Build observer only. No release tag yet.
5. If testing observer, use a spare OpenCore USB and no HAL installer, no experimental boot arguments; preserve the working EFI. Check `ioreg -r -c TGLDmic -l -w0` for EnhancedObserverOnly, FirmwareBootAllowed, PciVendorDeviceId, PciSubsystemVendorDeviceId and FirmwareCandidateBytes. Kill switch: -tgldmicoff. Revert to the working EFI if anything fails.
6. Only after physical discovery, review a separate ADL bring-up change enabling controlled DSP boot with matching firmware and verified stream ownership. Validate FW_READY and audio output before enabling capture.
7. Adapt topology, DMA and HAL together for the actual channel configuration. Test capture, sleep/wake, repeated starts and AppleALC coexistence.

## Gates
- OEM evidence and firmware identity: documented.
- Firmware generator, bounds checks, NHLT parser, host tests: implemented, CI required.
- DSP ROM/ABI validation, IPC responses, hardware stream ownership, actual DMIC topology and signal: pending hardware.
- RC for recording: blocked; observer build only, no supported hardware claim.

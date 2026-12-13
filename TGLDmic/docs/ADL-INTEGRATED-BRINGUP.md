# Integrated Alder Lake bring-up — experimental, not a microphone release

Goal: first verified internal DMIC capture on Acer Aspire A515-57, then CoreAudio and stability.
Keep the original TGLDmic credits and license. Do not distribute OEM firmware or Windows DLLs.

## Technical basis
- Intel SST/cAVS 2.5 integrates HDA and DSP with dedicated PDM microphone interface. DMIC bitstream is decimated to PCM by the DSP path, not the Realtek codec.
- Linux SOF uses ALSA/ASoC topology, IPC control, and HDA host DMA. IPC commands configure the firmware pipeline; sample data travels through the DMA ring, not IPC.
- Windows OEM Intel SST uses its own firmware and audio driver stack; WaveRT is a reference model for streaming, not a verified internal implementation of this OEM binary.
- macOS: retain C++17 IOKit kext and AudioServerPlugIn HAL. Use user space for floating point and PCM mixing; Python for firmware/NHLT tools. DriverKit is Apple's modern alternative, but PCI matching/entitlements and coexistence with the existing HDA driver need separate validation.
- SOF latest platform documentation lists IPC4 for ADL; the pinned SOF v2.2 Intel-signed IPC3 candidate is selected to match the original driver architecture, not because all ADL systems use IPC3.

References:
- https://thesofproject.github.io/latest/platforms/index.html
- https://github.com/torvalds/linux/blob/master/sound/soc/sof/intel/pci-tgl.c
- https://github.com/torvalds/linux/blob/master/sound/soc/sof/intel/tgl.c
- https://github.com/torvalds/linux/blob/master/include/acpi/actbl2.h
- https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/wave-filters
- https://developer.apple.com/documentation/coreaudio/building-an-audio-server-plug-in-and-driver-extension
- https://developer.apple.com/documentation/driverkit

## One evidence collection
Boot Ubuntu live USB natively; from repo run:
```sh
sudo bash tools/collect-acer-dmic.sh --record
```
This is opt-in local recording; the archive contains levels and metadata, not WAV. Review contents before sharing. It does not reload modules or write registers. If Linux does not expose IPC messages, reboot live USB with SOF IPC3 debug arguments appropriate to its kernel. Confirm actual firmware/ABI and topology; IPC4 requires different work. No HP replay on Acer.

## Boot-only experiment
Default ADL remains PCI-only observer. Experimental code exists for an explicit -tgldmicadlboot on exact physical PCI 8086:51c8 and subsystem 1025:1616, with embedded pinned firmware. No capture, service registration, HAL installation or manual legacy firmware/core overrides on ADL. Candidate match is not proof of board compatibility. Do not use the opt-in before real hardware discovery and review of firmware/stream ownership. Spare bootable EFI only; kill switch -tgldmicoff. Never unload a quarantined DMA loader; reboot via known-working EFI if failure. No HDA global reset. Idle descriptor checks are not exclusive ownership: concurrent HDA use remains a hardware risk.
  
## Capture and HAL
ADL capture is deliberately blocked until an actual matching IPC3 trace/profile exists. HAL negotiates 1/2/4-channel S32_LE 48k geometry and stereo conversion; the kernel still exposes the legacy 4-channel profile only. No audio effects or automatic gain processing until baseline recordings. Existing source-level fixes and host tests do not prove runtime behavior. Keep HAL uninstalled until real capture and user-client access control are reviewed.

## Release criteria
CI: source/host tests, firmware identity, Intel kext and HAL build; downloadable boot-only artifact if successful. Actual FW_READY, PCM transport, CoreAudio recording, sleep/wake, output coexistence, access control, stability, install/uninstall and other platforms remain unverified. No production release or universal support claim.

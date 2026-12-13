# Acer Aspire A515-57 OEM audio evidence

Source: user-supplied Acer Windows audio package Audio_Realtek_6.0.9514.1_W11x64_A.zip. No proprietary binary is redistributed.

- `IntcDMicExtT_Acer_10251627.inf` declares `INTELAUDIO\\CTLR_DEV_51C8&LINKTYPE_02&DEVTYPE_00&VEN_8086&DEV_AE20&SUBSYS_16161025&REV_10EC`.
- This is an OEM matching candidate for PCI 8086:51c8, NHLT PDM link type 2, DMIC device AE20, subsystem 1025:1616. It does not prove these IDs on the actual unit.
- The archive's directory identifies ALC256M; this is the HDA codec family, not the DSP.
- `IntelHDASST/Topology/IntcOEDTopology.xml` (42083 bytes) is a Windows DSP topology reference, not a SOF IPC3 pipeline.
- `IntelHDASST/Fw/dsp_fw_adl_release.bin` (653444 bytes) is the OEM Windows firmware and is not used.
- Actual hardware capture is required for physical IDs, NHLT endpoints, PDM settings, SOF ABI, selected topology, channel mapping and IPC3 messages.

Linux reference:
- https://github.com/torvalds/linux/blob/master/sound/soc/sof/intel/pci-tgl.c
- https://github.com/torvalds/linux/blob/master/sound/soc/sof/intel/tgl.c
- The shared Tiger Lake/Alder Lake descriptor has four cores, initial core mask 1 and host-managed mask BIT(0). This is a source-level finding, not runtime proof.
- https://github.com/torvalds/linux/blob/master/include/acpi/actbl2.h defines NHLT endpoint and format structures.

Firmware candidate:
- SOF v2.2, Intel-signed directory, upstream commit 68300546a0279f7b244c223606bfcf760c00136f.
- https://github.com/thesofproject/sof-bin/blob/68300546a0279f7b244c223606bfcf760c00136f/v2.2.x/sof-v2.2/intel-signed/sof-adl.ri
- 525056 bytes, SHA256 294e5a51b1d3fc4ceda57780927c2a2ec95bb5d23477f879a9fb648c6c01cb30.
- XMan offset 768, payload magic $CPD. Hash proves identity with pinned bytes, not cryptographic verification of the Intel signature or compatibility with this machine.
- Firmware stays out of git and is fetched optionally for CI builds. Keep original Intel licence; review redistribution terms before distributing any binary containing it.

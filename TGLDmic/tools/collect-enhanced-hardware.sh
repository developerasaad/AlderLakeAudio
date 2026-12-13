#!/usr/bin/env bash
# Passive discovery only: no module reload, MMIO, PCI writes or recording.
set -euo pipefail
umask 077
out="${1:-tgldmic-discovery-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$out"
case "$(uname -s)" in
Linux)
  uname -r > "$out/kernel.txt"
  lspci -nnk -s 00:1f.3 > "$out/pci.txt"
  lspci -nnv -s 00:1f.3 >> "$out/pci.txt"
  for name in vendor device subsystem_vendor subsystem_device class revision; do
    f="/sys/bus/pci/devices/0000:00:1f.3/$name"
    if [ -r "$f" ]; then printf '%s=' "$name"; cat "$f"; fi
  done > "$out/pci-ids.txt"
  (dmesg 2>/dev/null || true) | grep -iE 'sof|dmic|nhlt|snd_hda|soundwire' > "$out/sof-log.txt" || true
  if command -v arecord >/dev/null; then arecord -l > "$out/pcm.txt" 2>&1 || true; fi
  if [ -r /proc/asound/cards ]; then cp /proc/asound/cards "$out/cards.txt"; fi
  if [ -r /sys/firmware/acpi/tables/NHLT ]; then cp /sys/firmware/acpi/tables/NHLT "$out/NHLT.bin"; else echo 'NHLT unavailable or permission denied' >&2; fi
  ;;
Darwin)
  sw_vers > "$out/macos.txt"
  for node in HDEF HDAS; do
    ioreg -r -n "$node" -d 1 -l -w0 | grep -E 'device-id|vendor-id|subsystem-id|subsystem-vendor-id|layout-id|class-code|IOName|compatible' > "$out/$node.txt" || true
  done
  kmutil showloaded 2>/dev/null | grep -iE 'HDA|ALC|DSP|Lilu' > "$out/audio-kexts.txt" || true
  system_profiler SPAudioDataType > "$out/audio.txt"
  ;;
*) echo 'Unsupported OS' >&2; exit 1 ;;
esac
echo "Discovery saved to $out. Review before sharing; no audio was recorded."

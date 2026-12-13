#!/usr/bin/env bash
# Run on a Linux live USB; no module reload, MMIO, tracefs writes or system configuration.
# With --record, capture a short local sample and include only per-channel metrics, not audio.
set -euo pipefail
umask 077
export LC_ALL=C
record=0
if [[ "${1:-}" == "--record" ]]; then record=1; shift; fi
out="${1:-$PWD/tgldmic-acer-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$out"
out="$(cd "$out" && pwd)"
base="$(cd "$(dirname "$0")" && pwd)"
[[ "$(uname -s)" == Linux ]] || { echo "Run from Linux"; exit 1; }
bash "$base/collect-enhanced-hardware.sh" "$out"
[[ ! -f "$out/NHLT.bin" ]] || python3 "$base/parse-nhlt.py" "$out/NHLT.bin" > "$out/NHLT.json" || true
cat /proc/asound/pcm > "$out/alsa-pcm.txt" 2>/dev/null || true
# Record the Linux-selected topology/firmware and IPC ABI where kernel logs expose them.
dmesg 2>/dev/null | grep -iE 'sof|dmic|nhlt|snd_hda|soundwire' > "$out/sof-boot.txt" || true
if [[ "$record" == 1 ]]; then
  command -v arecord >/dev/null || { echo "arecord unavailable"; exit 1; }
  tmp="$(mktemp -d)"
  trap 'rm -rf "$tmp"' EXIT
  # No fixed PCM/card number; use an explicitly enumerated DMIC on the Intel audio controller.
  while IFS= read -r line; do
    if [[ "$line" =~ ^card[[:space:]]+([0-9]+):.*device[[:space:]]+([0-9]+):.*[Dd][Mm][Ii][Cc] ]]; then
      card="${BASH_REMATCH[1]}"; pcm="${BASH_REMATCH[2]}"
      device="$(readlink -f "/sys/class/sound/card$card/device" || true)"
      [[ "$device" == *0000:00:1f.3* ]] || continue
      printf '%s\n' "hw:$card,$pcm" >> "$out/dmic-candidates.txt"
      echo "Testing hw:$card,$pcm (speak near the microphone)"
      for ch in 2 4 1; do
        wav="$tmp/sample.wav"
        if arecord -D "hw:$card,$pcm" --dump-hw-params -f S32_LE -c "$ch" -r 48000 -d 4 "$wav" > "$out/pcm-$card-$pcm-$ch.txt" 2>&1; then
          python3 - "$wav" > "$out/levels-$card-$pcm.txt" <<'PY'
import math, struct, sys, wave
with wave.open(sys.argv[1], "rb") as f:
    c, rate, n = f.getnchannels(), f.getframerate(), f.getnframes()
    raw = f.readframes(n)
samples = struct.unpack("<" + str(len(raw)//4) + "i", raw)
print("channels", c, "rate", rate, "frames", n)
for i in range(c):
    v = samples[i::c]
    rms = math.sqrt(sum(x*x for x in v)/max(1,len(v)))/2**31
    peak = max((abs(x) for x in v), default=0)/2**31
    print("channel", i, "rms_dbfs", round(20*math.log10(max(rms,1e-12)),2), "peak", round(peak,6))
PY
          rm -f "$wav"; break
        fi
        rm -f "$wav"
      done
    fi
  done < <(arecord -l)
  dmesg 2>/dev/null | grep -iE 'sof|dmic|nhlt|ipc|message payload|widget|pipeline' > "$out/sof-capture.txt" || true
fi
tar -czf "$out.tar.gz" -C "$(dirname "$out")" "$(basename "$out")"
echo "Review and share $out.tar.gz. No microphone WAV is included."

#!/bin/bash
set -eu
out="${1:-$HOME/Desktop/acer-adl-rc1.txt}"
{
 echo "=== TGLDmic RC1 ==="
 date
 sw_vers
 kmutil showloaded 2>/dev/null | grep -iE 'tgldmic|applealc|whateverxe|hda' || true
 ioreg -r -c TGLDmic -l -w0
 system_profiler SPAudioDataType
} > "$out"
echo "$out"

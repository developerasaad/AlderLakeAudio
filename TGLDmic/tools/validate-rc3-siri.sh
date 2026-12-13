#!/bin/bash
set -u
cd "$(dirname "$0")"
out="$HOME/Desktop/acer-rc3-siri.txt"
{
date
sw_vers
/usr/libexec/PlistBuddy -c 'Print CFBundleVersion' /Library/Audio/Plug-Ins/HAL/TGLDmic.driver/Contents/Info.plist
chmod u+x ./inspect-rc3-source
./inspect-rc3-source
system_profiler SPAudioDataType
ioreg -r -c TGLDmic -l -w0 | grep -E '"(TGLDmicVersion|Streaming|StreamGeneration|CaptureResult|ADLServiceAllowed|CaptureQuarantined)"'
} > "$out" 2>&1
echo "$out"

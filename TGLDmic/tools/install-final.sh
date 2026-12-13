#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
[ "$(id -u _coreaudiod)" = 202 ] || { echo "Unsupported CoreAudio user UID"; exit 1; }
shasum -a 256 -c SHA256SUMS.txt
[ "$(/usr/libexec/PlistBuddy -c 'Print CFBundleVersion' TGLDmic.driver/Contents/Info.plist)" = 0.5.3 ]
report="$(ioreg -r -c TGLDmic -l -w0)"
grep -q '"ADLServiceAllowed" = Yes' <<< "$report" || { echo "Boot with -tgldmicadlsvc first"; exit 1; }
grep -q '"TGLDmicVersion" = "0.5.2"' <<< "$report" || { echo "Expected kernel 0.5.2"; exit 1; }
grep -q '"CaptureQuarantined" = No' <<< "$report" || { echo "Kernel not ready; reboot and check"; exit 1; }
dest=/Library/Audio/Plug-Ins/HAL/TGLDmic.driver
backup=/Library/Audio/Plug-Ins/TGLDmic-Enhanced-v1.0.0.previous
stage="/Library/Audio/Plug-Ins/.TGLDmic-Enhanced-stage-$$"
[ ! -e "$backup" ] || { echo "Previous HAL backup exists; uninstall first or preserve it manually"; exit 1; }
sudo mkdir -p "$(dirname "$dest")"
sudo ditto TGLDmic.driver "$stage"
sudo chown -R root:wheel "$stage"
sudo chmod -R go-w "$stage"
sudo chmod 755 "$stage/Contents/MacOS/TGLDmic"
if [ -e "$dest" ]; then sudo mv "$dest" "$backup"; fi
if ! sudo mv "$stage" "$dest"; then
  if [ -e "$backup" ]; then sudo mv "$backup" "$dest"; fi
  exit 1
fi
sudo killall coreaudiod || true
echo "Installed HAL 0.5.3. Select Internal Microphone (TGLDmic)."

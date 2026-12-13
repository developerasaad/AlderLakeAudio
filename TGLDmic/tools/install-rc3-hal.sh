#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
dest=/Library/Audio/Plug-Ins/HAL/TGLDmic.driver
backup=/Library/Audio/Plug-Ins/TGLDmic-RC2.backup
stage="/Library/Audio/Plug-Ins/HAL/.TGLDmic-RC3-stage-$$"
[ -d "$dest" ] || { echo "RC2 HAL not installed"; exit 1; }
[ ! -e "$backup" ] || { echo "Existing rollback backup: use rollback-rc3-hal.sh first"; exit 1; }
[ "$( /usr/libexec/PlistBuddy -c 'Print CFBundleVersion' "$dest/Contents/Info.plist" )" = 0.5.2 ] || { echo "Expected RC2 HAL 0.5.2"; exit 1; }
[ "$( /usr/libexec/PlistBuddy -c 'Print CFBundleVersion' TGLDmic.driver/Contents/Info.plist )" = 0.5.3 ]
shasum -a 256 -c SHA256SUMS.txt
ioreg -r -c TGLDmic -l -w0 | grep -q '"ADLServiceAllowed" = Yes' || { echo "RC2 kernel service not enabled"; exit 1; }
sudo ditto TGLDmic.driver "$stage"
sudo chown -R root:wheel "$stage"
sudo chmod -R go-w "$stage"
sudo mv "$dest" "$backup"
if ! sudo mv "$stage" "$dest"; then sudo mv "$backup" "$dest"; exit 1; fi
sudo killall coreaudiod || true
echo "RC3 HAL 0.5.3 installed. RC2 backup: $backup"

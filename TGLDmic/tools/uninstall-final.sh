#!/bin/bash
set -euo pipefail
dest=/Library/Audio/Plug-Ins/HAL/TGLDmic.driver
backup=/Library/Audio/Plug-Ins/TGLDmic-Enhanced-v1.0.0.previous
if [ -e "$dest" ]; then
  [ "$(/usr/libexec/PlistBuddy -c 'Print CFBundleVersion' "$dest/Contents/Info.plist")" = 0.5.3 ] || { echo "Unexpected HAL version; not removing"; exit 1; }
  sudo mv "$dest" "/Library/Audio/Plug-Ins/TGLDmic-Enhanced-v1.0.0.removed-$(date +%Y%m%d-%H%M%S)"
fi
if [ -e "$backup" ]; then sudo mv "$backup" "$dest"; fi
sudo killall coreaudiod || true
echo "HAL removed/restored. Reboot using original EFI to disable the kernel driver."

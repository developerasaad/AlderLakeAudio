#!/bin/bash
set -euo pipefail
dest=/Library/Audio/Plug-Ins/HAL/TGLDmic.driver
backup=/Library/Audio/Plug-Ins/TGLDmic-RC2.backup
[ -d "$backup" ] || { echo "No RC2 backup"; exit 1; }
if [ -e "$dest" ]; then sudo mv "$dest" "/Library/Audio/Plug-Ins/TGLDmic-RC3.saved-$(date +%Y%m%d-%H%M%S)"; fi
sudo mv "$backup" "$dest"
sudo killall coreaudiod || true
echo "RC2 HAL restored."

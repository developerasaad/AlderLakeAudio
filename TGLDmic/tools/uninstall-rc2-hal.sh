#!/bin/bash
set -euo pipefail
dest=/Library/Audio/Plug-Ins/HAL/TGLDmic.driver
if [ -d "$dest" ]; then
  sudo mv "$dest" "/Library/Audio/Plug-Ins/TGLDmic.driver.backup-$(date +%Y%m%d-%H%M%S)"
fi
sudo killall coreaudiod || true
echo "HAL removed; reboot with original EFI to disable kext."

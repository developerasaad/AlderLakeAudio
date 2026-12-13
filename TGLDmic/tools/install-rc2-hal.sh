#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
[ "$(id -u _coreaudiod)" = 202 ] || { echo "Unexpected _coreaudiod UID; stop."; exit 1; }
[ -d TGLDmic.driver ] || { echo "Missing HAL"; exit 1; }
ioreg -r -c TGLDmic -l -w0 | grep -q '"ADLServiceAllowed" = Yes' || { echo "Boot RC2 with -tgldmicadlsvc first"; exit 1; }
dest=/Library/Audio/Plug-Ins/HAL/TGLDmic.driver
if [ -e "$dest" ]; then
  echo "Existing TGLDmic HAL: remove/backup it manually before installing"; exit 1
fi
sudo mkdir -p "$(dirname "$dest")"
sudo ditto TGLDmic.driver "$dest"
sudo chown -R root:wheel "$dest"
sudo chmod -R go-w "$dest"
sudo killall coreaudiod || true
echo "Select Internal Microphone (TGLDmic) in Sound settings."

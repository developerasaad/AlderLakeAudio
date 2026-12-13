#!/bin/zsh
# Copyright (c) 2026 Asaad Khan. All rights reserved.
set -eu

label='com.asaadkhan.alderlakeaudio.service'
root='/Library/Application Support/AlderLakeAudio'
marker="$root/INSTALLATION"
agent="/Library/LaunchAgents/$label.plist"
hal='/Library/Audio/Plug-Ins/HAL/TGLDmic.driver'
receipt='com.asaadkhan.alderlakeaudio'

if [[ ${EUID} -ne 0 ]]; then
    print -u2 'Run this utility with sudo.'
    exit 1
fi

for path in "$root" "$agent" "$hal"; do
    [[ ! -L "$path" ]] || { print -u2 "Refusing to remove a symbolic-link installation path: $path"; exit 1; }
done

# Do not remove a HAL bundle at a shared system path unless this installation
# carries the package-owned marker written with the userspace payload.
if [[ -e "$hal" ]]; then
    [[ -f "$marker" ]] && /usr/bin/grep -Fqx 'identifier=com.asaadkhan.alderlakeaudio' "$marker" || {
        print -u2 'The project ownership marker is missing; the TGLDmic HAL was left in place.'
        exit 1
    }
    [[ -d "$hal" ]] || { print -u2 "Refusing to remove unexpected HAL path: $hal"; exit 1; }
fi

for uid in ${(u)$(/bin/ps -axo uid= | /usr/bin/awk '$1 > 0 { print $1 }')}; do
    /bin/launchctl bootout "gui/$uid/$label" 2>/dev/null || true
done

if [[ -e "$agent" ]] && [[ ! -f "$agent" ]]; then
    print -u2 "Refusing to remove unexpected LaunchAgent path: $agent"
    exit 1
fi
/bin/rm -f "$agent"
[[ ! -e "$hal" ]] || /bin/rm -rf "$hal"

for path in "$root/audioservice" "$root/LICENSE" "$root/NOTICE" "$root/uninstall.sh" "$marker"; do
    if [[ -e "$path" ]] && [[ ! -f "$path" ]]; then
        print -u2 "Refusing to remove unexpected payload path: $path"
        exit 1
    fi
    /bin/rm -f "$path"
done

if [[ -e "$root/LICENSES" ]]; then
    [[ -d "$root/LICENSES" && ! -L "$root/LICENSES" ]] || { print -u2 'Refusing to remove unexpected LICENSES path.'; exit 1; }
    /bin/rm -rf "$root/LICENSES"
fi
/bin/rmdir "$root" 2>/dev/null || true

if /usr/sbin/pkgutil --pkg-info "$receipt" >/dev/null 2>&1; then
    /usr/sbin/pkgutil --forget "$receipt" || { print -u2 'Could not forget the AlderLakeAudio receipt.'; exit 1; }
fi

print 'AlderLakeAudio userspace components were removed. Restart macOS to complete removal.'
print 'OpenCore-installed AppleALC.kext and TGLDmic.kext were not modified.'

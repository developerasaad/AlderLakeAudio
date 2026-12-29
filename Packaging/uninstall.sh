#!/bin/zsh
# Copyright (c) 2026 Asaad Khan. All rights reserved.
#
# Removes the userspace components installed by AlderLakeAudio.pkg. It is the
# only uninstall implementation: the installed copy and the release-archive
# Uninstall.sh are the same file. It never touches EFI, OpenCore, kernel
# extensions, other audio components or system security settings.
set -eu
label='com.asaadkhan.alderlakeaudio.service'
root='/Library/Application Support/AlderLakeAudio'
marker="$root/INSTALLATION"
agent="/Library/LaunchAgents/$label.plist"
receipt='com.asaadkhan.alderlakeaudio'
incomplete=0

TRAPZERR() {
    print -u2 "Removal stopped because a command failed (script line $LINENO). Resolve the error and run this utility again."
    exit 1
}

if [[ ${EUID} -ne 0 ]]; then
    print -u2 'Run this utility with sudo.'
    exit 1
fi

for path in "$root" "$agent"; do
    [[ ! -L "$path" ]] || { print -u2 "Refusing to remove a symbolic-link installation path: $path"; exit 1; }
done
if [[ -e "$agent" && ! -f "$agent" ]]; then
    print -u2 "Refusing to remove unexpected LaunchAgent path: $agent"
    exit 1
fi
if [[ -e "$root" && ! -d "$root" ]]; then
    print -u2 "Refusing to remove unexpected installation path: $root"
    exit 1
fi

if [[ -e "$root" || -e "$agent" ]]; then
    if [[ ! -f "$marker" || -L "$marker" ]] || ! /usr/bin/grep -Fqx 'mode=service-only' "$marker"; then
        print -u2 'Not a service-only installation. Use the uninstaller from the installed release.'
        exit 1
    fi
fi

# Stop AudioService in every user GUI session, then any remaining instance of
# the installed executable.
for uid in ${(u)$(/bin/ps -axo uid= | /usr/bin/awk '$1 >= 500 { print $1 }')}; do
    /bin/launchctl bootout "gui/$uid/$label" 2>/dev/null || true
done
service_pattern="^$root/audioservice"
/usr/bin/pkill -f "$service_pattern" 2>/dev/null || true
for attempt in 1 2 3 4 5 6 7 8 9 10; do
    /usr/bin/pgrep -f "$service_pattern" >/dev/null 2>&1 || break
    /bin/sleep 0.3
done
if /usr/bin/pgrep -f "$service_pattern" >/dev/null 2>&1; then
    print -u2 'AudioService is still running; it stops when macOS restarts.'
    incomplete=1
fi

/bin/rm -f "$agent"
for path in "$root/audioservice" "$root/LICENSE" "$root/NOTICE" "$root/uninstall.sh" "$marker"; do
    if [[ -e "$path" && ! -f "$path" ]]; then
        print -u2 "Refusing to remove unexpected payload path: $path"
        exit 1
    fi
    /bin/rm -f "$path"
done
# Earlier 0.2.0 builds also installed a LICENSES folder.
if [[ -e "$root/LICENSES" ]]; then
    [[ -d "$root/LICENSES" && ! -L "$root/LICENSES" ]] || { print -u2 'Refusing to remove unexpected LICENSES path.'; exit 1; }
    /bin/rm -rf "$root/LICENSES"
fi
if [[ -d "$root" ]] && ! /bin/rmdir "$root" 2>/dev/null; then
    print -u2 "Files that AlderLakeAudio did not install remain in: $root"
    incomplete=1
fi

if /usr/sbin/pkgutil --pkg-info "$receipt" >/dev/null 2>&1; then
    /usr/sbin/pkgutil --forget "$receipt" >/dev/null || { print -u2 'Could not forget the AlderLakeAudio package receipt.'; exit 1; }
fi

if (( incomplete )); then
    print -u2 'AlderLakeAudio was only partly removed. See the messages above.'
    exit 1
fi
print 'AlderLakeAudio userspace components were removed. Restart macOS to complete removal.'
print 'OpenCore and all audio drivers were not modified.'

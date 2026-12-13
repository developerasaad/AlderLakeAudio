#!/bin/zsh
# Copyright (c) 2026 Asaad Khan. All rights reserved.
set -euo pipefail

label='com.asaadkhan.alderlakeaudio.service'
plist="/Library/LaunchAgents/$label.plist"
binary='/Library/Application Support/AlderLakeAudio/audioservice'

print 'Background Task Management records:'
sudo /usr/bin/sfltool dumpbtm | /usr/bin/grep -Ei -C3 'alderlakeaudio|asaadkhan|msi\.jackagent|msi\.routingcoordinator' || true
print '\nLaunchAgent:'
/bin/ls -l "$plist" 2>&1 || true
print '\nAudioService signature:'
/usr/bin/codesign -dvvv "$binary" 2>&1 || true
print '\nActive console-user job:'
user=$(/usr/bin/stat -f '%Su' /dev/console 2>/dev/null || true)
if [[ -n "$user" && "$user" != root && "$user" != loginwindow ]]; then
    /bin/launchctl print "gui/$(/usr/bin/id -u "$user")/$label" 2>&1 || true
fi
print '\nRecent AudioService logs:'
/usr/bin/log show --last 1h --predicate 'subsystem == "com.asaadkhan.alderlakeaudio.service"' --style compact 2>/dev/null || true

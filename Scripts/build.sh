#!/bin/zsh
# Copyright (c) 2026 Asaad Khan. All rights reserved.
#
# Tests and builds AudioService, then packages, verifies and checksums the installer in release/.
set -euo pipefail
umask 022

root=${0:A:h:h}
version=$(<"$root/VERSION")
[[ "$version" =~ '^[0-9]+\.[0-9]+\.[0-9]+$' ]] || {
    print -u2 'VERSION must use numeric major.minor.patch format.'
    exit 1
}
release="$root/release"
stage="$release/stage"
name="AlderLakeAudio-$version-Sequoia-x86_64.pkg"
binary="$root/.build/x86_64-apple-macosx/release/audioservice"
payload="$stage/root/Library/Application Support/AlderLakeAudio"
plist='com.asaadkhan.alderlakeaudio.service.plist'

for tool in swift codesign pkgbuild productbuild pkgutil plutil shasum; do
    command -v "$tool" >/dev/null 2>&1 || { print -u2 "Required tool not found: $tool"; exit 1; }
done

/usr/bin/grep -Fqx "let audioServiceVersion = \"$version\"" "$root/AudioService/ProjectVersion.swift" || {
    print -u2 "AudioService/ProjectVersion.swift does not match VERSION ($version)."
    exit 1
}

rm -rf "$stage" "$release/$name" "$release/$name.sha256"
/bin/mkdir -p "$payload" "$stage/root/Library/LaunchAgents"

swift test --package-path "$root"
swift build -c release --arch x86_64 --package-path "$root"
codesign --force --sign - --identifier com.asaadkhan.alderlakeaudio.service "$binary"

cp "$binary" "$payload/audioservice"
cp "$root/Packaging/uninstall.sh" "$payload/uninstall.sh"
cp "$root/LICENSE" "$root/NOTICE" "$payload/"
printf 'identifier=com.asaadkhan.alderlakeaudio\nversion=%s\nmode=service-only\n' "$version" > "$payload/INSTALLATION"
cp "$root/Packaging/$plist" "$stage/root/Library/LaunchAgents/"
chmod 755 "$payload/audioservice" "$payload/uninstall.sh"
chmod 644 "$payload/LICENSE" "$payload/NOTICE" "$payload/INSTALLATION" "$stage/root/Library/LaunchAgents/$plist"
plutil -lint "$root/Packaging/$plist"
sed "s/@VERSION@/$version/g" "$root/Packaging/Distribution.xml.in" > "$stage/Distribution.xml"

pkgbuild --root "$stage/root" --scripts "$root/Packaging/scripts/install" \
    --identifier com.asaadkhan.alderlakeaudio --version "$version" \
    --install-location / --ownership recommended "$stage/AlderLakeAudio-component.pkg"
productbuild --distribution "$stage/Distribution.xml" --resources "$root/Packaging/Resources" \
    --package-path "$stage" "$release/$name"

"$root/Scripts/verify-pkg.sh" "$release/$name"
(cd "$release" && shasum -a 256 "$name" > "$name.sha256" && cat "$name.sha256")

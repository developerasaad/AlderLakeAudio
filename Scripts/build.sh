#!/bin/zsh
# Copyright (c) 2026 Asaad Khan. All rights reserved.
set -euo pipefail
umask 022

root=${0:A:h:h}
version=$(<"$root/VERSION")
[[ "$version" =~ '^[0-9]+\.[0-9]+\.[0-9]+$' ]] || {
    print -u2 'VERSION must use numeric major.minor.patch format.'
    exit 1
}

release_root="$root/release"
out="$release_root/AlderLakeAudio-$version-Sequoia-x86_64"
stage="$release_root/stage"
packages="$release_root/packages"
service_source="$root/AudioService/Sources/audioservice/ProjectVersion.swift"
service_binary="$root/AudioService/.build/x86_64-apple-macosx/release/audioservice"
component_pkg="$packages/AlderLakeAudio-component.pkg"
product_pkg="$out/AlderLakeAudio.pkg"
require_tool() {
    command -v "$1" >/dev/null 2>&1 || { print -u2 "Required tool not found: $1"; exit 1; }
}
for tool in git swift codesign pkgbuild productbuild pkgutil ditto shasum plutil python3 xcodebuild; do require_tool "$tool"; done

expected_version_source="let audioServiceVersion = \"$version\""
/usr/bin/grep -Fqx "$expected_version_source" "$service_source" || {
    print -u2 "AudioService ProjectVersion.swift does not match VERSION ($version)."
    exit 1
}

rm -rf "$out" "$stage" "$packages"
/bin/mkdir -p "$out" "$packages" \
    "$stage/root/Library/Application Support/AlderLakeAudio" \
    "$stage/root/Library/LaunchAgents"

swift test --package-path "$root/AudioService"
swift build -c release --arch x86_64 --package-path "$root/AudioService"

codesign --force --sign - --identifier com.asaadkhan.alderlakeaudio.service "$service_binary"
codesign --verify --strict --verbose=2 "$service_binary"
file "$service_binary" | grep -q 'x86_64'

cp "$service_binary" "$stage/root/Library/Application Support/AlderLakeAudio/audioservice"
cp "$root/AudioService/com.asaadkhan.alderlakeaudio.service.plist" "$stage/root/Library/LaunchAgents/"
cp "$root/Packaging/uninstall.sh" "$stage/root/Library/Application Support/AlderLakeAudio/uninstall.sh"
cp -R "$root/LICENSES" "$stage/root/Library/Application Support/AlderLakeAudio/LICENSES"
cp "$root/NOTICE" "$stage/root/Library/Application Support/AlderLakeAudio/NOTICE"
cp "$root/LICENSE" "$stage/root/Library/Application Support/AlderLakeAudio/LICENSE"
printf 'identifier=com.asaadkhan.alderlakeaudio\nversion=%s\nmode=service-only\n' "$version" > "$stage/root/Library/Application Support/AlderLakeAudio/INSTALLATION"
chmod 755 "$stage/root/Library/Application Support/AlderLakeAudio/audioservice" \
    "$stage/root/Library/Application Support/AlderLakeAudio/uninstall.sh"
chmod 644 "$stage/root/Library/Application Support/AlderLakeAudio/LICENSE" \
    "$stage/root/Library/Application Support/AlderLakeAudio/NOTICE" \
    "$stage/root/Library/Application Support/AlderLakeAudio/INSTALLATION" \
    "$stage/root/Library/LaunchAgents/com.asaadkhan.alderlakeaudio.service.plist"

sed "s/@VERSION@/$version/g" "$root/Packaging/Distribution.xml.in" > "$stage/Distribution.xml"
/usr/bin/python3 - "$stage/Distribution.xml" <<'PY'
import sys
import xml.etree.ElementTree as ET
ET.parse(sys.argv[1])
PY
plutil -lint \
    "$root/AudioService/com.asaadkhan.alderlakeaudio.service.plist"

pkgbuild --root "$stage/root" --scripts "$root/Packaging/scripts/install" \
    --identifier com.asaadkhan.alderlakeaudio --version "$version" \
    --install-location / --ownership recommended "$component_pkg"
productbuild --distribution "$stage/Distribution.xml" --resources "$root/Packaging/Resources" \
    --package-path "$packages" "$product_pkg"

pkgutil --payload-files "$product_pkg" > "$stage/payload-files.txt"
for required in \
    './Library/Application Support/AlderLakeAudio/audioservice' \
    './Library/Application Support/AlderLakeAudio/uninstall.sh' \
    './Library/Application Support/AlderLakeAudio/INSTALLATION' \
    './Library/LaunchAgents/com.asaadkhan.alderlakeaudio.service.plist'; do
    grep -Fqx "$required" "$stage/payload-files.txt" || { print -u2 "Package payload is missing $required"; exit 1; }
done
if grep -Eq 'Audio/Plug-Ins/HAL|\.kext(/|$)|Uninstall-AlderLakeAudio.pkg' "$stage/payload-files.txt"; then
    print -u2 'Unexpected driver or uninstaller package in service-only payload.'
    exit 1
fi

cp "$root/Packaging/uninstall.sh" "$out/Uninstall.sh"
chmod 755 "$out/Uninstall.sh"
cp "$root/Docs/Installation.md" "$out/Installation.md"
cp "$root/NOTICE" "$out/NOTICE"
cp "$root/LICENSE" "$out/LICENSE"
cp -R "$root/LICENSES" "$out/LICENSES"
/usr/bin/python3 - "$root" "$out/RELEASE-MANIFEST.json" "$version" <<'PY'
import hashlib
import json
import pathlib
import subprocess
import sys
root, manifest_path, version = map(pathlib.Path, sys.argv[1:4])
destination = manifest_path.parent
def command(*args):
    return subprocess.check_output(args, text=True).strip()
def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()
manifest = {
    "version": str(version),
    "sourceCommit": command("git", "-C", str(root), "rev-parse", "HEAD"),
    "xcode": command("xcodebuild", "-version").splitlines(),
    "runtimeDependencies": {"Lilu": "1.7.3", "AppleALC": "1.9.8 (layout 88)", "IntelSSTDMIC": "1.0.8 (layout 7)"},
    "artifacts": {},
}
for name in ("AlderLakeAudio.pkg", "Uninstall.sh"):
    artifact = destination / name
    manifest["artifacts"][name] = {"sha256": sha256(artifact)}
pathlib.Path(destination / "RELEASE-MANIFEST.json").write_text(json.dumps(manifest, indent=2) + "\n")
PY

(cd "$release_root" && ditto -c -k --keepParent "AlderLakeAudio-$version-Sequoia-x86_64" "AlderLakeAudio-$version-Sequoia-x86_64.zip")
(cd "$release_root" && shasum -a 256 "AlderLakeAudio-$version-Sequoia-x86_64.zip" > "AlderLakeAudio-$version-Sequoia-x86_64.zip.sha256")
"$root/Scripts/verify-release.sh" "$release_root/AlderLakeAudio-$version-Sequoia-x86_64.zip"

print "$out"

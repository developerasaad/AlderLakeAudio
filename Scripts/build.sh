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
deps=${ALDERLAKE_AUDIO_DEPS:-$root/.dependencies}
service_source="$root/AudioService/Sources/audioservice/ProjectVersion.swift"
service_binary="$root/AudioService/.build/x86_64-apple-macosx/release/audioservice"
component_pkg="$packages/AlderLakeAudio-component.pkg"
product_pkg="$out/AlderLakeAudio.pkg"
lilu_kext=""
lilu_project_backup=''
applealc_dependency_settings=()
require_tool() {
    command -v "$1" >/dev/null 2>&1 || { print -u2 "Required tool not found: $1"; exit 1; }
}

restore_lilu_project() {
    if [[ -n "$lilu_project_backup" && -f "$lilu_project_backup" ]]; then
        /bin/mv "$lilu_project_backup" "$deps/Lilu/Lilu.xcodeproj/project.pbxproj"
        lilu_project_backup=''
    fi
}
trap restore_lilu_project EXIT
for tool in git xcodebuild make swift codesign pkgbuild productbuild ditto shasum plutil python3; do require_tool "$tool"; done

expected_version_source="let audioServiceVersion = \"$version\""
/usr/bin/grep -Fqx "$expected_version_source" "$service_source" || {
    print -u2 "AudioService ProjectVersion.swift does not match VERSION ($version)."
    exit 1
}

"$root/Scripts/fetch-dependencies.sh"
[[ -d "$deps/Lilu/.git" && -d "$deps/MacKernelSDK/Headers" ]] || {
    print -u2 'Pinned dependencies are incomplete after fetch.'
    exit 1
}

/bin/mkdir -p "$deps"
deps=$(cd "$deps" && pwd -P)
lilu_kext="$deps/Lilu/build/Debug/Lilu.kext"
relative_path() {
    /usr/bin/python3 -c 'import os, sys; print(os.path.relpath(sys.argv[1], sys.argv[2]))' "$1" "$2"
}
apple_deps_relative=$(relative_path "$deps" "$root/AppleALC")
tgldmic_sdk_relative=$(relative_path "$deps/MacKernelSDK" "$root/TGLDmic/kext")
for relative in "$apple_deps_relative" "$tgldmic_sdk_relative"; do
    [[ "$relative" != *' '* ]] || {
        print -u2 'Dependency paths must be representable as space-free relative compiler paths.'
        exit 1
    }
done
applealc_dependency_settings=(
    ALDERLAKE_DEPS_ROOT="$apple_deps_relative"
    MAC_KERNEL_SDK_ROOT="$apple_deps_relative/MacKernelSDK"
    LILU_KEXT_ROOT="$apple_deps_relative/Lilu/build/Debug/Lilu.kext"
)
[[ ! -e "$root/AppleALC/MacKernelSDK" && ! -e "$root/AppleALC/Lilu.kext" && ! -e "$deps/Lilu/MacKernelSDK" ]] || {
    print -u2 'Component-local dependency paths must be removed before the build.'
    exit 1
}
rm -rf "$out" "$stage" "$packages"
/bin/mkdir -p "$out/Kexts" "$packages" \
    "$stage/root/Library/Audio/Plug-Ins/HAL" \
    "$stage/root/Library/Application Support/AlderLakeAudio" \
    "$stage/root/Library/LaunchAgents"

lilu_project="$deps/Lilu/Lilu.xcodeproj/project.pbxproj"
lilu_project_backup=$(mktemp "${TMPDIR:-/tmp}/alderlake-lilu-project.XXXXXX")
/bin/cp "$lilu_project" "$lilu_project_backup"
/usr/bin/python3 - "$lilu_project" <<'PY'
from pathlib import Path
import sys
path = Path(sys.argv[1])
text = path.read_text()
needle = "$(PROJECT_DIR)/MacKernelSDK"
if needle not in text:
    raise SystemExit("Lilu project does not contain the expected SDK path")
path.write_text(text.replace(needle, "../MacKernelSDK"))
PY
(cd "$deps/Lilu" && xcodebuild -configuration Debug -arch x86_64 -jobs 1)
restore_lilu_project
/usr/bin/git -C "$deps/Lilu" diff --quiet -- Lilu.xcodeproj/project.pbxproj
[[ -f "$lilu_kext/Contents/Resources/Headers/kern_api.hpp" && -f "$lilu_kext/Contents/Resources/Library/plugin_start.cpp" ]] || {
    print -u2 'Lilu development resources were not produced in the dependency directory.'
    exit 1
}

(cd "$root/AppleALC" && bash Tools/zlib_pack.command && xcodebuild -configuration Release -arch x86_64 -jobs 1 "${applealc_dependency_settings[@]}")
make -C "$root/TGLDmic/kext" clean
make -C "$root/TGLDmic/kext" SDK="$tgldmic_sdk_relative"
make -C "$root/TGLDmic/hal" clean
make -C "$root/TGLDmic/hal"
python3 -m unittest discover -s "$root/TGLDmic/tests" -v
"$root/TGLDmic/tests/run-host-tests.sh"
swift test --package-path "$root/AudioService"
swift build -c release --arch x86_64 --package-path "$root/AudioService"

codesign --force --sign - --identifier com.asaadkhan.alderlakeaudio.service "$service_binary"
codesign --verify --strict --verbose=2 "$service_binary"
codesign --verify --strict --verbose=2 "$root/TGLDmic/hal/build/TGLDmic.driver"
file "$service_binary" | grep -q 'x86_64'

cp -R "$root/AppleALC/build/Release/AppleALC.kext" "$out/Kexts/AppleALC.kext"
cp -R "$root/TGLDmic/kext/build/TGLDmic.kext" "$out/Kexts/TGLDmic.kext"
cp -R "$root/TGLDmic/hal/build/TGLDmic.driver" "$stage/root/Library/Audio/Plug-Ins/HAL/TGLDmic.driver"
cp "$service_binary" "$stage/root/Library/Application Support/AlderLakeAudio/audioservice"
cp "$root/AudioService/com.asaadkhan.alderlakeaudio.service.plist" "$stage/root/Library/LaunchAgents/"
cp "$root/Packaging/uninstall.sh" "$stage/root/Library/Application Support/AlderLakeAudio/uninstall.sh"
cp -R "$root/LICENSES" "$stage/root/Library/Application Support/AlderLakeAudio/LICENSES"
cp "$root/NOTICE" "$stage/root/Library/Application Support/AlderLakeAudio/NOTICE"
cp "$root/LICENSE" "$stage/root/Library/Application Support/AlderLakeAudio/LICENSE"
printf 'identifier=com.asaadkhan.alderlakeaudio\nversion=%s\n' "$version" > "$stage/root/Library/Application Support/AlderLakeAudio/INSTALLATION"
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
plutil -lint "$root/Packaging/Component.plist" \
    "$root/AudioService/com.asaadkhan.alderlakeaudio.service.plist"

pkgbuild --root "$stage/root" --scripts "$root/Packaging/scripts/install" \
    --component-plist "$root/Packaging/Component.plist" \
    --identifier com.asaadkhan.alderlakeaudio --version "$version" \
    --install-location / --ownership recommended "$component_pkg"
productbuild --distribution "$stage/Distribution.xml" --resources "$root/Packaging/Resources" \
    --package-path "$packages" "$product_pkg"

pkgutil --payload-files "$product_pkg" > "$stage/payload-files.txt"
for required in \
    './Library/Audio/Plug-Ins/HAL/TGLDmic.driver/Contents/Info.plist' \
    './Library/Application Support/AlderLakeAudio/audioservice' \
    './Library/Application Support/AlderLakeAudio/uninstall.sh' \
    './Library/Application Support/AlderLakeAudio/INSTALLATION' \
    './Library/LaunchAgents/com.asaadkhan.alderlakeaudio.service.plist'; do
    grep -Fqx "$required" "$stage/payload-files.txt" || { print -u2 "Package payload is missing $required"; exit 1; }
done
! grep -Fq 'Uninstall-AlderLakeAudio.pkg' "$stage/payload-files.txt"

cp "$root/Packaging/uninstall.sh" "$out/Uninstall.sh"
chmod 755 "$out/Uninstall.sh"
cp "$root/Docs/Installation.md" "$out/Installation.md"
cp "$root/NOTICE" "$out/NOTICE"
cp "$root/LICENSE" "$out/LICENSE"
cp -R "$root/LICENSES" "$out/LICENSES"
/usr/bin/python3 - "$root" "$out/RELEASE-MANIFEST.json" "$version" "$deps" <<'PY'
import hashlib
import json
import pathlib
import subprocess
import sys
root, manifest_path, version, deps = map(pathlib.Path, sys.argv[1:5])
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
    "dependencies": {
        "Lilu": command("git", "-C", str(deps / "Lilu"), "rev-parse", "HEAD"),
        "MacKernelSDK": command("git", "-C", str(deps / "MacKernelSDK"), "rev-parse", "HEAD"),
    },
    "artifacts": {},
}
for name in ("AlderLakeAudio.pkg", "Uninstall.sh", "Kexts/AppleALC.kext/Contents/MacOS/AppleALC", "Kexts/TGLDmic.kext/Contents/MacOS/TGLDmic"):
    artifact = destination / name
    manifest["artifacts"][name] = {"sha256": sha256(artifact)}
pathlib.Path(destination / "RELEASE-MANIFEST.json").write_text(json.dumps(manifest, indent=2) + "\n")
PY

(cd "$release_root" && ditto -c -k --keepParent "AlderLakeAudio-$version-Sequoia-x86_64" "AlderLakeAudio-$version-Sequoia-x86_64.zip")
(cd "$release_root" && shasum -a 256 "AlderLakeAudio-$version-Sequoia-x86_64.zip" > "AlderLakeAudio-$version-Sequoia-x86_64.zip.sha256")
"$root/Scripts/verify-release.sh" "$release_root/AlderLakeAudio-$version-Sequoia-x86_64.zip"

print "$out"

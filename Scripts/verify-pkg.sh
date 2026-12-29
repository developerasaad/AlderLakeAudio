#!/bin/zsh
# Copyright (c) 2026 Asaad Khan. All rights reserved.
#
# Checks a built installer package: identity, version, installer resources, payload and executable.
# Usage: Scripts/verify-pkg.sh release/AlderLakeAudio-<version>-Sequoia-x86_64.pkg
set -euo pipefail

root=${0:A:h:h}
pkg=${1:?usage: verify-pkg.sh <package.pkg>}
pkg=${pkg:A}
version=$(<"$root/VERSION")
identifier='com.asaadkhan.alderlakeaudio'
fail() { print -u2 "Package verification failed: $1"; exit 1; }
[[ "${pkg:t}" == "AlderLakeAudio-$version-Sequoia-x86_64.pkg" ]] || fail "unexpected package name for version $version: ${pkg:t}"

work=$(/usr/bin/mktemp -d "${TMPDIR:-/tmp}/alderlake-verify.XXXXXX")
trap '/bin/rm -rf "$work"' EXIT
/usr/sbin/pkgutil --expand-full "$pkg" "$work/pkg" || fail 'the package cannot be expanded'

# Installer settings and resources.
distribution="$work/pkg/Distribution"
[[ -f "$distribution" ]] || fail 'the package has no Distribution file'
for item in welcome license conclusion; do
    resource=${(C)item}.rtf
    /usr/bin/grep -Fq "<$item file=\"$resource\" mime-type=\"text/rtf\"/>" "$distribution" || fail "Distribution does not declare $resource as text/rtf"
    [[ -f "$work/pkg/Resources/$resource" ]] || fail "the package does not contain $resource"
    /usr/bin/python3 - "$work/pkg/Resources/$resource" <<'PY' || fail "$resource is not ASCII-encoded RTF"
import sys
data = open(sys.argv[1], "rb").read()
assert data.startswith(b"{\\rtf1\\ansi"), "not RTF"
assert all(b in (9, 10, 13) or 32 <= b < 127 for b in data), "non-ASCII byte"
PY
    /usr/bin/textutil -convert txt -stdout "$work/pkg/Resources/$resource" | /usr/bin/grep -q '[A-Za-z]' || fail "$resource cannot be rendered"
done
[[ -z "$(/bin/ls "$work/pkg/Resources" | /usr/bin/grep -Evx '(Welcome|License|Conclusion)\.rtf' || true)" ]] || fail 'unexpected installer resources'
/usr/bin/grep -Fq "<pkg-ref id=\"$identifier\" version=\"$version\"" "$distribution" || fail 'Distribution has the wrong identifier or version'
/usr/bin/grep -Fq 'onConclusion="RequireRestart"' "$distribution" || fail 'the package does not require a restart'
/usr/bin/grep -Fq 'hostArchitectures="x86_64"' "$distribution" || fail 'the package does not restrict the host architecture'
/usr/bin/grep -Fq '<os-version min="15.0" before="16.0"/>' "$distribution" || fail 'the package does not restrict the macOS version'

# Component identity and preinstall check.
components=("$work/pkg"/*.pkg(N/))
(( ${#components} == 1 )) || fail 'expected exactly one component package'
component=$components[1]
info() { /usr/bin/xmllint --xpath "string(/pkg-info/@$1)" "$component/PackageInfo"; }
[[ "$(info identifier)" == "$identifier" ]] || fail 'wrong package identifier'
[[ "$(info version)" == "$version" ]] || fail 'wrong package version'
[[ "$(info install-location)" == '/' ]] || fail 'wrong install location'
[[ "$(/bin/ls -A "$component/Scripts")" == 'preinstall' ]] || fail 'unexpected installer scripts'
[[ -x "$component/Scripts/preinstall" ]] || fail 'preinstall is not executable'
/usr/bin/cmp -s "$component/Scripts/preinstall" "$root/Packaging/scripts/install/preinstall" || fail 'preinstall differs from the repository'

# The complete payload with modes and ownership. Anything else, such as a kext,
# HAL plug-in or diagnostic tool, fails here.
expected_payload='. 40755 0 0
./Library 40755 0 0
./Library/Application Support 40755 0 0
./Library/Application Support/AlderLakeAudio 40755 0 0
./Library/Application Support/AlderLakeAudio/INSTALLATION 100644 0 0
./Library/Application Support/AlderLakeAudio/LICENSE 100644 0 0
./Library/Application Support/AlderLakeAudio/NOTICE 100644 0 0
./Library/Application Support/AlderLakeAudio/audioservice 100755 0 0
./Library/Application Support/AlderLakeAudio/uninstall.sh 100755 0 0
./Library/LaunchAgents 40755 0 0
./Library/LaunchAgents/com.asaadkhan.alderlakeaudio.service.plist 100644 0 0'
actual_payload=$(/usr/bin/lsbom -p fmug "$component/Bom" | /usr/bin/tr '\t' ' ' | LC_ALL=C /usr/bin/sort)
[[ "$actual_payload" == "$(print -r -- "$expected_payload" | LC_ALL=C /usr/bin/sort)" ]] || fail "unexpected payload:
$actual_payload"

installed="$component/Payload/Library/Application Support/AlderLakeAudio"
[[ "$(<"$installed/INSTALLATION")" == "identifier=$identifier
version=$version
mode=service-only" ]] || fail 'wrong installation record'
for file in LICENSE NOTICE; do
    /usr/bin/cmp -s "$installed/$file" "$root/$file" || fail "$file differs from the repository"
done
/usr/bin/cmp -s "$component/Payload/Library/LaunchAgents/$identifier.service.plist" \
    "$root/Packaging/$identifier.service.plist" || fail 'the LaunchAgent differs from the repository'

# Uninstaller.
uninstaller="$installed/uninstall.sh"
/usr/bin/cmp -s "$uninstaller" "$root/Packaging/uninstall.sh" || fail 'uninstall.sh differs from the repository'
/bin/zsh -n "$uninstaller" || fail 'uninstall.sh has a syntax error'
if [[ ${EUID} -ne 0 ]]; then
    if "$uninstaller" >/dev/null 2>&1; then fail 'uninstall.sh ran without administrator rights'; fi
fi

# Executable.
binary="$installed/audioservice"
[[ "$(/usr/bin/lipo -archs "$binary")" == 'x86_64' ]] || fail 'audioservice is not x86_64 only'
/usr/bin/codesign --verify --strict "$binary" || fail 'audioservice has an invalid signature'
signature=$(/usr/bin/codesign -dv "$binary" 2>&1)
[[ "$signature" == *"Identifier=$identifier.service"* && "$signature" == *'Signature=adhoc'* ]] || fail 'audioservice has an unexpected signature'
[[ "$("$binary" version)" == "$version" ]] || fail 'audioservice reports a different version'

print "Package verified: ${pkg:t}"

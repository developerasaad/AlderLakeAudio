#!/bin/zsh
# Copyright (c) 2026 Asaad Khan. All rights reserved.
#
# Verifies a built release archive: checksum, exact archive layout, the
# standalone uninstaller, the manifest and the contents of the native package.
# Usage: Scripts/verify-release.sh release/AlderLakeAudio-<version>-Sequoia-x86_64.zip
set -euo pipefail

archive=${1:?usage: verify-release.sh <release-archive.zip>}
archive=${archive:A}
name=${archive:t:r}
[[ "$name" =~ '^AlderLakeAudio-([0-9]+\.[0-9]+\.[0-9]+)-Sequoia-x86_64$' ]] || {
    print -u2 "Unexpected archive name: ${archive:t}"
    exit 1
}
version=$match[1]
fail() { print -u2 "Release verification failed: $1"; exit 1; }

(cd "${archive:h}" && /usr/bin/shasum -a 256 -c "${archive:t}.sha256" >/dev/null) || fail 'archive checksum does not match'

work=$(/usr/bin/mktemp -d "${TMPDIR:-/tmp}/alderlake-verify.XXXXXX")
trap '/bin/rm -rf "$work"' EXIT
/usr/bin/ditto -x -k "$archive" "$work/archive"
[[ "$(/bin/ls -A "$work/archive")" == "$name" ]] || fail 'the archive must contain exactly one top-level folder named after itself'
contents="$work/archive/$name"

expected_top='AlderLakeAudio.pkg
Installation.md
LICENSE
LICENSES
NOTICE
RELEASE-MANIFEST.json
Uninstall.sh'
[[ "$(/bin/ls -A "$contents")" == "$expected_top" ]] || fail "unexpected release contents: $(/bin/ls -A "$contents" | /usr/bin/tr '\n' ' ')"
[[ -d "$contents/LICENSES" ]] || fail 'LICENSES is missing'
find "$contents" -name '.DS_Store' -o -name '*.sha256' | /usr/bin/grep -q . && fail 'unexpected file in the archive'

# Standalone uninstaller.
uninstaller="$contents/Uninstall.sh"
[[ -x "$uninstaller" ]] || fail 'Uninstall.sh is not executable'
[[ "$(/usr/bin/head -n1 "$uninstaller")" == '#!/bin/zsh' ]] || fail 'Uninstall.sh has no zsh interpreter line'
/bin/zsh -n "$uninstaller" || fail 'Uninstall.sh has a syntax error'
if [[ ${EUID} -ne 0 ]]; then
    if "$uninstaller" >/dev/null 2>&1; then fail 'Uninstall.sh ran without administrator rights'; fi
fi

# Manifest.
/usr/bin/python3 - "$contents" "$version" <<'PY' || fail 'RELEASE-MANIFEST.json does not match the archive'
import hashlib, json, pathlib, re, sys
contents, version = pathlib.Path(sys.argv[1]), sys.argv[2]
manifest = json.loads((contents / "RELEASE-MANIFEST.json").read_text())
assert manifest["version"] == version
assert re.fullmatch(r"[0-9a-f]{40}", manifest["sourceCommit"])
assert manifest["runtimeDependencies"] == {"Lilu": "1.7.3", "AppleALC": "1.9.8 (layout 88)", "IntelSSTDMIC": "1.0.8 (layout 7)"}
expected = {"AlderLakeAudio.pkg", "Uninstall.sh"}
assert set(manifest["artifacts"]) == expected, sorted(manifest["artifacts"])
for relative, record in manifest["artifacts"].items():
    digest = hashlib.sha256((contents / relative).read_bytes()).hexdigest()
    assert digest == record["sha256"], relative
PY

# Native package.
pkg="$contents/AlderLakeAudio.pkg"
/usr/sbin/pkgutil --expand-full "$pkg" "$work/pkg" || fail 'the package cannot be expanded'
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
[[ -z "$(/bin/ls "$work/pkg/Resources" | /usr/bin/grep -Evx '(Welcome|License|Conclusion)\.rtf' || true)" ]] || fail 'the package contains unexpected installer resources'
/usr/bin/grep -Fq 'onConclusion="RequireRestart"' "$distribution" || fail 'the package does not require a restart'
/usr/bin/grep -Fq 'hostArchitectures="x86_64"' "$distribution" || fail 'the package does not restrict the host architecture'

component=$(/bin/ls -d "$work/pkg"/*.pkg | /usr/bin/head -n1)
[[ -f "$component/Scripts/preinstall" ]] || fail 'the package has no preinstall check'
payload_root="$component/Payload"
for required in \
    'Library/Application Support/AlderLakeAudio/audioservice' \
    'Library/Application Support/AlderLakeAudio/uninstall.sh' \
    'Library/Application Support/AlderLakeAudio/INSTALLATION' \
    'Library/Application Support/AlderLakeAudio/LICENSE' \
    'Library/Application Support/AlderLakeAudio/NOTICE' \
    'Library/LaunchAgents/com.asaadkhan.alderlakeaudio.service.plist'; do
    [[ -e "$payload_root/$required" ]] || fail "the package payload is missing $required"
done
[[ ! -e "$payload_root/Library/Audio" ]] || fail 'unexpected audio plug-in payload'
[[ -z "$(/usr/bin/find "$payload_root" -name '*.kext' -print)" ]] || fail 'unexpected kext payload'
/usr/bin/grep -Fqx 'mode=service-only' "$payload_root/Library/Application Support/AlderLakeAudio/INSTALLATION" || fail 'missing service-only installation marker'
[[ -x "$payload_root/Library/Application Support/AlderLakeAudio/uninstall.sh" ]] || fail 'the installed uninstall.sh is not executable'
/usr/bin/cmp -s "$payload_root/Library/Application Support/AlderLakeAudio/uninstall.sh" "$uninstaller" || fail 'the installed uninstall.sh differs from Uninstall.sh'
[[ -z "$(/usr/bin/find "$payload_root" -iname '*uninstall*.pkg')" ]] || fail 'a separate uninstall package is present'

print "Release verified: ${archive:t}"

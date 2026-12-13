#!/bin/zsh
# Copyright (c) 2026 Asaad Khan. All rights reserved.
set -euo pipefail

root=${0:A:h:h}
deps=${ALDERLAKE_AUDIO_DEPS:-$root/.dependencies}
lock="$root/Dependencies.lock"
[[ -f "$lock" ]] || { print -u2 "Missing dependency lock file: $lock"; exit 1; }
mkdir -p "$deps"

read_lock() {
    /usr/bin/python3 - "$lock" "$1" <<'PY'
import json
import sys
with open(sys.argv[1], encoding="utf-8") as handle:
    entry = json.load(handle)[sys.argv[2]]
print(entry["url"])
print(entry["commit"])
PY
}

fetch() {
    local name
    local lock_name
    local destination
    local values
    local expected_url
    local expected_commit
    local actual_url
    name=$1
    lock_name=$2
    destination="$deps/$name"
    values=("${(@f)$(read_lock "$lock_name")}")
    expected_url=${values[1]}
    expected_commit=${values[2]}

    if [[ ! -d "$destination/.git" ]]; then
        /usr/bin/git clone --filter=blob:none "$expected_url" "$destination"
    fi
    actual_url=$(/usr/bin/git -C "$destination" remote get-url origin)
    [[ "$actual_url" == "$expected_url" ]] || {
        print -u2 "Dependency remote mismatch for $name: expected $expected_url, found $actual_url"
        exit 1
    }
    /usr/bin/git -C "$destination" fetch --depth=1 origin "$expected_commit"
    /usr/bin/git -C "$destination" checkout --detach "$expected_commit"
    [[ "$(/usr/bin/git -C "$destination" rev-parse HEAD)" == "$expected_commit" ]] || {
        print -u2 "Dependency revision verification failed for $name"
        exit 1
    }
}

fetch Lilu lilu
fetch MacKernelSDK macKernelSDK

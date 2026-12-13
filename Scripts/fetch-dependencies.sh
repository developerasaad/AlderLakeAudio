#!/bin/zsh
# Copyright (c) 2026 Asaad Khan. All rights reserved.
set -euo pipefail
root=${0:A:h:h}
deps=${ALDERLAKE_AUDIO_DEPS:-$root/.dependencies}
mkdir -p "$deps"
fetch() {
  local name=$1 url=$2 commit=$3 destination="$deps/$name"
  if [[ ! -d "$destination/.git" ]]; then git clone --filter=blob:none "$url" "$destination"; fi
  git -C "$destination" fetch --depth=1 origin "$commit"
  git -C "$destination" checkout --detach "$commit"
}
fetch Lilu https://github.com/acidanthera/Lilu.git 05001c3997eb2d7f342ebf006068702732710e37
fetch MacKernelSDK https://github.com/acidanthera/MacKernelSDK.git 3f750085caa17ec3a7880f11c11bf4f48cd6a164

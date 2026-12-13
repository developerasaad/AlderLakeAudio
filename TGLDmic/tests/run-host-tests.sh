#!/bin/zsh
# Copyright (c) 2026 Asaad Khan.
# All rights reserved.
#
# Compiles and runs every TGLDmic C++ host test (tests/*.cpp) with the flags
# documented in each test, from the TGLDmic directory. Any compile failure,
# non-zero exit or missing test stops the run with a non-zero status.
set -euo pipefail
tgldmic=${0:A:h:h}
out=$(/usr/bin/mktemp -d "${TMPDIR:-/tmp}/tgldmic-host-tests.XXXXXX")
trap '/bin/rm -rf "$out"' EXIT
cd "$tgldmic"
tests=(tests/*.cpp)
(( ${#tests} > 0 )) || { print -u2 'No C++ host tests found.'; exit 1; }
passed=0
for source in $tests; do
    name=${source:t:r}
    if ! c++ -std=c++17 -Wall -Wextra -Werror -Wno-unused-parameter -Ikext/TGLDmic \
            "$source" -framework CoreAudio -framework CoreFoundation -framework IOKit \
            -o "$out/$name" 2>"$out/$name.log"; then
        print -u2 "host test $name: compile failed"
        /bin/cat "$out/$name.log" >&2
        exit 1
    fi
    if ! "$out/$name" >"$out/$name.out" 2>&1; then
        print -u2 "host test $name: failed"
        /bin/cat "$out/$name.out" >&2
        exit 1
    fi
    print "host test $name: passed"
    passed=$((passed + 1))
done
print "TGLDmic C++ host tests: $passed of ${#tests} passed"

#!/usr/bin/env bash
set -euo pipefail
endurance_test_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
endurance_test_directory="$(mktemp -d "${TMPDIR:-/tmp}/endurance-command-lifetime.XXXXXX")"
trap 'rm -rf -- "$endurance_test_directory"' EXIT
cd -- "$endurance_test_root"
endurance_common=(-std=c++17 -Wall -Wextra -Wpedantic -pthread
    -IANTAGONIZ/Header -IANTAGONIZ/Header/Physics -IThirdParty/glm
    Tests/CommandQueueLifetime.cpp ANTAGONIZ/Source/Physics/CommandQueue.cpp)
for endurance_math_flags in -fno-fast-math -ffast-math; do
    "${CXX:-g++}" "${endurance_common[@]}" -O2 "$endurance_math_flags" -o "$endurance_test_directory/check"
    "$endurance_test_directory/check"
done
"${CXX:-g++}" "${endurance_common[@]}" -O1 -g -fno-omit-frame-pointer \
    -fsanitize=address,undefined -fsanitize-address-use-after-scope -fno-sanitize-recover=all \
    -o "$endurance_test_directory/sanitized"
ASAN_OPTIONS=detect_stack_use_after_return=1:detect_leaks=0 \
    UBSAN_OPTIONS=halt_on_error=1 "$endurance_test_directory/sanitized"

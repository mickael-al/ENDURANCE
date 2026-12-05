#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
binary=$(mktemp "${TMPDIR:-/tmp}/endurance-character-recovery.XXXXXXXX")
trap 'rm -f -- "$binary"' EXIT
for math in -fno-fast-math -ffast-math; do
    "${CXX:-c++}" -std=c++17 -O2 "$math" -Wall -Wextra -Wpedantic \
        -I "$root/ANTAGONIZ/Header/ProjectUser" -I "$root/ThirdParty/glm" \
        "$root/Tests/Character/character_recovery.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/EnduranceCharacterRecovery.cpp" \
        -o "$binary"
    "$binary"
done

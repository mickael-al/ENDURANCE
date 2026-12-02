#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
binary=$(mktemp "${TMPDIR:-/tmp}/endurance-colossus-effects.XXXXXXXX")
trap 'rm -f -- "$binary"' EXIT
for math in -fno-fast-math -ffast-math; do
    "${CXX:-c++}" -std=c++17 -O2 "$math" -Wall -Wextra -Wpedantic \
        -I "$root/ANTAGONIZ/Header/ProjectUser" -I "$root/ThirdParty/glm" \
        "$root/Tests/Colossus/check_effects.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/EnduranceCameraEffects.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ColossusFootEffects.cpp" \
        -o "$binary"
    "$binary"
done

#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
binary=$(mktemp "${TMPDIR:-/tmp}/endurance-colossus-audio.XXXXXXXX")
trap 'rm -f -- "$binary"' EXIT
for math in -fno-fast-math -ffast-math; do
    "${CXX:-c++}" -std=c++17 -O2 "$math" -pthread -Wall -Wextra -Wpedantic \
        -I "$root/Tests/Colossus/audio_fixture" \
        -I "$root/ANTAGONIZ/Header/ProjectUser" -I "$root/ThirdParty/glm" \
        "$root/Tests/Colossus/check_audio.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ColossusAudio.cpp" \
        -o "$binary"
    "$binary"
done

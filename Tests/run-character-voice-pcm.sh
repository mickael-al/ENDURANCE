#!/usr/bin/env bash
set -euo pipefail
endurance_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
endurance_binary="$(mktemp "${TMPDIR:-/tmp}/endurance-voice-pcm.XXXXXX")"
trap 'rm -f -- "$endurance_binary"' EXIT
cd -- "$endurance_root"
"${CXX:-g++}" -std=c++17 -O2 -ffast-math -Wall -Wextra -Wpedantic \
    -IANTAGONIZ/Header/Sound ANTAGONIZ/Source/Sound/SoundPcm.cpp \
    Tests/CharacterVoicePcm.cpp -o "$endurance_binary"
"$endurance_binary"

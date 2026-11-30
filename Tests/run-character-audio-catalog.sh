#!/usr/bin/env bash
set -euo pipefail
endurance_audio_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
endurance_audio_dir="$(mktemp -d "${TMPDIR:-/tmp}/endurance-audio-catalog.XXXXXX")"
trap 'rm -rf -- "$endurance_audio_dir"' EXIT
cd -- "$endurance_audio_root"
"${CXX:-g++}" -std=c++17 -O2 -Wall -Wextra -Wpedantic \
    -IANTAGONIZ/Header -IANTAGONIZ/Header/ProjectUser \
    ANTAGONIZ/Source/ProjectUser/EnduranceCharacterAudioCatalog.cpp \
    Tests/CharacterAudioCatalog.cpp -o "$endurance_audio_dir/catalog"
"$endurance_audio_dir/catalog" "$endurance_audio_dir/fixtures" "ENDURANCE/Ressources/Sound/Effect"

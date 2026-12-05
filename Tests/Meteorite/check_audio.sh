#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
binary=$(mktemp "${TMPDIR:-/tmp}/endurance-meteor-audio.XXXXXXXX")
trap 'rm -f -- "$binary"' EXIT
for math in -fno-fast-math -ffast-math; do
    "${CXX:-c++}" -std=c++17 -O2 "$math" -pthread -Wall -Wextra -Wpedantic \
        -I "$root/Tests/Meteorite/audio_fixture" \
        -I "$root/ANTAGONIZ/Header/ProjectUser" -I "$root/ThirdParty/glm" \
        "$root/Tests/Meteorite/check_audio.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/MeteorShowerAudio.cpp" \
        -o "$binary"
    "$binary"
done
python3 - "$root" <<'PY'
import pathlib, sys, wave
root = pathlib.Path(sys.argv[1]) / "ENDURANCE/Ressources/Sound/Event"
names = [f"flame_trow_asteroid_{i}.wav" for i in (1, 2)]
names += [f"explosion_debris_short_{i}.wav" for i in range(3)]
names += ["huge_explosion_asteroid.wav", "gravat_asteroid.wav"]
for name in names:
    with wave.open(str(root / name)) as sound:
        assert sound.getcomptype() == "NONE" and sound.getsampwidth() == 2, name
        assert sound.getnchannels() == 1 and sound.getframerate() == 44100, name
        assert sound.getnframes() > sound.getframerate(), name
print("Seven uploaded meteor WAV assets: valid mono PCM16, 44.1 kHz, usable clip duration")
PY

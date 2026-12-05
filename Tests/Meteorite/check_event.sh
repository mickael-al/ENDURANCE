#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
binary=$(mktemp "${TMPDIR:-/tmp}/endurance-meteor-event.XXXXXXXX")
trap 'rm -f -- "$binary"' EXIT
for math in -fno-fast-math -ffast-math; do
    "${CXX:-c++}" -std=c++17 -O2 "$math" -pthread -Wall -Wextra \
        -I "$root/Tests/Meteorite/event_fixture" \
        -I "$root/ANTAGONIZ/Header/ProjectUser" -I "$root/ANTAGONIZ/Header/Miscellaneous" \
        -I "$root/ThirdParty" -I "$root/ThirdParty/glm" -I "$root/ThirdParty/imgui-cmake/Header" \
        "$root/Tests/Meteorite/check_event.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/MeteorShowerMotion.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/EnduranceCharacterHazards.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/MeteoriteBakedAsset.cpp" \
        "$root/ANTAGONIZ/Source/Miscellaneous/ProceduralTerrainResidentSurfacePolicy.cpp" \
        -o "$binary"
    "$binary" "$root"
done

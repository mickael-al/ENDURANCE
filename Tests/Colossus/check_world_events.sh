#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
temporary=$(mktemp -d "${TMPDIR:-/tmp}/endurance-world-events.XXXXXXXX")
trap 'rm -rf -- "$temporary"' EXIT
for math in -fno-fast-math -ffast-math; do
    "${CXX:-c++}" -std=c++17 -O2 "$math" -pthread \
        -I "$root/Tests/Colossus/world_events_fixture" \
        -I "$root/ANTAGONIZ/Header/ProjectUser" -I "$root/ANTAGONIZ/Header/Miscellaneous" \
        -I "$root/ANTAGONIZ/Header/User" -I "$root/ANTAGONIZ/Header/Interface" \
        -I "$root/ANTAGONIZ/Header/Struct" -I "$root/ANTAGONIZ/Header/Rendering/Shape" \
        -I "$root/ThirdParty" -I "$root/ThirdParty/glm" \
        "$root/Tests/Colossus/check_world_events.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/WorldEventScheduler.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ColossusAppearance.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ColossusBakedAsset.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ColossusEngineBridge.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralColossusExport.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralColossusRig.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralColossus.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/StoneColossusMotion.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/EnduranceCharacterHazards.cpp" \
        "$root/ANTAGONIZ/Source/Miscellaneous/ProceduralTerrainResidentSurfacePolicy.cpp" \
        -o "$temporary/check_world_events"
    "$temporary/check_world_events" "$temporary"
done

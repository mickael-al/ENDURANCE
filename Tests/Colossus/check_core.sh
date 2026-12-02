#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
temporary=$(mktemp -d "${TMPDIR:-/tmp}/endurance-colossus.XXXXXXXX")
trap 'rm -rf -- "$temporary"' EXIT
cxx=${CXX:-c++}
for mode in standard fast-math; do
    flags=(-std=c++17 -O2 -Wall -Wextra -pthread)
    if [[ "$mode" == fast-math ]]; then flags+=(-ffast-math); fi
    "$cxx" "${flags[@]}" \
        -I "$root/ANTAGONIZ/Header/ProjectUser" \
        -I "$root/ANTAGONIZ/Header/Miscellaneous" \
        -I "$root/ThirdParty" -I "$root/ThirdParty/glm" \
        "$root/Tests/Colossus/check_core.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralColossus.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralColossusRig.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralColossusExport.cpp" \
        -o "$temporary/check_core"
    printf 'Stone colossus geometry/rig/export (%s)\n' "$mode"
    "$temporary/check_core" "$temporary"
    "$cxx" "${flags[@]}" \
        -I "$root/ANTAGONIZ/Header/ProjectUser" \
        -I "$root/ANTAGONIZ/Header/Rendering/Shape" \
        -I "$root/ANTAGONIZ/Header/Struct" \
        -I "$root/ANTAGONIZ/Header/Interface" \
        -I "$root/ThirdParty/glm" \
        "$root/Tests/Colossus/check_engine_bridge.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ColossusEngineBridge.cpp" \
        -o "$temporary/check_engine_bridge"
    "$temporary/check_engine_bridge"
done

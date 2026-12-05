#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
temporary=$(mktemp -d "${TMPDIR:-/tmp}/endurance-meteorite-baked.XXXXXXXX")
trap 'rm -rf -- "$temporary"' EXIT
assets=()
for index in 1 2 3; do
    asset="$root/ENDURANCE/Ressources/Model/Meteorite/Baked/lunar_meteorite_${index}.glb"
    if [[ -f "$asset" ]]; then assets+=("$asset"); fi
done
for math in -fno-fast-math -ffast-math; do
    "${CXX:-c++}" -std=c++17 -O2 "$math" -pthread -Wall -Wextra -Wpedantic \
        -I "$root/ANTAGONIZ/Header/ProjectUser" -I "$root/ThirdParty" -I "$root/ThirdParty/glm" \
        "$root/Tests/Meteorite/check_baked.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralMeteorite.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralMeteoriteExport.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/MeteoriteBakedAsset.cpp" \
        -o "$temporary/check_baked"
    "$temporary/check_baked" "$temporary" "${assets[@]}"
done

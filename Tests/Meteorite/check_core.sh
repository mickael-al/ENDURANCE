#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
temporary=$(mktemp -d "${TMPDIR:-/tmp}/endurance-meteorite.XXXXXXXX")
trap 'rm -rf -- "$temporary"' EXIT
for math in -fno-fast-math -ffast-math; do
    "${CXX:-c++}" -std=c++17 -O2 "$math" -pthread -Wall -Wextra -Wpedantic \
        -I "$root/ANTAGONIZ/Header/ProjectUser" -I "$root/ThirdParty" -I "$root/ThirdParty/glm" \
        "$root/Tests/Meteorite/check_core.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralMeteorite.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralMeteoriteExport.cpp" \
        -o "$temporary/check_core"
    "$temporary/check_core" "$temporary"
done

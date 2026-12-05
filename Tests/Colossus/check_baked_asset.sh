#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
temporary=$(mktemp -d "${TMPDIR:-/tmp}/endurance-colossus-load.XXXXXXXX")
trap 'rm -rf -- "$temporary"' EXIT
for mode in standard fast-math; do
    flags=(-std=c++17 -O2 -Wall -Wextra -pthread)
    if [[ "$mode" == fast-math ]]; then flags+=(-ffast-math); fi
    "${CXX:-c++}" "${flags[@]}" \
        -I "$root/ThirdParty" -I "$root/ThirdParty/glm" \
        -I "$root/ANTAGONIZ/Header/ProjectUser" -I "$root/ANTAGONIZ/Header/Miscellaneous" \
        "$root/Tests/Colossus/check_baked_asset.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ColossusBakedAsset.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralColossusExport.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralColossusRig.cpp" \
        -o "$temporary/check_baked_asset"
    "$temporary/check_baked_asset" "$temporary" "$@"
done

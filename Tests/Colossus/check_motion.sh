#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
temporary=$(mktemp -d "${TMPDIR:-/tmp}/endurance-colossus-motion.XXXXXXXX")
trap 'rm -rf -- "$temporary"' EXIT
python3 "$root/Tests/Colossus/extract_motion_fixture.py" \
    "$root/ENDURANCE/Ressources/Model/Colossus/Baked/stone_colossus.glb" \
    "$temporary/actual_rig_fixture.hpp"
actual=()
if test -f "$temporary/actual_rig_fixture.hpp"; then
    actual+=(-DCOLOSSUS_ACTUAL_RIG_FIXTURE -I "$temporary")
fi
for mode in standard fast-math; do
    flags=(-std=c++17 -O2 -Wall -Wextra -pthread)
    if [[ "$mode" == fast-math ]]; then flags+=(-ffast-math); fi
    "${CXX:-c++}" "${flags[@]}" "${actual[@]}" \
        -I "$root/ANTAGONIZ/Header/ProjectUser" \
        -I "$root/ANTAGONIZ/Header/Miscellaneous" \
        -I "$root/ThirdParty/glm" \
        "$root/Tests/Colossus/check_motion.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/StoneColossusMotion.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralColossusRig.cpp" \
        "$root/ANTAGONIZ/Source/ProjectUser/ProceduralColossus.cpp" \
        -o "$temporary/check_motion"
    "$temporary/check_motion"
done

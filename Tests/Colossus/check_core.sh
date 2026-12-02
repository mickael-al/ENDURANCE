#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
temporary=$(mktemp -d "${TMPDIR:-/tmp}/endurance-colossus.XXXXXXXX")
trap 'rm -rf -- "$temporary"' EXIT
cxx=${CXX:-c++}
for mode in standard fast-math; do
    flags=(-std=c++17 -O2 -Wall -Wextra -pthread)
    if [[ "$mode" == fast-math ]]; then flags+=(-ffast-math); fi
    gpu_flags=()
    if [[ "$mode" == fast-math ]]; then gpu_flags+=(--fast-math); fi
    printf 'Stone colossus GPU geometry/rig/export (%s)\n' "$mode"
    python3 "$root/Tests/Colossus/check_gpu.py" "${gpu_flags[@]}"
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

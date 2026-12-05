#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
temporary=$(mktemp -d "${TMPDIR:-/tmp}/endurance-relative-frames.XXXXXXXX")
trap 'rm -rf -- "$temporary"' EXIT
for mode in standard fast-math; do
    flags=(-std=c++17 -O2 -Wall -Wextra -DGLM_ENABLE_EXPERIMENTAL)
    if [[ "$mode" == fast-math ]]; then flags+=(-ffast-math); fi
    "${CXX:-c++}" "${flags[@]}" \
        -I "$root/Tests/Colossus/relative_frames_fixture" \
        -I "$root/ThirdParty/glm" -I "$root/ANTAGONIZ/Header/Rendering/Shape" \
        "$root/Tests/Colossus/check_relative_frames.cpp" \
        "$root/ANTAGONIZ/Source/Rendering/Shape/CameraRelativeModelFrame.cpp" \
        -o "$temporary/check_relative_frames"
    "$temporary/check_relative_frames"
done

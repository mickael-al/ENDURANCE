#!/usr/bin/env bash
set -euo pipefail
endurance_test_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
endurance_test_directory="$(mktemp -d "${TMPDIR:-/tmp}/endurance-locomotion-benchmark.XXXXXX")"
trap 'rm -rf -- "$endurance_test_directory"' EXIT
cd -- "$endurance_test_root"
# Compile the selected reference alongside current code for identical inputs,
# compiler options and alternating timing runs. No engine build is required.
endurance_reference="${ENDURANCE_IK_REFERENCE:-4c7a34e}"
git show "${endurance_reference}:ANTAGONIZ/Header/ProjectUser/EnduranceLocomotionPose.hpp" |
    sed 's/LocomotionPose/ReferenceLocomotionPose/g' > "$endurance_test_directory/ReferenceLocomotionPose.hpp"
git show "${endurance_reference}:ANTAGONIZ/Source/ProjectUser/EnduranceLocomotionPose.cpp" |
    sed -e 's/"EnduranceLocomotionPose.hpp"/"ReferenceLocomotionPose.hpp"/' \
        -e 's/LocomotionPose/ReferenceLocomotionPose/g' \
        -e 's/ReferenceReferenceLocomotionPose/ReferenceLocomotionPose/g' > "$endurance_test_directory/ReferenceLocomotionPose.cpp"
endurance_math_flag="-fno-fast-math"
if [[ "${ENDURANCE_IK_FAST_MATH:-0}" == "1" ]]; then endurance_math_flag="-ffast-math"; fi
"${CXX:-g++}" -std=c++17 -O2 -ffunction-sections -fdata-sections "$endurance_math_flag" \
    -DGLEW_NO_GLU -DGLFW_INCLUDE_NONE -Wall -Wextra \
    -I"$endurance_test_directory" -IANTAGONIZ/Header -IANTAGONIZ/Header/ProjectUser \
    -IANTAGONIZ/Header/Rendering/Shape -IANTAGONIZ/Header/Rendering/Shader \
    -IANTAGONIZ/Header/Rendering/Materials -IANTAGONIZ/Header/Interface \
    -IANTAGONIZ/Header/Struct -IANTAGONIZ/Header/Miscellaneous -IANTAGONIZ/Header/Debug \
    -IThirdParty -IThirdParty/glm -IThirdParty/glfw/include \
    Tests/CharacterLocomotionPoseBenchmark.cpp ANTAGONIZ/Source/ProjectUser/EnduranceLocomotionPose.cpp \
    "$endurance_test_directory/ReferenceLocomotionPose.cpp" \
    ANTAGONIZ/Source/ProjectUser/EnduranceCharacterPose.cpp \
    ANTAGONIZ/Source/ProjectUser/EnduranceCharacterAsset.cpp \
    ANTAGONIZ/Source/Rendering/Shape/ModelManager.cpp \
    ThirdParty/OpenFBX/src/ofbx.cpp ThirdParty/OpenFBX/src/miniz.c \
    -Wl,--gc-sections -o "$endurance_test_directory/benchmark"
printf 'Reference=%s math=%s\n' "$endurance_reference" "$endurance_math_flag"
"$endurance_test_directory/benchmark" "${ENDURANCE_IK_BENCHMARK_REPEATS:-40}"

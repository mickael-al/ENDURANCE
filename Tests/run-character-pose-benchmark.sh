#!/usr/bin/env bash
set -euo pipefail
endurance_test_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
endurance_test_temp="$(mktemp -d "${TMPDIR:-/tmp}/endurance-character-pose-benchmark.XXXXXX")"
trap 'rm -rf -- "$endurance_test_temp"' EXIT
cd -- "$endurance_test_root"
endurance_pose_source="ANTAGONIZ/Source/ProjectUser/EnduranceCharacterPose.cpp"
endurance_reference_source=()
endurance_reference_define=()
# Optional: compile an older hair implementation under the current arithmetic
# policy, retaining current FBX import/input generation for an isolated comparison.
if [[ "${1:-}" == "--baseline-ref" ]]; then
    endurance_pose_ref="${2:?Usage: $0 [--baseline-ref REF] [snapshots.bin]}"
    git show "$endurance_pose_ref:ANTAGONIZ/Header/ProjectUser/EnduranceCharacterPose.hpp" > "$endurance_test_temp/EnduranceCharacterPose.hpp"
    git show "$endurance_pose_ref:ANTAGONIZ/Source/ProjectUser/EnduranceCharacterPose.cpp" > "$endurance_test_temp/EnduranceCharacterPose.cpp"
    endurance_pose_source="$endurance_test_temp/EnduranceCharacterPose.cpp"
    shift 2
fi
if [[ "${1:-}" == "--compare-ref" ]]; then
    endurance_pose_ref="${2:?Usage: $0 [--compare-ref REF] [snapshots.bin]}"
    git show "$endurance_pose_ref:ANTAGONIZ/Header/ProjectUser/EnduranceCharacterPose.hpp" |
        sed 's/namespace EnduranceCharacter/namespace EnduranceCharacterReference/' > "$endurance_test_temp/EnduranceCharacterPoseReference.hpp"
    git show "$endurance_pose_ref:ANTAGONIZ/Source/ProjectUser/EnduranceCharacterPose.cpp" |
        sed -e 's/EnduranceCharacterPose.hpp/EnduranceCharacterPoseReference.hpp/' \
            -e 's/namespace EnduranceCharacter/namespace EnduranceCharacterReference/' > "$endurance_test_temp/EnduranceCharacterPoseReference.cpp"
    endurance_reference_source=("$endurance_test_temp/EnduranceCharacterPoseReference.cpp")
    endurance_reference_define=(-DENDURANCE_POSE_REFERENCE)
    shift 2
fi
endurance_extra_flags=()
if [[ -n "${ENDURANCE_POSE_BENCH_CXXFLAGS:-}" ]]; then
    read -r -a endurance_extra_flags <<< "$ENDURANCE_POSE_BENCH_CXXFLAGS"
fi
endurance_compile_flags=(
    -std=c++17 -O2 -ffunction-sections -fdata-sections -fno-fast-math -fno-math-errno
    "${endurance_extra_flags[@]}"
    -DGLEW_NO_GLU -DGLFW_INCLUDE_NONE
    -I"$endurance_test_temp" -IANTAGONIZ/Header -IANTAGONIZ/Header/ProjectUser
    -IANTAGONIZ/Header/Rendering/Shape -IANTAGONIZ/Header/Rendering/Shader
    -IANTAGONIZ/Header/Rendering/Materials -IANTAGONIZ/Header/Interface
    -IANTAGONIZ/Header/Struct -IANTAGONIZ/Header/Miscellaneous -IANTAGONIZ/Header/Debug
    -IThirdParty -IThirdParty/glm -IThirdParty/glfw/include
)
# Match the engine's per-file exceptions: physical math remains strict even
# when the rest of a Release build uses fast-math and link-time optimization.
for endurance_physics_source in ClothSimulation PreparedClothContacts; do
    "${CXX:-g++}" "${endurance_compile_flags[@]}" -fexceptions -fno-fast-math -fno-math-errno \
        -c "ANTAGONIZ/Source/Physics/$endurance_physics_source.cpp" \
        -o "$endurance_test_temp/$endurance_physics_source.o"
done
# FMA contraction also changes roundoff at contact boundaries; keep the same
# scalar operation order in both implementations when checking exact replay.
"${CXX:-g++}" "${endurance_compile_flags[@]}" -fexceptions -fno-fast-math -fno-math-errno -ffp-contract=off \
    -c "$endurance_pose_source" -o "$endurance_test_temp/Pose.o"
endurance_reference_object=()
if [[ ${#endurance_reference_source[@]} -ne 0 ]]; then
    endurance_reference_math=(-fexceptions -fno-fast-math -fno-math-errno -ffp-contract=off)
    # Compare the old Release policy with the new strict solver, using exactly
    # the same input values inside one process. Default compares equal policies.
    if [[ "${ENDURANCE_POSE_BENCH_REFERENCE_FAST:-0}" == "1" ]]; then
        endurance_reference_math=(-fexceptions -ffast-math)
    fi
    "${CXX:-g++}" "${endurance_compile_flags[@]}" "${endurance_reference_math[@]}" \
        -c "${endurance_reference_source[0]}" -o "$endurance_test_temp/ReferencePose.o"
    endurance_reference_object=("$endurance_test_temp/ReferencePose.o")
fi
"${CXX:-g++}" "${endurance_compile_flags[@]}" \
    Tests/CharacterPoseBenchmark.cpp "${endurance_reference_define[@]}" \
    "$endurance_test_temp/Pose.o" "${endurance_reference_object[@]}" \
    ANTAGONIZ/Source/ProjectUser/EnduranceCharacterAsset.cpp \
    "$endurance_test_temp/ClothSimulation.o" "$endurance_test_temp/PreparedClothContacts.o" \
    ANTAGONIZ/Source/Rendering/Shape/ModelManager.cpp ANTAGONIZ/Source/Rendering/Shape/ShapeBufferSkeleton.cpp \
    ThirdParty/OpenFBX/src/ofbx.cpp ThirdParty/OpenFBX/src/miniz.c \
    -Wl,--gc-sections -o "$endurance_test_temp/benchmark"
"$endurance_test_temp/benchmark" "$@"

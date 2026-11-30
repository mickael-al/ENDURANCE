#!/usr/bin/env bash
set -euo pipefail
endurance_test_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
# Set SOURCE_ROOT to a baseline checkout/snapshot containing the animation
# header/source. Importer dependencies still come from this working tree.
# Alternatively, --baseline-ref REF as the first arguments extracts those two
# files from a verified commit, overriding SOURCE_ROOT without a checkout.
endurance_animation_root="${ENDURANCE_ANIMATION_SOURCE_ROOT:-$endurance_test_root}"
endurance_baseline_directory=""
endurance_temporary_binary=""
endurance_benchmark_cleanup() {
    if [[ -n "$endurance_temporary_binary" ]]; then rm -f -- "$endurance_temporary_binary"; fi
    if [[ -n "$endurance_baseline_directory" ]]; then rm -rf -- "$endurance_baseline_directory"; fi
}
trap endurance_benchmark_cleanup EXIT
cd -- "$endurance_test_root"
if [[ "${1:-}" == "--baseline-ref" ]]; then
    if [[ $# -lt 2 || -z "$2" ]]; then
        printf '%s\n' '--baseline-ref requires a commit reference' >&2
        exit 2
    fi
    if ! endurance_baseline_commit="$(git rev-parse --verify --end-of-options "${2}^{commit}")"; then
        printf '%s\n' 'Unable to resolve the animation baseline commit' >&2
        exit 2
    fi
    endurance_baseline_directory="$(mktemp -d "${TMPDIR:-/tmp}/endurance-animation-baseline.XXXXXX")"
    endurance_animation_root="$endurance_baseline_directory"
    mkdir -p -- "$endurance_animation_root/ANTAGONIZ/Header/ProjectUser" \
        "$endurance_animation_root/ANTAGONIZ/Source/ProjectUser"
    git show "$endurance_baseline_commit:ANTAGONIZ/Header/ProjectUser/EnduranceCharacterAnimation.hpp" \
        > "$endurance_animation_root/ANTAGONIZ/Header/ProjectUser/EnduranceCharacterAnimation.hpp"
    git show "$endurance_baseline_commit:ANTAGONIZ/Source/ProjectUser/EnduranceCharacterAnimation.cpp" \
        > "$endurance_animation_root/ANTAGONIZ/Source/ProjectUser/EnduranceCharacterAnimation.cpp"
    shift 2
fi
if [[ -n "${ENDURANCE_ANIMATION_BENCHMARK_BINARY:-}" ]]; then
    endurance_test_binary="$ENDURANCE_ANIMATION_BENCHMARK_BINARY"
else
    endurance_test_binary="$(mktemp "${TMPDIR:-/tmp}/endurance-animation-benchmark.XXXXXX")"
    endurance_temporary_binary="$endurance_test_binary"
fi
endurance_math_flag="-fno-fast-math"
if [[ "${ENDURANCE_ANIMATION_FAST_MATH:-0}" == "1" ]]; then endurance_math_flag="-ffast-math"; fi
endurance_optimization_flags=(-O2 "$endurance_math_flag")
# Match the GNU/Linux release flags in CMakeLists.txt for production comparisons.
# RELEASE=1 overrides FAST_MATH because the production release enables it.
if [[ "${ENDURANCE_ANIMATION_BENCHMARK_RELEASE:-0}" == "1" ]]; then
    endurance_optimization_flags=(-O3 -march=native -ffast-math -flto -fno-plt)
fi
"${CXX:-g++}" -std=c++17 "${endurance_optimization_flags[@]}" -ffunction-sections -fdata-sections \
    -DGLEW_NO_GLU -DGLFW_INCLUDE_NONE -Wall -Wextra \
    -I"$endurance_animation_root/ANTAGONIZ/Header/ProjectUser" \
    -IANTAGONIZ/Header -IANTAGONIZ/Header/ProjectUser \
    -IANTAGONIZ/Header/Rendering/Shape -IANTAGONIZ/Header/Rendering/Shader \
    -IANTAGONIZ/Header/Rendering/Materials -IANTAGONIZ/Header/Interface \
    -IANTAGONIZ/Header/Struct -IANTAGONIZ/Header/Miscellaneous -IANTAGONIZ/Header/Debug \
    -IThirdParty -IThirdParty/glm -IThirdParty/glfw/include \
    Tests/CharacterAnimationBenchmark.cpp \
    "$endurance_animation_root/ANTAGONIZ/Source/ProjectUser/EnduranceCharacterAnimation.cpp" \
    ANTAGONIZ/Source/Rendering/Shape/ModelManager.cpp \
    ANTAGONIZ/Source/Rendering/Shape/ShapeBufferSkeleton.cpp \
    ThirdParty/OpenFBX/src/ofbx.cpp ThirdParty/OpenFBX/src/miniz.c \
    -Wl,--gc-sections -o "$endurance_test_binary"
"$endurance_test_binary" "$@"

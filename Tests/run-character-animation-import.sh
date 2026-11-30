#!/usr/bin/env bash
set -euo pipefail
endurance_test_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
endurance_test_binary="$(mktemp "${TMPDIR:-/tmp}/endurance-character-animation-import.XXXXXX")"
trap 'rm -f -- "$endurance_test_binary"' EXIT
cd -- "$endurance_test_root"
"${CXX:-g++}" -std=c++17 -O2 -ffunction-sections -fdata-sections \
    -fno-fast-math -DGLEW_NO_GLU -DGLFW_INCLUDE_NONE \
    -IANTAGONIZ/Header/Rendering/Shape -IANTAGONIZ/Header/Rendering/Shader \
    -IANTAGONIZ/Header/Rendering/Materials -IANTAGONIZ/Header/Interface \
    -IANTAGONIZ/Header/Struct -IANTAGONIZ/Header/Miscellaneous -IANTAGONIZ/Header/Debug \
    -IThirdParty -IThirdParty/glm -IThirdParty/glfw/include \
    Tests/CharacterAnimationImport.cpp ANTAGONIZ/Source/Rendering/Shape/ModelManager.cpp \
    ANTAGONIZ/Source/Rendering/Shape/ShapeBufferSkeleton.cpp \
    ThirdParty/OpenFBX/src/ofbx.cpp ThirdParty/OpenFBX/src/miniz.c \
    -Wl,--gc-sections -o "$endurance_test_binary"
"$endurance_test_binary" "$@"

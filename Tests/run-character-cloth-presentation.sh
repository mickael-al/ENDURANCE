#!/usr/bin/env bash
set -euo pipefail
endurance_test_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
endurance_test_binary="$(mktemp "${TMPDIR:-/tmp}/endurance-character-cloth.XXXXXX")"
trap 'rm -f -- "$endurance_test_binary"' EXIT
cd -- "$endurance_test_root"
"${CXX:-g++}" -std=c++17 -O2 -ffunction-sections -fdata-sections -fno-fast-math \
    -DGLEW_NO_GLU -DGLFW_INCLUDE_NONE -Wall -Wextra \
    -IANTAGONIZ/Header -IANTAGONIZ/Header/ProjectUser -IANTAGONIZ/Header/Physics \
    -IANTAGONIZ/Header/Rendering/Shape -IANTAGONIZ/Header/Rendering/Shader \
    -IANTAGONIZ/Header/Rendering/Materials -IANTAGONIZ/Header/Interface \
    -IANTAGONIZ/Header/Struct -IANTAGONIZ/Header/Miscellaneous -IANTAGONIZ/Header/Debug \
    -IThirdParty -IThirdParty/glm -IThirdParty/glfw/include \
    Tests/CharacterClothPresentation.cpp ANTAGONIZ/Source/Physics/ClothSimulation.cpp \
    ANTAGONIZ/Source/Physics/PreparedClothContacts.cpp \
    ANTAGONIZ/Source/ProjectUser/EnduranceLocomotionPose.cpp \
    ANTAGONIZ/Source/ProjectUser/EnduranceCharacterPose.cpp \
    ANTAGONIZ/Source/ProjectUser/EnduranceCharacterAsset.cpp \
    ANTAGONIZ/Source/Rendering/Shape/ModelManager.cpp \
    ThirdParty/OpenFBX/src/ofbx.cpp ThirdParty/OpenFBX/src/miniz.c \
    -Wl,--gc-sections -o "$endurance_test_binary"
"$endurance_test_binary"

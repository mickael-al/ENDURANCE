#!/usr/bin/env python3
"""Exercise production packed shadow snapshots, preserving legacy GPU matrices.

Optionally pass --legacy-revision REV to compile that revision's Lights.cpp too
and compare all legacy matrix, position and split bytes across the same scenes.
"""
import argparse
import os
from pathlib import Path
import subprocess
import struct
import tempfile
import check_shadow_bounds as fixture

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--legacy-revision")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="endurance-relative-shadows-") as directory:
        tmp = Path(directory)
        files = {
            "glcore.hpp": fixture.GL, "GObject.hpp": fixture.GOBJECT,
            "GraphicsDataMisc.hpp": fixture.GRAPHICS, "Camera.hpp": fixture.CAMERA,
            "Engine.hpp": fixture.ENGINE, "PointeurClass.hpp": '#include "Engine.hpp"\n',
            "Transform.hpp": '#include "GObject.hpp"\n', "Component.hpp": '#pragma once\n',
            "Debug.hpp": '#pragma once\nnamespace Debug {template<class T>void INITSUCCESS(T){} template<class T>void RELEASESUCCESS(T){} template<class T>void Error(T){}}\n',
            "imgui-cmake/Header/imgui.h": fixture.IMGUI,
        }
        for name, content in files.items():
            path = tmp / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
        includes = [tmp, ROOT / "ANTAGONIZ/Header/Rendering/Light",
                    ROOT / "ANTAGONIZ/Header/Interface", ROOT / "ANTAGONIZ/Header/Struct",
                    ROOT / "ThirdParty/glm"]
        light_source = ROOT / "ANTAGONIZ/Source/Rendering/Light"
        sources = [ROOT / "Tests/Atmosphere/check_relative_shadows.cpp"]
        sources += [light_source / (name + ".cpp") for name in ("LightManager", "DirectionalLight", "PointLight", "SpotLight")]
        for flags, name in ((["-O2"], "normal"), (["-O3", "-ffast-math"], "fast-math")):
            command = [os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Wno-sign-compare"] + flags
            for include in includes:
                command += ["-I", str(include)]
            binary = tmp / name
            subprocess.run(command + [str(path) for path in sources] + [str(light_source / "Lights.cpp"), "-o", str(binary)], check=True)
            print(f"Production relative shadows: {name}", flush=True)
            subprocess.run([str(binary)], check=True)
            if args.legacy_revision:
                legacy = tmp / "LegacyLights.cpp"
                legacy.write_bytes(subprocess.check_output(["git", "show", f"{args.legacy_revision}:ANTAGONIZ/Source/Rendering/Light/Lights.cpp"], cwd=ROOT))
                old_binary = tmp / ("legacy-" + name)
                subprocess.run(command + [str(path) for path in sources] + [str(legacy), "-o", str(old_binary)], check=True)
                before = subprocess.check_output([str(old_binary), "--capture-legacy"])
                after = subprocess.check_output([str(binary), "--capture-legacy"])
                if before != after:
                    a = struct.unpack(f"{len(before) // 4}f", before)
                    b = struct.unpack(f"{len(after) // 4}f", after)
                    changed = [(i // 220, (i // 20) % 11, i % 20, x, y)
                               for i, (x, y) in enumerate(zip(a, b)) if x != y]
                    raise AssertionError(f"Legacy shadow matrices/positions/splits changed (scene, layer, field, before, after): {changed[:16]}")
                print(f"PASS legacy {args.legacy_revision}: {len(after)} GPU matrix/position/split bytes unchanged", flush=True)


if __name__ == "__main__":
    main()

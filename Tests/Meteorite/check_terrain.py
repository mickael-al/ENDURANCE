#!/usr/bin/env python3
"""Run production meteor trajectory queries against known packed GPU geometry."""
import argparse
import ctypes
import ctypes.util
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tests/Terrain"))
from gl_headless import GL


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fast-math", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="meteor-terrain-") as temporary:
        os.environ["ENDURANCE_SHADER_CACHE_DIR"] = str(Path(temporary) / "cache")
        library = Path(temporary) / "meteor_terrain.so"
        command = [os.environ.get("CXX", "c++"), "-std=c++17", "-O2", "-Wall", "-Wextra",
                   "-fPIC", "-shared", "-DGLEW_NO_GLU", "-pthread", "-Wl,-z,defs"]
        if args.fast_math:
            command.append("-ffast-math")
        for include in ("ThirdParty", "ThirdParty/glm", "ANTAGONIZ/Header/Struct",
                        "ANTAGONIZ/Header/Miscellaneous", "ANTAGONIZ/Header/ProjectUser",
                        "ANTAGONIZ/Header/Rendering/Shader"):
            command.extend(("-I", str(ROOT / include)))
        for source in ("Tests/Meteorite/check_terrain.cpp",
                       "ANTAGONIZ/Source/ProjectUser/MeteorTerrainSampler.cpp",
                       "ANTAGONIZ/Source/Miscellaneous/ProceduralTerrainResidentSurfacePolicy.cpp",
                       "ANTAGONIZ/Source/Rendering/Shader/ComputeShader.cpp",
                       "ANTAGONIZ/Source/Rendering/Shader/ShaderCompilation.cpp",
                       "ANTAGONIZ/Source/Rendering/Shader/ShaderBinaryCache.cpp"):
            command.append(str(ROOT / source))
        command.extend(("-l:" + ctypes.util.find_library("GLEW"), "-l:libGL.so.1", "-o", str(library)))
        subprocess.run(command, check=True)
        with GL() as gl:
            print(f"OpenGL {gl.version}; {gl.renderer}", flush=True)
            runner = ctypes.CDLL(str(library))
            runner.meteor_terrain_tests.argtypes = [ctypes.c_char_p]
            runner.meteor_terrain_tests.restype = ctypes.c_int
            return runner.meteor_terrain_tests(str(ROOT / "Asset/Shader/Meteorite/terrain_ray.C.glsl").encode())


if __name__ == "__main__":
    raise SystemExit(main())

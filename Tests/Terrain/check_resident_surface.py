#!/usr/bin/env python3
"""Exercise production asynchronous terrain probes against known packed GPU meshes."""
import argparse
import ctypes
import ctypes.util
import os
from pathlib import Path
import subprocess
import tempfile
from gl_headless import GL

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--glew-object", type=Path)
    parser.add_argument("--fast-math", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="terrain-resident-surface-") as temporary:
        os.environ["ENDURANCE_SHADER_CACHE_DIR"] = str(Path(temporary) / "cache")
        library = Path(temporary) / "resident_surface.so"
        command = [os.environ.get("CXX", "c++"), "-std=c++17", "-O2", "-Wall", "-Wextra",
                   "-fPIC", "-shared", "-DGLEW_NO_GLU", "-pthread", "-Wl,-z,defs"]
        if args.fast_math:
            command.append("-ffast-math")
        for include in ("ThirdParty", "ThirdParty/glm", "ANTAGONIZ/Header/Struct",
                        "ANTAGONIZ/Header/Miscellaneous", "ANTAGONIZ/Header/Rendering/Shader"):
            command.extend(("-I", str(ROOT / include)))
        for source in ("Tests/Terrain/check_resident_surface.cpp",
                       "ANTAGONIZ/Source/Miscellaneous/ProceduralTerrainResidentSurface.cpp",
                       "ANTAGONIZ/Source/Miscellaneous/ProceduralTerrainResidentSurfacePolicy.cpp",
                       "ANTAGONIZ/Source/Rendering/Shader/ComputeShader.cpp",
                       "ANTAGONIZ/Source/Rendering/Shader/ShaderCompilation.cpp",
                       "ANTAGONIZ/Source/Rendering/Shader/ShaderBinaryCache.cpp"):
            command.append(str(ROOT / source))
        command.append(str(args.glew_object.resolve()) if args.glew_object else
                       "-l:" + ctypes.util.find_library("GLEW"))
        command.extend(("-l:libGL.so.1", "-o", str(library)))
        subprocess.run(command, check=True)
        with GL() as gl:
            print(f"OpenGL {gl.version}; {gl.renderer}", flush=True)
            runner = ctypes.CDLL(str(library))
            runner.terrain_resident_surface_tests.argtypes = [ctypes.c_char_p]
            runner.terrain_resident_surface_tests.restype = ctypes.c_int
            return runner.terrain_resident_surface_tests(
                str(ROOT / "Asset/Shader/ProceduralTerrain/resident_surface.C.glsl").encode())


if __name__ == "__main__":
    raise SystemExit(main())

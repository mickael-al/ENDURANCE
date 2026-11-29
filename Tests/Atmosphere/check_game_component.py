#!/usr/bin/env python3
"""Run real game component + atmosphere C++ and game fog GLSL on headless GL.

Only ownership, the input clock and ImGui are fixtures. Blocking readbacks below
are test instrumentation; the production component retains fence-polled reads.
"""
import argparse
import ctypes
import os
from pathlib import Path
import subprocess
import tempfile

from gl_support import AtmosphereGL,ROOT


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--footstep-biome-only",action="store_true",help="Exercise only the independent local climate query")
    parser.add_argument("--fast-math",action="store_true",help="Compile production with fast math, keeping test assertions strict")
    options=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="endurance-game-atmosphere-") as temporary:
        directory=Path(temporary)
        library=directory/"runtime.so"
        command=[os.environ.get("CXX","c++"),"-std=c++17","-O2","-Wall","-Wextra",
                 "-Wno-unused-parameter","-fPIC","-DGLEW_NO_GLU","-pthread",
                 "-fvisibility=hidden","-ffunction-sections","-fdata-sections"]
        for path in ("Tests/Atmosphere/game_runtime_fixture","Tests/Atmosphere/runtime_fixture",
                     "ANTAGONIZ/Header/ProjectUser","ANTAGONIZ/Header/User",
                     "ANTAGONIZ/Header/Interface","ANTAGONIZ/Header/Struct",
                     "ANTAGONIZ/Header/Rendering/Shader","ANTAGONIZ/Header/Miscellaneous",
                     "ThirdParty","ThirdParty/glm"):
            command.extend(("-I",str(ROOT/path)))
        sources=("Tests/Atmosphere/check_game_component.cpp",
                 "ANTAGONIZ/Source/ProjectUser/EnduranceAtmosphere.cpp",
                 "ANTAGONIZ/Source/ProjectUser/EnduranceMoonMesh.cpp",
                 "ANTAGONIZ/Source/Rendering/Shader/Atmosphere.cpp",
                 "ANTAGONIZ/Source/Rendering/Shader/MoonMeshCache.cpp",
                 "ANTAGONIZ/Source/Rendering/Shader/AtmosphereSettings.cpp",
                 "ANTAGONIZ/Source/Rendering/Shader/ComputeShader.cpp",
                 "ANTAGONIZ/Source/Rendering/Shader/ShaderCompilation.cpp",
                 "ANTAGONIZ/Source/Rendering/Shader/ShaderBinaryCache.cpp")
        objects=[]
        for index,path in enumerate(sources):
            output=directory/f"{index}.o"
            flags=["-ffast-math"] if options.fast_math and index>0 else []
            subprocess.run(command+flags+["-c",str(ROOT/path),"-o",str(output)],check=True)
            objects.append(str(output))
        subprocess.run([command[0],"-shared",*objects,
                        "-l:libGLEW.so.2.2","-l:libGL.so.1","-l:libEGL.so.1","-ldl",
                        "-Wl,--gc-sections","-Wl,-z,defs","-o",str(library)],check=True)
        os.environ["ENDURANCE_SHADER_CACHE_DIR"]=str(directory/"cache")
        with AtmosphereGL() as gl:
            print(f"OpenGL {gl.version}; renderer: {gl.renderer}",flush=True)
            runner=ctypes.CDLL(str(library))
            runner.game_atmosphere_runtime_tests.argtypes=[ctypes.c_char_p,ctypes.c_bool]
            runner.game_atmosphere_runtime_tests.restype=ctypes.c_int
            result=runner.game_atmosphere_runtime_tests(str(ROOT).encode(),options.footstep_biome_only)
            if result: raise SystemExit(result)


if __name__=="__main__":
    main()

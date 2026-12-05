#!/usr/bin/env python3
"""Run the production Colossus Lab and ImGui inside a disposable EGL context.

Only HUD ownership and the engine service locator are narrow fixtures. Geometry,
rigging, export, the GPU preview, and all editor widgets are production C++.
"""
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
    parser.add_argument("--glew-object", type=Path)
    parser.add_argument("--fast-math", action="store_true")
    parser.add_argument("--capture-dir", type=Path, help="Save real GPU PPM captures")
    parser.add_argument("--capture-resolution", type=int, default=128, choices=(64,128,256,512))
    args = parser.parse_args()
    if args.capture_dir:
        os.environ["ENDURANCE_COLOSSUS_CAPTURE_DIR"] = str(args.capture_dir.resolve())
        os.environ["ENDURANCE_COLOSSUS_CAPTURE_RESOLUTION"] = str(args.capture_resolution)
    os.environ["ENDURANCE_COLOSSUS_SHADER_DIR"] = str(ROOT / "Asset/Shader/Colossus")
    os.environ["ENDURANCE_COLOSSUS_SCENE"] = str(ROOT / "ENDURANCE/Scene/StoneColossusGeneratorLab.scene")
    with tempfile.TemporaryDirectory(prefix="endurance-colossus-lab-") as temporary:
        directory = Path(temporary)
        binary = directory / "Bin"
        binary.mkdir()
        (directory / "Asset").symlink_to(ROOT / "Asset", target_is_directory=True)
        library = directory / "colossus-lab.so"
        command = [os.environ.get("CXX", "c++"), "-std=c++17", "-O2", "-fPIC",
                   "-shared", "-DGLEW_NO_GLU", "-pthread", "-Wl,-z,defs"]
        if args.fast_math:
            command.append("-ffast-math")
        for include in ("ThirdParty", "ThirdParty/glm", "ThirdParty/imgui-cmake/Header",
                        "ANTAGONIZ/Header", "ANTAGONIZ/Header/ProjectUser",
                        "ANTAGONIZ/Header/User", "ANTAGONIZ/Header/Struct",
                        "ANTAGONIZ/Header/Interface", "ANTAGONIZ/Header/Miscellaneous",
                        "ANTAGONIZ/Header/Rendering/ImGUI", "ANTAGONIZ/Header/Debug"):
            command.extend(("-I", str(ROOT / include)))
        sources = ["Tests/Colossus/check_lab.cpp",
                   "ANTAGONIZ/Source/ProjectUser/ProceduralColossus.cpp",
                   "ANTAGONIZ/Source/ProjectUser/ProceduralColossusGpu.cpp",
                   "ANTAGONIZ/Source/ProjectUser/ProceduralColossusRig.cpp",
                   "ANTAGONIZ/Source/ProjectUser/ProceduralColossusExport.cpp",
                   "ANTAGONIZ/Source/ProjectUser/StoneColossusPreview.cpp"]
        sources.extend("ThirdParty/imgui-cmake/Source/" + name + ".cpp"
                       for name in ("imgui", "imgui_draw", "imgui_widgets", "imgui_tables"))
        command.extend(str(ROOT / source) for source in sources)
        if args.glew_object:
            command.append(str(args.glew_object.resolve()))
        else:
            glew = ctypes.util.find_library("GLEW")
            if not glew:
                raise RuntimeError("GLEW unavailable; supply --glew-object")
            command.append("-l:" + glew)
        command.extend(("-l:libGL.so.1", "-o", str(library)))
        subprocess.run(command, check=True)
        with GL() as gl:
            print(f"OpenGL {gl.version}; {gl.renderer}", flush=True)
            runner = ctypes.CDLL(str(library))
            runner.colossus_lab_tests.restype = ctypes.c_int
            previous = Path.cwd()
            try:
                os.chdir(binary)
                return runner.colossus_lab_tests()
            finally:
                os.chdir(previous)


if __name__ == "__main__":
    raise SystemExit(main())

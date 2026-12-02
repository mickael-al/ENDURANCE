#!/usr/bin/env python3
"""Validate the actual compute-shader colossus pipeline in desktop OpenGL/EGL.

Default tests use 64^3 for quick turnaround. --resolution 512 --single exercises
one complete full-size GPU volume, all three LODs, the 20-bone rig and GLB export.
No CPU isosurface fallback or shader fixture replaces production generation.
"""
import argparse
import ctypes
import ctypes.util
import os
import re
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
    parser.add_argument("--resolution", type=int, default=64, choices=(64,128,256,512))
    parser.add_argument("--single", action="store_true", help="One full extraction and validation; omit repeat/cancel cases")
    parser.add_argument("--output-dir", type=Path, help="Keep the generated GLB in this directory")
    parser.add_argument("--capture-dir", type=Path, help="Capture the generated mesh and IK without generating a second volume")
    args = parser.parse_args()
    if args.capture_dir:
        os.environ["ENDURANCE_COLOSSUS_CAPTURE_DIR"] = str(args.capture_dir.resolve())
    shader_root = ROOT / "Asset/Shader/Colossus"
    for shader in shader_root.glob("*.glsl"):
        for include in re.findall(r'^\s*#include\s+"([^"\n]+)"', shader.read_text(), re.MULTILINE):
            target = (shader.parent / include).resolve()
            if shader_root.resolve() not in target.parents:
                raise RuntimeError(f"Colossus shader depends on another generator: {shader}: {include}")
    for name in ("ProceduralColossusGpu.cpp", "ProceduralColossus.cpp"):
        source = (ROOT / "ANTAGONIZ/Source/ProjectUser" / name).read_text()
        if re.search(r'#include\s+"[^"\n]*ProceduralTerrain', source):
            raise RuntimeError(f"Colossus source depends on terrain runtime: {name}")
    os.environ["ENDURANCE_COLOSSUS_SHADER_DIR"] = str(shader_root)
    with tempfile.TemporaryDirectory(prefix="endurance-colossus-gpu-") as temporary:
        folder = Path(temporary)
        library = folder / "colossus-gpu-tests.so"
        command = [os.environ.get("CXX", "c++"), "-std=c++17", "-O2", "-fPIC",
                   "-shared", "-DGLEW_NO_GLU", "-pthread", "-Wl,-z,defs"]
        if args.fast_math:
            command.append("-ffast-math")
        for include in ("ThirdParty", "ThirdParty/glm", "ANTAGONIZ/Header/ProjectUser",
                        "ANTAGONIZ/Header/Struct", "ANTAGONIZ/Header/Miscellaneous",
                        "ANTAGONIZ/Header/Rendering/Shape", "ANTAGONIZ/Header/Interface"):
            command.extend(("-I", str(ROOT / include)))
        command.extend(str(ROOT / source) for source in (
            "Tests/Colossus/check_core.cpp",
            "ANTAGONIZ/Source/ProjectUser/ProceduralColossus.cpp",
            "ANTAGONIZ/Source/ProjectUser/ProceduralColossusGpu.cpp",
            "ANTAGONIZ/Source/ProjectUser/ProceduralColossusRig.cpp",
            "ANTAGONIZ/Source/ProjectUser/ProceduralColossusExport.cpp",
            "ANTAGONIZ/Source/ProjectUser/StoneColossusPreview.cpp",
            "ANTAGONIZ/Source/ProjectUser/ColossusEngineBridge.cpp"))
        if args.glew_object:
            command.append(str(args.glew_object.resolve()))
        else:
            glew = ctypes.util.find_library("GLEW")
            if not glew:
                raise RuntimeError("GLEW unavailable; supply --glew-object")
            command.append("-l:" + glew)
        command.extend(("-l:libGL.so.1", "-o", str(library)))
        subprocess.run(command, check=True)
        destination = args.output_dir.resolve() if args.output_dir else folder / "baked"
        destination.mkdir(parents=True, exist_ok=True)
        with GL() as gl:
            print(f"OpenGL {gl.version}; {gl.renderer}", flush=True)
            runner = ctypes.CDLL(str(library))
            runner.colossus_core_tests.restype = ctypes.c_int
            runner.colossus_core_tests.argtypes = (ctypes.c_char_p,ctypes.c_int,ctypes.c_int)
            return runner.colossus_core_tests(str(destination).encode(),args.resolution,int(args.single))


if __name__ == "__main__":
    raise SystemExit(main())

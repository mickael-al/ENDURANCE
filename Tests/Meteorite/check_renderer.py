#!/usr/bin/env python3
"""Exercise production instancing/frame/GLSL with the three real baked meteorites."""
import argparse
import ctypes as C
import ctypes.util
import os
from pathlib import Path
import subprocess
import sys
import tempfile
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'Tests/Terrain'))
from gl_headless import GL

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--fast-math',action='store_true');args=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='endurance-meteor-render-') as tmp:
        output=Path(tmp)/'render.so'
        command=[os.environ.get('CXX','c++'),'-std=c++17','-O2','-fPIC','-shared','-DGLEW_NO_GLU','-Wl,-z,defs']
        if args.fast_math:command+=['-ffast-math']
        for path in ('Tests/Meteorite/render_fixture','Tests/Meteorite','ANTAGONIZ/Header','ANTAGONIZ/Header/Struct','ANTAGONIZ/Header/ProjectUser','ANTAGONIZ/Header/Rendering/Shape','ANTAGONIZ/Header/Rendering/Shader','ANTAGONIZ/Header/Interface','ANTAGONIZ/Header/Miscellaneous','ThirdParty','ThirdParty/glm'):
            command+=['-I',str(ROOT/path)]
        for source in ('Tests/Meteorite/check_renderer.cpp','ANTAGONIZ/Source/ProjectUser/MeteorShowerRenderer.cpp','ANTAGONIZ/Source/ProjectUser/MeteoriteBakedAsset.cpp','ANTAGONIZ/Source/Rendering/Shape/CameraRelativeModelFrame.cpp'):
            command+=[str(ROOT/source)]
        command+=['-l:'+ctypes.util.find_library('GLEW'),'-l:libGL.so.1','-o',str(output)]
        subprocess.run(command,check=True)
        with GL() as gl:
            print('OpenGL',gl.version,gl.renderer,flush=True)
            runner=C.CDLL(str(output));runner.meteor_renderer_tests.restype=C.c_int
            previous=Path.cwd()
            try:os.chdir(ROOT);return runner.meteor_renderer_tests()
            finally:os.chdir(previous)
if __name__=='__main__':raise SystemExit(main())

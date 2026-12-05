#!/usr/bin/env python3
"""Exercise production meteor effects and GLSL in real headless OpenGL."""
from pathlib import Path
import argparse
import ctypes as C
import os
import re
import subprocess
import sys
import tempfile
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'Tests/Atmosphere'))
from gl_support import AtmosphereGL

def check_shader_portability(directory):
    # Mesa accepts smoothstep(0, .1, x), but NVIDIA reports C1101 because
    # float/double overload selection is ambiguous. Check before native GL.
    # These effects use float clamp except for explicitly constructed pixels.
    failures=[]
    for path in sorted(directory.glob('*.glsl')):
        source=re.sub(r'//[^\n]*|/\*.*?\*/',lambda m:'\n'*m[0].count('\n'),path.read_text(),flags=re.S)
        for match in re.finditer(r'\b(smoothstep|step|mix|pow|clamp)\s*\(',source):
            start=match.end();depth=1;arguments=[]
            for index in range(start,len(source)):
                char=source[index]
                if char=='(':depth+=1
                elif char==')':depth-=1
                if (char==',' and depth==1) or depth==0:
                    arguments.append(source[start:index].strip());start=index+1
                if depth==0:break
            if match[1]=='clamp' and re.match(r'[iu]vec[234]\s*\(',arguments[0]):continue
            if any(re.fullmatch(r'[+-]?\d+[uU]?',arg) for arg in arguments):
                line=source.count('\n',0,match.start())+1
                failures.append(f'{path.name}:{line}: use floating literals in {match[1]}')
    if failures:raise AssertionError('\n'.join(failures))

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--fast-math',action='store_true')
    parser.add_argument('--capture-dir',type=Path)
    args=parser.parse_args()
    check_shader_portability(ROOT/'ENDURANCE/Ressources/Shader/Meteorite')
    os.environ.setdefault('MESA_GL_VERSION_OVERRIDE','4.6')
    os.environ.setdefault('MESA_GLSL_VERSION_OVERRIDE','460')
    with tempfile.TemporaryDirectory(prefix='endurance-meteor-effects-') as tmp:
        temporary=Path(tmp);library=temporary/'effects.so'
        command=[os.environ.get('CXX','c++'),'-std=c++17','-O2','-fPIC','-DGLEW_NO_GLU','-DGLFW_INCLUDE_NONE','-pthread','-fvisibility=hidden','-ffunction-sections','-fdata-sections']
        for path in ('Tests/BiomeEffects/particle_runtime_fixture','Tests/SSAO/runtime_fixture','ANTAGONIZ/Header/Struct','ANTAGONIZ/Header/Interface','ANTAGONIZ/Header/Miscellaneous','ANTAGONIZ/Header/ProjectUser','ANTAGONIZ/Header/Rendering/Shape','ANTAGONIZ/Header/Rendering/Shader','ANTAGONIZ/Header/Rendering/Window','ThirdParty','ThirdParty/glm','ThirdParty/glfw/include'):
            command+=['-I',str(ROOT/path)]
        sources=('Tests/Meteorite/check_effects.cpp','ANTAGONIZ/Source/ProjectUser/MeteorShowerEffects.cpp','ANTAGONIZ/Source/ProjectUser/EnduranceCameraEffects.cpp','ANTAGONIZ/Source/Rendering/Shader/GraphiquePipelineManager.cpp','ANTAGONIZ/Source/Rendering/Shader/GraphiquePipeline.cpp','ANTAGONIZ/Source/Rendering/Shader/ShaderPair.cpp','ANTAGONIZ/Source/Rendering/Shader/ShaderCompilation.cpp','ANTAGONIZ/Source/Rendering/Shader/ShaderBinaryCache.cpp')
        objects=[]
        for index,path in enumerate(sources):
            target=temporary/f'{index}.o'
            flags=['-ffast-math'] if args.fast_math and index else []
            subprocess.run(command+flags+['-c',str(ROOT/path),'-o',str(target)],check=True);objects.append(str(target))
        subprocess.run([command[0],'-shared',*objects,'-l:libGLEW.so.2.2','-l:libGL.so.1','-l:libEGL.so.1','-ldl','-Wl,--gc-sections','-Wl,-z,defs','-o',str(library)],check=True)
        os.environ['ENDURANCE_SHADER_CACHE_DIR']=str(temporary/'cache')
        if args.capture_dir:
            args.capture_dir.mkdir(parents=True,exist_ok=True)
            os.environ['ENDURANCE_METEOR_EFFECT_PREVIEW']=str(args.capture_dir.resolve())
        api=C.CDLL(str(library));api.meteor_effects_validate.argtypes=[C.c_char_p];api.meteor_effects_validate.restype=C.c_int
        with AtmosphereGL() as gl:
            print(f'OpenGL {gl.version}; {gl.renderer}',flush=True)
            assert api.meteor_effects_validate(str(ROOT).encode())==1,'Native meteor effects failed'
            gl.check('meteor effects')
        if args.capture_dir:
            from PIL import Image
            for image in args.capture_dir.glob('*.ppm'):Image.open(image).save(image.with_suffix('.png'))
if __name__=='__main__':main()

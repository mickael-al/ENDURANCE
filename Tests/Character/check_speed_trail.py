#!/usr/bin/env python3
"""Exercise the production character trail in a real offscreen OpenGL context.

The C++ oracle stays strict in --fast-math mode. The optional image renders
actual 40 m/s curved-motion history through the production class and shaders.
"""
from pathlib import Path
import argparse
import ctypes as C
import math
import os
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT/'Tests/Atmosphere'))
sys.path.insert(0, str(ROOT/'Tests/BiomeEffects'))
from gl_support import AtmosphereGL, RGBA32F, shader_source
from check_particle_gpu import Fixture, floats
from check_rain_gpu import set_camera


def check_geometry(gl, api):
    points = (C.c_float*(128*16))()
    uniforms = (C.c_float*8)()
    counts = (C.c_int*3)()
    api.speed_trail_capture.argtypes = [C.POINTER(C.c_float), C.POINTER(C.c_float), C.POINTER(C.c_int)]
    api.speed_trail_capture.restype = C.c_int
    assert api.speed_trail_capture(points, uniforms, counts) > 1
    point_count, vertex_count, instances = counts
    anchor, time, settings = tuple(uniforms[:3]), uniforms[3], tuple(uniforms[4:])
    program = gl.compile([(0x8B31, shader_source(ROOT/'ENDURANCE/Ressources/Shader/Character/speed_trail.vs.glsl'))],
                         'speed trail centerline', feedback=('VS_OUT.centerPosition', 'VS_OUT.worldPosition', 'gl_Position'))
    relative_source = shader_source(ROOT/'ENDURANCE/Ressources/Shader/Character/speed_trail.vs.glsl',
                                   '#define GE_CAMERA_RELATIVE')
    relative_program = gl.compile([(0x8B31, relative_source)], 'relative speed trail centerline',
                                  feedback=('VS_OUT.centerPosition', 'VS_OUT.worldPosition', 'gl_Position'))
    gl.compile([(0x8B31, relative_source), (0x8B30, shader_source(
        ROOT/'ENDURANCE/Ressources/Shader/Character/speed_trail.fs.glsl', '#define GE_CAMERA_RELATIVE'))],
        'relative speed trail production pipeline')
    fixture = Fixture(gl)
    vao = C.c_uint()
    gl.glGenVertexArrays(1, C.byref(vao)); gl.arrays.append(vao.value)
    gl.glBindVertexArray(vao.value)
    output = gl.texture((1, 1), internal=RGBA32F, value=0.)
    fbo = C.c_uint()
    gl.glGenFramebuffers(1, C.byref(fbo)); gl.framebuffers.append(fbo.value)
    gl.glBindFramebuffer(0x8D40, fbo.value)
    gl.glFramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, output, 0)
    gl.glDrawBuffers(1, (C.c_uint*1)(0x8CE0))
    assert gl.glCheckFramebufferStatus(0x8D40) == 0x8CD5
    for name, result, parameters in (('glEnable', None, (C.c_uint,)),
                                     ('glBeginTransformFeedback', None, (C.c_uint,)),
                                     ('glEndTransformFeedback', None, ()),
                                     ('glDrawArraysInstanced', None, (C.c_uint,C.c_int,C.c_int,C.c_int))):
        gl._fn(name, result, *parameters)
    data = gl.buffer(floats(*points[:point_count*16]), 6)
    feedback = gl.buffer(vertex_count*instances*10*4)
    gl.glBindBufferBase(0x8C8E, 0, feedback)
    for pipeline in (program, relative_program):
        gl.uniform(pipeline, 'uTrailPointCount', '1i', point_count)
        gl.uniform(pipeline, 'uTrailTime', '1f', time)
        gl.uniform(pipeline, 'uTrailSettings', '4f', *settings)
        gl.uniform(pipeline, 'uEnvironmentInvResolution', '2f', 1/960, 1/600)

    def capture(eye=(0., 0., 0.), target=(0., 0., -24.), roll=0., shift=(0., 0., 0.), clock=time, program=program):
        shifted_eye = tuple(x+y for x,y in zip(eye, shift))
        shifted_target = tuple(x+y for x,y in zip(target, shift))
        set_camera(fixture, shifted_eye, target=shifted_target, roll=roll)
        gl.bind(fixture.camera, 0); gl.bind(data, 6)
        gl.uniform(program, 'uTrailAnchor', '3f', *(x+y for x,y in zip(anchor, shift)))
        if program == relative_program:
            # CPU double subtraction mirrors the production render callback.
            gl.uniform(program, 'uTrailAnchorRelative', '3f',
                       *(a+s-c for a,s,c in zip(anchor, shift, shifted_eye)))
        gl.uniform(program, 'uTrailTime', '1f', clock)
        gl.glUseProgram(program)
        gl.glEnable(0x8C89)
        gl.glBeginTransformFeedback(0x0000)
        gl.glDrawArraysInstanced(0x0000, 0, vertex_count, instances)
        gl.glEndTransformFeedback(); gl.glDisable(0x8C89)
        gl.glMemoryBarrier(gl.ALL_BARRIER_BITS)
        values = struct.unpack(f'<{vertex_count*instances*10}f', gl.read(feedback, vertex_count*instances*10*4))
        assert all(math.isfinite(v) for v in values), 'Trail geometry contains NaN/Inf'
        return [values[i:i+10] for i in range(0, len(values), 10)]

    reference = capture()
    # Freeze age/distance/history to represent the steady pattern behind a
    # constant-speed runner. Time alone must visibly change its curvature.
    later = capture(clock=time+.25)
    interior = []
    deformations = []
    for instance in range(2):  # The two main, fully visible long filaments.
        strand_indices = []
        for span in range(point_count-1):
            for step in range(4):  # One side per unique subdivision center.
                fraction = step/4
                behind = points[span*16+11]*(1-fraction)+points[(span+1)*16+11]*fraction
                if .35 < behind < settings[1]*.55:
                    strand_indices.append(instance*vertex_count+span*12+1+step*2)
        assert strand_indices, 'No visible interior vertices to check temporal motion'
        strand_changes = [tuple(later[i][j]-reference[i][j] for j in range(3)) for i in strand_indices]
        average = tuple(sum(p[j] for p in strand_changes)/len(strand_changes) for j in range(3))
        deformations.append(math.sqrt(sum(sum((p[j]-average[j])**2 for j in range(3)) for p in strand_changes)/len(strand_changes)))
        interior.extend(strand_indices)
    changes = [tuple(later[i][j]-reference[i][j] for j in range(3)) for i in interior]
    motion = math.sqrt(sum(sum(v*v for v in p) for p in changes)/len(changes))
    deformation = min(deformations)
    assert motion > .02 and deformation > .012, 'Trail curves remain fixed or only translate as a rigid shape'
    assert max(math.dist(p[:3],q[:3]) for p,q in zip(reference,later)) < .5, 'Temporal deformation is unbounded'
    assert points[(point_count-1)*16+3] == 0, 'Captured head endpoint must be newborn'
    for instance in range(instances):
        head = (instance+1)*vertex_count-1
        assert math.dist(reference[head][:3],later[head][:3]) < 1e-5, 'Animated trail origin wanders inside the head'
    later_orbit = capture(eye=(12.,8.,5.),target=(0.,0.,-24.),roll=1.2,clock=time+.25)
    assert max(math.dist(p[:3],q[:3]) for p,q in zip(later,later_orbit)) < 1e-5, 'Temporal deformation depends on camera orbit'
    period = 64*2*math.pi  # Matches the renderer's bounded animation clock.
    at_zero, at_period = capture(clock=0), capture(clock=period)
    assert max(math.dist(p[:3],q[:3]) for p,q in zip(at_zero,at_period)) < 2e-4, 'Trail clock wrapping changes the wave phase'
    negative, wrapped = capture(clock=-1/120), capture(clock=period-1/120)
    assert max(math.dist(p[:3],q[:3]) for p,q in zip(negative,wrapped)) < 2e-4, 'Trail phase is discontinuous near clock wrap'
    before_wrap, after_wrap = capture(clock=period-.001), capture(clock=.001)
    assert max(math.dist(p[:3],q[:3]) for p,q in zip(before_wrap,after_wrap)) < .01, 'Trail animation pops when its clock wraps'
    for eye, target, roll in (((0.,0.,0.), (0.,0.,-24.), 1.2),
                              ((12.,8.,5.), (0.,0.,-24.), 0.),
                              ((-24.,0.,-24.), (0.,0.,-24.), 0.),
                              ((0.,40.,-24.), (0.,0.,-24.), 0.)):
        actual = capture(eye, target, roll)
        assert max(abs(a-b) for p,q in zip(reference, actual) for a,b in zip(p[:3],q[:3])) < 1e-5, \
            'Orbit/roll moved the world-space trail centerline'
    shifted = capture(shift=(1048576., -2097152., 4194304.))
    assert max(abs(a-b) for p,q in zip(reference, shifted) for a,b in zip(p[6:],q[6:])) < 3e-4, \
        'Trail clip geometry loses precision under a large shared world translation'
    for step in (0., .005, .01):
        eye = (.25+step, -.375, .5)
        near = capture(eye=eye)
        distant = capture(eye=eye, shift=(1.e8, -1.e8, 1.e8), program=relative_program)
        assert max(abs(a-b) for p,q in zip(near, distant) for a,b in zip(p[6:],q[6:])) < 3e-4, \
            'Precise trail shifts relative to the head during subcentimeter distant-camera motion'
    # Width must be finite, nonzero and bounded even when a view faces a tangent.
    widths = [math.dist(p[:3], p[3:6]) for p in reference]
    assert max(widths) > 0 and max(widths) < 1., 'Invalid trail cross-section width'
    # Deliberately put the camera on the first span tangent, then on its center.
    a = tuple(points[i]+anchor[i] for i in range(3))
    b = tuple(points[16+i]+anchor[i] for i in range(3))
    delta = tuple(y-x for x,y in zip(a,b))
    length = math.sqrt(sum(v*v for v in delta))
    if length > 0:
        eye = tuple(x-4*v/length for x,v in zip(a,delta))
        capture(eye, b)
        capture(a, b)
    gl.glBindBufferBase(0x8C8E, 0, 0); gl.glBindFramebuffer(0x8D40, 0)
    gl.check('speed trail transform feedback')
    print('PASS trail geometry: actual curved history; world-fixed centerlines under orbit/roll; finite end-on views; local large-world precision; bounded width', flush=True)
    print('PASS precise trail: identical clip geometry at 100,000,000m origins during 5mm camera motion', flush=True)
    print(f'PASS temporal curvature: {motion:.4f} m RMS motion / {deformation:.4f} m shape change in .25s; fixed roots; continuous clock wrap', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--fast-math', action='store_true')
    parser.add_argument('--preview', type=Path)
    args = parser.parse_args()
    os.environ.setdefault('MESA_GL_VERSION_OVERRIDE', '4.6')
    os.environ.setdefault('MESA_GLSL_VERSION_OVERRIDE', '460')
    with tempfile.TemporaryDirectory(prefix='endurance-speed-trail-') as temporary:
        directory = Path(temporary)
        library = directory/'speed_trail.so'
        command = [os.environ.get('CXX', 'c++'), '-std=c++17', '-O2', '-fPIC',
                   '-DGLEW_NO_GLU', '-DGLFW_INCLUDE_NONE', '-pthread',
                   '-fvisibility=hidden', '-ffunction-sections', '-fdata-sections']
        for path in ('Tests/BiomeEffects/particle_runtime_fixture', 'Tests/SSAO/runtime_fixture',
                     'ANTAGONIZ/Header/Struct', 'ANTAGONIZ/Header/Interface',
                     'ANTAGONIZ/Header/Miscellaneous', 'ANTAGONIZ/Header/ProjectUser',
                     'ANTAGONIZ/Header/Rendering/Shape',
                     'ANTAGONIZ/Header/Rendering/Shader', 'ANTAGONIZ/Header/Rendering/Window',
                     'ThirdParty', 'ThirdParty/glm', 'ThirdParty/glfw/include'):
            command += ['-I', str(ROOT/path)]
        sources = ('Tests/Character/check_speed_trail.cpp',
                   'ANTAGONIZ/Source/ProjectUser/EnduranceSpeedTrail.cpp',
                   'ANTAGONIZ/Source/ProjectUser/EnduranceSpeedTrailHistory.cpp',
                   'ANTAGONIZ/Source/Rendering/Shader/GraphiquePipelineManager.cpp',
                   'ANTAGONIZ/Source/Rendering/Shader/GraphiquePipeline.cpp',
                   'ANTAGONIZ/Source/Rendering/Shader/ShaderPair.cpp',
                   'ANTAGONIZ/Source/Rendering/Shader/ShaderCompilation.cpp',
                   'ANTAGONIZ/Source/Rendering/Shader/ShaderBinaryCache.cpp')
        objects = []
        for index, path in enumerate(sources):
            output = directory/f'{index}.o'
            flags = ['-ffast-math'] if args.fast_math and index else []
            subprocess.run(command+flags+['-c', str(ROOT/path), '-o', str(output)], check=True)
            objects.append(str(output))
        subprocess.run([command[0], '-shared', *objects, '-l:libGLEW.so.2.2', '-l:libGL.so.1',
                        '-l:libEGL.so.1', '-ldl', '-Wl,--gc-sections', '-Wl,-z,defs',
                        '-o', str(library)], check=True)
        os.environ['ENDURANCE_SHADER_CACHE_DIR'] = str(directory/'cache')
        if args.preview:
            os.environ['ENDURANCE_SPEED_TRAIL_PREVIEW'] = str(directory/'speed_trail.ppm')
        api = C.CDLL(str(library))
        api.speed_trail_validate.argtypes = [C.c_char_p]
        api.speed_trail_validate.restype = C.c_int
        with AtmosphereGL() as gl:
            print(f'OpenGL {gl.version}; renderer: {gl.renderer}', flush=True)
            assert api.speed_trail_validate(str(ROOT).encode()) == 1, 'Native trail checks failed'
            gl.check('native speed trail')
            check_geometry(gl, api)
        if args.preview:
            from PIL import Image
            args.preview.parent.mkdir(parents=True, exist_ok=True)
            Image.open(directory/'speed_trail.ppm').save(args.preview)
            print(f'Controlled 40 m/s curved-path rendering: {args.preview}', flush=True)
            os.environ.pop('ENDURANCE_SPEED_TRAIL_PREVIEW', None)
    print('PASS production speed-trail runtime and GPU integration', flush=True)


if __name__ == '__main__':
    main()

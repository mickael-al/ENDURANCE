#!/usr/bin/env python3
"""Exercise opt-in character lighting through the real deferred GLSL on EGL.

The G-buffer retains its existing layouts. Legacy surfaces, foliage, sky and
emission must render identically when the optional lighting program is selected.
Tagged character surfaces retain local reflections and all three light/shadow
kinds across common XYZ translations up to 1000 km. Readbacks are test-only.
"""
from pathlib import Path
import math
import struct
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'Tests/Atmosphere'))
from check_screen_composition import ScreenGL, DeferredFixture, camera, maximum_error
from gl_support import RG32F, RGBA32F, R32F, TEXTURE_2D, TEXTURE_2D_ARRAY, shader_source

IDENTITY = (1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1.)
SHADOW = (.025, 0., 0., 0., 0., .025, 0., 0., 0., 0., .01, 0., 0., 0., 0., 1.)
LIGHT = (0., 0., -10.)
SIZE = (37, 29)


def programs(gl):
    vertex = shader_source(ROOT / 'Asset/Shader/forward.vs.glsl')
    return {(relative, ssao): gl.compile([(0x8B31, vertex), (0x8B30,
        shader_source(ROOT / 'Asset/Shader/forward.fs.glsl',
            f'#define SSAO_ACTIVE {ssao}\n' + ('#define GE_CAMERA_RELATIVE 1\n#define GE_RELATIVE_BINDING 6\n' if relative else '')))],
        f'deferred relative={relative} SSAO={ssao}')
        for relative in (False, True) for ssao in (0, 1)}


def surface(gl, fixture, alpha, tag=0.):
    count = math.prod(SIZE)
    for unit, values, fmt in ((0, [(-20., tag)] * count, RG32F),
                            (1, [(.12, 0., math.sqrt(1-.12**2), 1.)] * count, RGBA32F),
                            (2, [(.24, .46, .18, alpha)] * count, RGBA32F),
                            (3, [(.35, .22, .9, 1.)] * count, RGBA32F)):
        fixture.samplers[unit] = (gl.field_texture(SIZE, values, repeat=True, internal=fmt), TEXTURE_2D)


def lighting(gl, fixture, origin, kind, shadows):
    pos, _, view, inverse, projection = camera(0., 0., SIZE[0]/SIZE[1], origin)
    gl.write(fixture.camera_buffer, struct.pack('<52f', *pos, 0., *view, *inverse, *projection))
    light = bytearray(80)
    struct.pack_into('<3f', light, 0, *(a+b for a,b in zip(origin, LIGHT)))
    struct.pack_into('<3f', light, 16, 1., .9, .8)
    struct.pack_into('<3f', light, 32, 0., 0., -1.)
    struct.pack_into('<2f4i2f', light, 44, 10. if kind == 0 else 300., 150.,
                     kind, 0 if shadows else -1, -1, -1, .5, 1.)
    gl.buffer(bytes(light), 1)
    gl.buffer(struct.pack('<i4fi', 1, 0., 1., .2, 75., 0), 2)
    # The legacy shadow matrices are deliberately rounded only after adding
    # their large translation; the optional buffer retains the small matrices.
    legacy = list(SHADOW)
    legacy[12:15] = [-origin[i]*SHADOW[i*5] for i in range(3)]
    gl.buffer(b''.join(struct.pack('<20f', *legacy, 0., 0., 0., split)
                      for split in (-100., -500., -1000., -10000., -20000., -40000.)), 3)
    payload = struct.pack('<36f4I', *IDENTITY, *IDENTITY, *origin, 0., 6, 1, 0, 0)
    payload += struct.pack('<96f', *(SHADOW*6)) + struct.pack('<4f', *LIGHT, 0.)
    gl.buffer(payload, 6)


def checks(gl, programs):
    fixture = DeferredFixture(gl, SIZE, 0., 0., 'opaque', camera_position=(0., 0., 0.))
    # A blocked depth field exercises the production shadow consumers. The
    # lit/shadowed difference is asserted for each light type, not just compiled.
    depth = gl.texture((16, 16, 6), target=TEXTURE_2D_ARRAY, internal=R32F, value=.35, linear=False)
    fixture.samplers[4] = (depth, TEXTURE_2D_ARRAY)
    worst_legacy = worst_far = 0.
    for ssao in (0, 1):
        for kind in (0, 1, 2):
            lighting(gl, fixture, (123456.75, -100000.25, 987654.5), kind, True)
            # Tag 2 is the only new metadata value. Foliage and emissive/sky
            # tags remain untouched even in the optional program.
            for alpha, tag in ((1., 0.), (.5, 0.), (-.65, 0.), (1., 2.), (1., -2.)):
                surface(gl, fixture, alpha, tag)
                for atmosphere in (False, True):
                    baseline = fixture.render(programs[False, ssao], atmosphere)
                    candidate = fixture.render(programs[True, ssao], atmosphere)
                    error = maximum_error(baseline, candidate)
                    worst_legacy = max(worst_legacy, error)
                    assert error < 2e-6, ('legacy surface changed', ssao, kind, alpha, tag, error)
            shadow_states = []
            for shadows in (False, True):
                lighting(gl, fixture, (0., 0., 0.), kind, shadows)
                surface(gl, fixture, 1.)
                baseline = fixture.render(programs[False, ssao], False)
                surface(gl, fixture, 2.)
                near = fixture.render(programs[True, ssao], False)
                shadow_states.append(near)
                assert maximum_error(baseline, near) < 2e-5, ('near material changed', kind, shadows)
                for origin in ((100000.125, -150000.375, 75000.625),
                               (-1000000.125, 1000000.375, -1000000.625)):
                    lighting(gl, fixture, origin, kind, shadows)
                    far = fixture.render(programs[True, ssao], False)
                    error = maximum_error(near, far)
                    worst_far = max(worst_far, error)
                    assert error < 2e-6, ('relative material drift', ssao, kind, shadows, error)
            assert maximum_error(*shadow_states) > .01, ('shadow branch never affected lighting', ssao, kind)
    # Mixed character/legacy fragments in the same quad must not leak the
    # selected origin into neighbouring pixels or evaluate derivatives inside
    # divergent material branches.
    lighting(gl, fixture, (123456.75, -100000.25, 987654.5), 2, True)
    surface(gl, fixture, 1.)
    legacy = fixture.render(programs[False, 1], False)
    surface(gl, fixture, 2.)
    relative = fixture.render(programs[True, 1], False)
    mask = [(x//4+y//3)%2 == 0 for y in range(SIZE[1]) for x in range(SIZE[0])]
    colours = [(.24, .46, .18, 2. if selected else 1.) for selected in mask]
    fixture.samplers[2] = (gl.field_texture(SIZE, colours, repeat=True, internal=RGBA32F), TEXTURE_2D)
    mixed = fixture.render(programs[True, 1], False)
    expected = [local if selected else old for selected, local, old in zip(mask, relative, legacy)]
    assert maximum_error(mixed, expected) < 2e-6, 'Mixed material pixels changed their neighbours'
    print('PASS mixed character/legacy pixels share the unchanged deferred pass')
    print(f'PASS legacy/foliage/emission/sky pixels unchanged: max error {worst_legacy:.3g}')
    print(f'PASS directional/point/spot, shadowed/unshadowed, SSAO on/off, XYZ ±1000km: max drift {worst_far:.3g}')


if __name__ == '__main__':
    with ScreenGL() as gl:
        print(f'OpenGL {gl.version}; {gl.renderer}', flush=True)
        checks(gl, programs(gl))

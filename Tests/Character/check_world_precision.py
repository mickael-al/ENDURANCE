#!/usr/bin/env python3
"""Render the real skinned jade pipeline near the camera at Y=0 and Y=4096.

A 3.125 cm inclined quad magnifies absolute-world interpolation error without
textures, shadows, atmosphere, or postprocessing. Moving camera, character and
light together must preserve the image, including the FACETS=.4 metallic
highlight. FACETS=0 is a control; neither output may contain NaN/Inf. Uses EGL,
not the engine window. Readbacks are validation instrumentation only.
"""
from __future__ import annotations

import argparse
import ctypes as C
import json
import math
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tests/Atmosphere"))
from gl_support import AtmosphereGL, RGBA32F, TEXTURE_CUBE_MAP, TEXTURE_2D_ARRAY, shader_source

SIZE = 192
EXTENT = 1.0 / 64.0
IDENTITY = (1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1.)


def translation(y):
    matrix = list(IDENTITY)
    matrix[13] = y
    return tuple(matrix)


def normalized(vector):
    length = math.sqrt(sum(value * value for value in vector))
    return tuple(value / length for value in vector)


def image_difference(first, second):
    # Exclude the outer raster edge; this test measures material precision.
    values = [(first[index + channel], second[index + channel])
              for y in range(2, SIZE - 2) for x in range(2, SIZE - 2)
              for index in ((y * SIZE + x) * 4,) for channel in range(3)]
    peak = max(max(abs(a), abs(b)) for a, b in values)
    errors = [abs(a - b) for a, b in values]
    return {"maximum": max(errors), "mean": sum(errors) / len(errors),
            "relative_maximum": max(errors) / max(peak, 1.0), "peak": peak}


class QuadFixture:
    def __init__(self, gl):
        self.gl = gl
        gl._fn("glGetAttribLocation", C.c_int, C.c_uint, C.c_char_p)
        gl._fn("glEnableVertexAttribArray", None, C.c_uint)
        gl._fn("glVertexAttribPointer", None, C.c_uint, C.c_int, C.c_uint,
               C.c_ubyte, C.c_int, C.c_void_p)
        self.camera = gl.buffer(208, 0)
        self.object = gl.buffer(80, 1)
        # StructUBM's std430 array stride is 64 bytes. Fully metallic, .24 rough.
        gl.buffer(struct.pack("<16f", 1., 1., 1., 1., 0., 0., 1., 1.,
                              1., .24, 0., 1., 0., 0., 0., 0.), 2)
        gl.buffer(struct.pack("<iffffI8x", 1, 0., 2.2, 0., 60., 1), 3)
        self.light = gl.buffer(80, 4)
        gl.buffer(80, 5)
        gl.buffer(struct.pack("<16f", *IDENTITY), 6)
        gl.buffer(struct.pack("<I", 0), 7)

        normal = normalized((-.2, -.15, 1.))
        tangent = normalized((1., 0., .2))
        corners = ((-1, -1), (1, -1), (1, 1), (-1, -1), (1, 1), (-1, 1))
        vertices = b""
        for sx, sy in corners:
            x, y = sx * EXTENT, sy * EXTENT
            # Packed a_Color carries bone IDs + UNORM16 weights, not RGB.
            vertices += struct.pack("<9fIII2f", x, y, -.125 + .35 * x + .25 * y,
                                    *normal, *tangent, 0, 0xFFFF, 0, .5, .5)
        self.vertices = gl.buffer(vertices)

        white = gl.texture((1, 1), internal=RGBA32F, value=(1., 1., 1., 1.))
        skin = gl.texture((1, 1), internal=RGBA32F, value=(.55, .72, .42, 1.))
        flat_normal = gl.texture((1, 1), internal=RGBA32F, value=(.5, .5, 1., 1.))
        black = gl.texture((1, 1), internal=RGBA32F, value=(0., 0., 0., 1.))
        black_cube = gl.texture((1, 1), target=TEXTURE_CUBE_MAP, internal=RGBA32F,
                                value=(0., 0., 0., 1.))
        depth = gl.texture((1, 1, 1), target=TEXTURE_2D_ARRAY, internal=RGBA32F,
                           value=(1., 1., 1., 1.))
        for unit, texture in ((0, skin), (1, flat_normal), (2, white),
                              (3, white), (4, white), (8, black)):
            gl.sampler(unit, texture)
        gl.sampler(5, depth, TEXTURE_2D_ARRAY)
        gl.sampler(6, black_cube, TEXTURE_CUBE_MAP)
        gl.sampler(7, black_cube, TEXTURE_CUBE_MAP)
        # Texture allocation must not replace a live material sampler.
        gl.glActiveTexture(0x84C0 + 15)
        self.output = gl.texture((SIZE, SIZE), internal=RGBA32F,
                                 value=(float("nan"),) * 4, linear=False)
        framebuffer, array = C.c_uint(), C.c_uint()
        gl.glGenFramebuffers(1, C.byref(framebuffer))
        gl.framebuffers.append(framebuffer.value)
        gl.glGenVertexArrays(1, C.byref(array))
        gl.arrays.append(array.value)
        self.framebuffer, self.array = framebuffer.value, array.value
        gl.glBindFramebuffer(0x8D40, self.framebuffer)
        gl.glFramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, self.output, 0)
        gl.glDrawBuffers(1, (C.c_uint * 1)(0x8CE0))
        assert gl.glCheckFramebufferStatus(0x8D40) == 0x8CD5

    def render(self, program, altitude):
        gl = self.gl
        # Camera orientation and light direction stay fixed; only world origin
        # changes. Orthographic coverage is identical at both exact endpoints.
        projection = (1. / EXTENT, 0., 0., 0., 0., 1. / EXTENT, 0., 0.,
                      0., 0., -2. / .99, 0., 0., 0., -1.01 / .99, 1.)
        gl.write(self.camera, struct.pack("<52f", 0., altitude, 0., 0.,
                                         *translation(-altitude), *translation(altitude), *projection))
        gl.write(self.object, struct.pack("<16f4i", *translation(altitude), 0, 0, 0, 0))
        light = bytearray(80)
        struct.pack_into("<3f", light, 0, 0., altitude, 0.)
        struct.pack_into("<3f", light, 16, 1., 1., 1.)
        struct.pack_into("<3f", light, 32, *normalized((.48, .35, -.8)))
        # Directional light, shadowID=-1: no shadow or depth-texture contribution.
        struct.pack_into("<ffiiiiff", light, 44, 10., 45., 0, -1, -1, -1, 0., 0.)
        gl.write(self.light, bytes(light))
        gl.uniform(program, "uAtmosphereActive", "1i", 0)
        gl.uniform(program, "uAtmosphereIblActive", "1i", 0)
        gl.uniform(program, "offsetUbo", "1i", 0)
        gl.glBindFramebuffer(0x8D40, self.framebuffer)
        gl.glBindVertexArray(self.array)
        gl.glBindBuffer(0x8892, self.vertices)
        offset = 0
        for name, count in (("a_Position", 3), ("a_Normal", 3), ("a_Tangents", 3),
                            ("a_Color", 3), ("a_TexCoords", 2)):
            location = gl.glGetAttribLocation(program, name.encode())
            if location >= 0:
                gl.glEnableVertexAttribArray(location)
                gl.glVertexAttribPointer(location, count, 0x1406, False, 56, C.c_void_p(offset))
            offset += count * 4
        gl.glViewport(0, 0, SIZE, SIZE)
        for capability in (0x0B71, 0x0BE2, 0x0B44):
            gl.glDisable(capability)
        gl.glUseProgram(program)
        gl.glDrawArrays(0x0004, 0, 6)
        gl.glBindFramebuffer(0x8D40, 0)
        gl.check("real skinned jade world precision draw")
        pixels = gl.texels(self.output, (SIZE, SIZE))
        assert all(math.isfinite(value) for value in pixels), "nonfinite or unwritten jade pixel"
        assert all(pixels[i] == 1. for i in range(3, len(pixels), 4)), "quad must be opaque"
        return pixels


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--shader-dir", type=Path, default=ROOT / "Asset/Shader")
    parser.add_argument("--diagnose", action="store_true", help="Report errors without asserting invariance")
    options = parser.parse_args()
    with AtmosphereGL() as gl:
        print(f"OpenGL {gl.version}; renderer: {gl.renderer}", flush=True)
        vertex = shader_source(options.shader_dir / "forward_transparency_skinned.vs.glsl")
        fixture = QuadFixture(gl)
        images, differences = {}, {}
        for facets in (0., .4):
            fragment = shader_source(options.shader_dir / "Character/jade.fs.glsl",
                                     f"#define GE_CHARACTER_FACETS {facets}")
            program = gl.compile([(0x8B31, vertex), (0x8B30, fragment)], f"jade world precision facets={facets}")
            images[facets] = [fixture.render(program, altitude) for altitude in (0., 4096.)]
            differences[str(facets)] = image_difference(*images[facets])
        response = image_difference(images[0.][0], images[.4][0])
        print(json.dumps({"origin_vs_4096m": differences, "facets_response_at_origin": response}, indent=2), flush=True)
        assert response["mean"] > .001 and response["peak"] > .01, "fixture must exercise a real FACETS highlight"
        if not options.diagnose:
            for facets, difference in differences.items():
                assert difference["relative_maximum"] < 2e-4, ("world translation changed jade shading", facets, difference)
            print("PASS real skinned jade: finite pixels and invariant FACETS=0/.4 highlights at Y=0/4096m", flush=True)


if __name__ == "__main__":
    main()

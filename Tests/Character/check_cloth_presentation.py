#!/usr/bin/env python3
"""Execute the production cloth vertex/shadow shaders with delayed CPU data.

Transform feedback observes actual shader positions and tangent frames. Expected
positions are independent rigid transforms, without copying the shader code.
"""
import ctypes as C
import math
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tests/Atmosphere"))
from gl_support import AtmosphereGL, shader_source

IDENTITY = (1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1.)
SOURCE = (1.5, 0., 0., 0., 0., 1.5, 0., 0., 0., 0., 1.5, 0., -3., 4., 1., 1.)
# Quarter-turn around Z, scale 2, then translation (8,-1,2).
CURRENT = (0., 2., 0., 0., -2., 0., 0., 0., 0., 0., 2., 0., 8., -1., 2., 1.)
BONE = (*IDENTITY[:12], .3, .4, 0., 1.)
PINS = (0., .25, .75, 1., .9999)


def close(actual, expected, message, tolerance=3e-5):
    assert all(math.isfinite(v) for v in actual), (message, "nonfinite", actual)
    assert max(abs(a-b) for a, b in zip(actual, expected)) < tolerance, (message, actual, expected)


def main():
    with AtmosphereGL() as gl:
        print(f"OpenGL {gl.version}; renderer: {gl.renderer}", flush=True)
        for name, signature in {
            "glEnable": (None, C.c_uint),
            "glEnableVertexAttribArray": (None, C.c_uint),
            "glVertexAttribPointer": (None, C.c_uint, C.c_int, C.c_uint, C.c_ubyte, C.c_int, C.c_void_p),
            "glBeginTransformFeedback": (None, C.c_uint),
            "glEndTransformFeedback": (None,),
        }.items():
            gl._fn(name, *signature)
        vertex = gl.compile([(0x8B31, shader_source(ROOT / "Asset/Shader/opaque_cloth.vs.glsl"))],
                            "actual cloth presentation", ("gl_Position", "WorldPos", "TBN"))
        shadow = gl.compile([(0x8B31, shader_source(ROOT / "Asset/Shader/opaque_cloth_shadow.vs.glsl"))],
                            "actual cloth shadow presentation", ("gl_Position",))
        relative_vertex = gl.compile([(0x8B31, shader_source(ROOT / "Asset/Shader/opaque_cloth.vs.glsl",
            "#define GE_CAMERA_RELATIVE"))], "relative cloth presentation", ("gl_Position", "WorldPos", "TBN"))
        relative_shadow = gl.compile([(0x8B31, shader_source(ROOT / "Asset/Shader/opaque_cloth_shadow.vs.glsl",
            "#define GE_CAMERA_RELATIVE"))], "relative cloth shadow presentation", ("gl_Position",))
        camera = gl.buffer(struct.pack("<52f", 0., 0., 0., 0., *IDENTITY, *IDENTITY, *IDENTITY), 0)
        shadow_camera = gl.buffer(struct.pack("<20f", *IDENTITY, 0., 0., 0., 0.))
        object_buffer = gl.buffer(struct.pack("<16fi12x", *CURRENT, 0), 1)
        gl.buffer(struct.pack("<16f", 1., 1., 1., 1., 0., 0., 1., 1., *([0.] * 8)), 2)
        gl.buffer(struct.pack("<32f", *IDENTITY, *BONE), 4)
        gl.buffer(struct.pack("<I", 0), 5)
        cloth_buffer = gl.buffer(80 + len(PINS) * 64, 6)
        relative_buffer = gl.buffer(160 + 64, 7)
        # Authored vertex (.2,.5,-.1), normal +Y, tangent +X. All four bone
        # indices point at bone1, with normalized full weight in the first slot.
        data = b"".join(struct.pack("<9f3I2f", .2, .5, -.1, 0., 1., 0., 1., 0., 0.,
                                    0x01010101, 65535, 0, .5, .5) for _ in PINS)
        vao = C.c_uint()
        gl.glGenVertexArrays(1, C.byref(vao)); gl.arrays.append(vao.value)
        gl.glBindVertexArray(vao.value)
        # A surfaceless EGL context has no complete default framebuffer, even
        # when rasterization is discarded for transform feedback.
        texture = gl.texture((1, 1), value=0.)
        framebuffer = C.c_uint()
        gl.glGenFramebuffers(1, C.byref(framebuffer)); gl.framebuffers.append(framebuffer.value)
        gl.glBindFramebuffer(0x8D40, framebuffer.value)
        gl.glFramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, texture, 0)
        gl.glDrawBuffers(1, (C.c_uint * 1)(0x8CE0))
        assert gl.glCheckFramebufferStatus(0x8D40) == 0x8CD5
        vbo = gl.buffer(data)
        gl.glBindBuffer(0x8892, vbo)
        for location, count, offset in ((0, 3, 0), (1, 3, 12), (2, 3, 24), (3, 3, 36), (4, 2, 48)):
            gl.glEnableVertexAttribArray(location)
            gl.glVertexAttribPointer(location, count, 0x1406, False, 56, C.c_void_p(offset))
        captured = gl.buffer(len(PINS) * 16 * 4)

        def draw(program, stride):
            gl.bind(camera if program in (vertex, relative_vertex) else shadow_camera, 0)
            gl.glUseProgram(program)
            gl.uniform(program, "offsetUbo", "1i", 0)
            gl.uniform(program, "offsetShadow", "1i", 0)
            gl.glBindBufferBase(0x8C8E, 0, captured)
            gl.glEnable(0x8C89)
            gl.glBeginTransformFeedback(0x0000)
            gl.glDrawArrays(0x0000, 0, len(PINS))
            gl.glEndTransformFeedback()
            gl.glDisable(0x8C89)
            gl.check("cloth transform feedback draw")
            gl.glMemoryBarrier(gl.ALL_BARRIER_BITS)
            values = struct.unpack("<" + str(len(PINS) * stride) + "f", gl.read(captured, len(PINS) * stride * 4))
            return [values[i * stride:(i + 1) * stride] for i in range(len(PINS))]

        def check(age, velocity, predicted_delta, label, actor_local=False, origin=None):
            source = list(CURRENT if actor_local else SOURCE)
            if origin is not None:
                assert actor_local
                absolute_model = list(CURRENT)
                for axis in range(3):
                    source[12 + axis] += origin[axis]
                    absolute_model[12 + axis] += origin[axis]
                gl.write(object_buffer, struct.pack("<16fi12x", *absolute_model, 0))
                gl.write(relative_buffer, struct.pack("<36f4I16f", *CURRENT, *CURRENT,
                    *origin, 0., 1, 0, 0, 0, *IDENTITY))
            payload = struct.pack("<20f", *source, age, 300., float(actor_local), 0.)
            for pin in PINS:
                payload += struct.pack("<16f", .1, .2, -.3, 1., 0., 0., 1., pin,
                                       1., 0., 0., 1., *velocity, 0.)
            gl.write(cloth_buffer, payload)
            results, shadows = (draw(relative_vertex, 16), draw(relative_shadow, 4)) if origin is not None \
                else (draw(vertex, 16), draw(shadow, 4))
            # Local accessories follow the current root: CURRENT*(.1,.2,-.3).
            origin = (7.6, -.8, 1.4) if actor_local else (-2.85, 4.3, .55)
            physical = tuple(a+b for a, b in zip(origin, predicted_delta))
            skin = (6.2, 0., 1.8)
            for i, pin in enumerate(PINS):
                weight = 1. if pin >= .9999 else pin
                expected = tuple(a * (1-weight) + b * weight for a, b in zip(physical, skin))
                close(results[i][:4], (*expected, 1.), f"{label} clip pin={pin}")
                close(results[i][4:7], expected, f"{label} world pin={pin}")
                close(shadows[i], results[i][:4], f"{label} shadow silhouette pin={pin}")
                frame = results[i][7:]
                for start in (0, 3, 6):
                    close((sum(x*x for x in frame[start:start+3]),), (1.,), f"{label} unit tangent frame")
                close((sum(a*b for a, b in zip(frame[:3], frame[6:9])),), (0.,), f"{label} orthogonal tangent frame")
            print("PASS " + label, flush=True)

        check(0., (0., 0., 0.), (0., 0., 0.), "stationary free cloth retains old world; current moving/rotated pins exact; partial mask continuous")
        check(1./60, (110., 0., 0.), (110./60, 0., 0.), "110m/s prediction uses physical velocity; hard pins do not overshoot current skeleton")
        check(9., (10000., 0., 0.), (10., 0., 0.), "prediction age and velocity are bounded under extreme delayed input")
        check(float("nan"), (float("nan"), 0., 0.), (0., 0., 0.), "malformed prediction data cannot create NaN geometry")
        check(0., (0., 0., 0.), (0., 0., 0.), "actor-local free belt follows current rotated root with unchanged CPU geometry", True)
        check(1./60, (0., 3., 0.), (-.1, 0., 0.), "actor-local velocity rotates and scales once; belt and shadow agree", True)
        for origin in ((0., 0., 0.), (1.e8, -1.e8, 1.e8)):
            check(1./60, (0., 3., 0.), (-.1, 0., 0.),
                  f"relative actor-local belt and shadows preserve submeter positions at origin {origin}", True, origin)
        gl.check("cloth snapshot/current-pose presentation and shadow agreement")


if __name__ == "__main__":
    main()

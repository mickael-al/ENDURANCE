#!/usr/bin/env python3
"""Actual footstep GLSL: finite one-shot billows, growth, depth and world precision."""
from __future__ import annotations
import argparse
import ctypes as C
import math
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tests/Atmosphere"))
from gl_support import AtmosphereGL, shader_source, RGBA32F, RG32F

SIZE = 256
IDENTITY = (1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1.)


def translated(y):
    result = list(IDENTITY)
    result[13] = y
    return result


def settings(age, *, altitude=0., opacity=.45, life=2., billows=80, grains=40,
             normal=(0., 1., 0.), initial_radius=.05, radius=.56, size_scale=2.,
             surface=(0., 0., 0.)):
    return struct.pack("<24f4I", 0., altitude, -2., age, *normal, life,
                       .5, 0., .1, opacity, *surface, .35, .52, .38, .24, .3,
                       initial_radius, radius, 1., size_scale, 741, billows, grains, 80)


class Fixture:
    def __init__(self, gl, program):
        self.gl, self.program = gl, program
        self.camera = gl.buffer(208, 0)
        self.settings = gl.buffer(settings(-1), 6)
        # One group; records unused, the VS consumes its compact settings only.
        self.instances = gl.buffer(struct.pack("<5I", 1, 0, 28, 28, 120), 7)
        self.depth = gl.texture((SIZE, SIZE), internal=RG32F, value=(-20., 0.), linear=False)
        gl.sampler(0, self.depth)
        gl.glActiveTexture(0x84C0 + 15)
        self.output = gl.texture((SIZE, SIZE), internal=RGBA32F, value=(0., 0., 0., 0.))
        gl._fn("glDrawArraysInstanced", None, C.c_uint, C.c_int, C.c_int, C.c_int)
        gl._fn("glClearColor", None, C.c_float, C.c_float, C.c_float, C.c_float)
        gl._fn("glClear", None, C.c_uint)
        gl._fn("glEnable", None, C.c_uint)
        gl._fn("glBlendFuncSeparate", None, C.c_uint, C.c_uint, C.c_uint, C.c_uint)
        gl._fn("glUniform2ui", None, C.c_int, C.c_uint, C.c_uint)
        gl.uniform(program, "uAtmosphereActive", "1i", 0)
        gl.uniform(program, "uFootstepInvResolution", "2f", 1 / SIZE, 1 / SIZE)
        gl.uniform(program, "u_count", "2ui", 120, 0)
        # Allocate a framebuffer/VAO through the existing test helper.
        self.render(-1)
        gl.fullscreen(program, SIZE, SIZE, [self.output])

    def render(self, age, *, altitude=0., depth=20., sky=False, fov=55., **kwargs):
        gl = self.gl
        f = 1 / math.tan(math.radians(fov) / 2)
        projection = (f, 0., 0., 0., 0., f, 0., 0., 0., 0., -1.002002, -1., 0., 0., -.2002002, 0.)
        gl.write(self.camera, struct.pack("<52f", 0., altitude, 0., 0.,
                                        *translated(-altitude), *translated(altitude), *projection))
        gl.write(self.settings, settings(age, altitude=altitude, **kwargs))
        gl.glActiveTexture(0x84C0 + 15)
        gl.glBindTexture(0x0DE1, self.depth)
        pixels = struct.pack("<2f", -depth, -2. if sky else 0.) * (SIZE * SIZE)
        gl.glTexImage2D(0x0DE1, 0, RG32F, SIZE, SIZE, 0, 0x8227, 0x1406, C.c_char_p(pixels))
        gl.sampler(0, self.depth)
        if not gl.framebuffers:
            return None
        gl.glBindFramebuffer(0x8D40, gl.framebuffers[-1])
        gl.glBindVertexArray(gl.arrays[-1])
        gl.glUseProgram(self.program)
        gl.glViewport(0, 0, SIZE, SIZE)
        gl.glDisable(0x0B71); gl.glDisable(0x0B44)
        gl.glClearColor(0, 0, 0, 0); gl.glClear(0x4000)
        gl.glEnable(0x0BE2)
        gl.glBlendFuncSeparate(0x0302, 0x0303, 1, 0x0303)
        gl.glDrawArraysInstanced(0x0004, 0, 360, 1)
        gl.glDisable(0x0BE2)
        gl.glBindFramebuffer(0x8D40, 0)
        gl.check("analytic footstep draw")
        image = gl.texels(self.output, (SIZE, SIZE))
        assert all(math.isfinite(x) for x in image), "Footstep shader produced NaN/Inf"
        return image


def alpha_mass(image):
    return sum(image[3::4])


def spread(image):
    weights = image[3::4]
    total = sum(weights)
    if not total:
        return 0.
    x = sum((i % SIZE) * a for i, a in enumerate(weights)) / total
    y = sum((i // SIZE) * a for i, a in enumerate(weights)) / total
    return sum(((i % SIZE - x) ** 2 + (i // SIZE - y) ** 2) * a
               for i, a in enumerate(weights)) / total


def save_snapshots(directory, images):
    from PIL import Image, ImageDraw
    directory.mkdir(parents=True, exist_ok=True)
    sheet = Image.new("RGB", (SIZE * len(images), SIZE + 26), (34, 37, 39))
    draw = ImageDraw.Draw(sheet)
    for index, (label, values) in enumerate(images):
        rgb = bytearray()
        for start in range(0, len(values), 4):
            alpha = values[start + 3]
            for channel in range(3):
                color = values[start + channel] + (.12, .13, .14)[channel] * (1 - alpha)
                rgb.append(round(255 * max(0., min(1., color)) ** (1 / 2.2)))
        sheet.paste(Image.frombytes("RGB", (SIZE, SIZE), bytes(rgb)), (index * SIZE, 0))
        draw.text((index * SIZE + 8, SIZE + 5), label, fill=(235, 235, 235))
    path = directory / "footstep-lifecycle.png"
    sheet.save(path)
    print(path, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--snapshots", type=Path)
    options = parser.parse_args()
    with AtmosphereGL() as gl:
        print(gl.version, gl.renderer, flush=True)
        root = ROOT / "Asset/Shader/Character"
        program = gl.compile([(0x8B31, shader_source(root / "footstep.vs.glsl")),
                              (0x8B30, shader_source(root / "footstep.fs.glsl"))], "footstep pixels")
        gl.compute(root / "footstep_noop.C.glsl")
        fixture = Fixture(gl, program)
        initial, middle, late = (fixture.render(age) for age in (0., .5, 1.96))
        assert alpha_mass(initial) > .1, "Birth impact must be visible on its first draw"
        assert spread(middle) > spread(initial) * 4, "Billows failed to expand"
        # Ten times as many overlapping billows retain more total opacity;
        # the full cloud approaches zero at 98% of its lifetime.
        assert max(late[3::4]) < max(middle[3::4]) * .2, "Late billows did not dissipate"
        single_middle = fixture.render(.5, billows=1, grains=0)
        single_late = fixture.render(1.84, billows=1, grains=0)
        assert max(single_late[3::4]) < max(single_middle[3::4]) * .2, "Individual billow fade changed"
        for age in (-1., 2., 4., 30001.):
            assert alpha_mass(fixture.render(age)) == 0, "One-shot burst recycled after expiry"
        assert alpha_mass(fixture.render(.5, opacity=0)) == 0
        assert alpha_mass(fixture.render(.5, radius=0)) == 0
        assert alpha_mass(fixture.render(.5, billows=0, grains=0)) == 0
        assert alpha_mass(fixture.render(.71, billows=0)) == 0, "Impact grains outlived their short stage"
        assert alpha_mass(fixture.render(.5, depth=1.)) == 0, "Opaque foreground failed to hide dust"
        assert fixture.render(.5, depth=0., sky=True) == middle, "Sky marker incorrectly softened particles"
        full = fixture.render(0., normal=(0., 0., 1.), billows=1, grains=0)
        soft = fixture.render(0., normal=(0., 0., 1.), billows=1, grains=0, depth=2.028)
        ratio = alpha_mass(soft) / alpha_mass(full)
        assert .499 < ratio < .501, ("Soft contact does not use an8cm depth band", ratio)
        shifted = fixture.render(.5, altitude=4096.)
        assert max(abs(a - b) for a, b in zip(middle, shifted)) < 1e-6, "World origin changed near-camera billows"
        # GPU count ranges must use the expanded billow/grain partition (80),
        # rather than silently dropping particles after the old 8+4 layout.
        for kind in ("billows", "grains"):
            counts = {"billows": 0, "grains": 0}
            counts[kind] = 8 if kind == "billows" else 4
            old_count = fixture.render(0., opacity=.05, **counts)
            counts[kind] *= 10
            more = fixture.render(0., opacity=.05, **counts)
            assert alpha_mass(more) > 3 * alpha_mass(old_count), ("Expanded particle IDs were discarded", kind)

        # Isolated particles keep the same random seed and opacity. Twice the
        # physical radius covers four times the screen area; check small grains
        # at the minimum clamp, unclamped grains, and the maximum clamp.
        for initial_radius, fov in ((.001, 5.), (.03, 5.), (.18, 55.)):
            small = fixture.render(0., normal=(0., 0., 1.), billows=0, grains=1,
                                   initial_radius=initial_radius, size_scale=1., fov=fov)
            large = fixture.render(0., normal=(0., 0., 1.), billows=0, grains=1,
                                   initial_radius=initial_radius * 2, size_scale=2., fov=fov)
            ratio = alpha_mass(large) / alpha_mass(small)
            assert 3.6 < ratio < 4.4, ("Grain radius did not double through its clamp", initial_radius, ratio)
        small = fixture.render(0., normal=(0., 0., 1.), billows=1, grains=0,
                               initial_radius=.025, size_scale=1., fov=15.)
        large = fixture.render(0., normal=(0., 0., 1.), billows=1, grains=0,
                               initial_radius=.05, size_scale=2., fov=15.)
        ratio = alpha_mass(large) / alpha_mass(small)
        assert 3.6 < ratio < 4.4, ("Billow radius did not double", ratio)
        if options.snapshots:
            save_snapshots(options.snapshots, [("Impact /0s", initial), ("Expansion /.5s", middle),
                                               ("Dissipation /1.96s", late), ("Expired /2s", fixture.render(2.))])
        print("PASS real footstep GPU: expanded 80+40 particle IDs, doubled billow/grain radii including clamps, first-draw impact, expansion/fade, no recycling, depth/sky, finite pixels, Y4096 invariance", flush=True)


if __name__ == "__main__":
    main()

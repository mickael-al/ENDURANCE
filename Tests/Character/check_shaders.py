#!/usr/bin/env python3
"""Link character pipelines and exercise their actual fragment shaders on EGL.

This is a correctness test on the available driver, not a GPU timing benchmark.
"""
from pathlib import Path
import argparse
import ctypes as C
import json
import math
import struct
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tests/Atmosphere"))
from gl_support import AtmosphereGL, RGBA32F, TEXTURE_CUBE_MAP, TEXTURE_2D_ARRAY, shader_source

SHADERS = ROOT / "Asset/Shader"
VERTEX = """#version 450
layout(location=0) out vec2 uv;
layout(location=1) out vec3 color;
layout(location=2) out vec3 position;
layout(location=3) out mat3 basis;
layout(location=6) flat out int material;
layout(location=7) out vec3 viewPosition;
void main() {
    vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2);
    uv=p; color=vec3(1); position=vec3(p*2-1,0); viewPosition=position-vec3(0,0,2); basis=mat3(1); material=0;
    gl_Position=vec4(p*2-1,0,1);
}
"""
IDENTITY = (1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1.)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--shader-dir", type=Path, default=SHADERS)
    parser.add_argument("--diagnose", action="store_true", help="Record material/interface regressions without asserting their correction")
    parser.add_argument("--report", type=Path)
    options = parser.parse_args()
    shaders = options.shader_dir.resolve()
    observations = {"shader_directory": str(shaders), "attributes": {}, "pixels": {}, "checks": {}}
    def check(name, condition):
        observations["checks"][name] = bool(condition)
        if not options.diagnose:
            assert condition, name
    with AtmosphereGL() as gl:
        print(f"OpenGL {gl.version}; renderer: {gl.renderer}", flush=True)
        gl._fn("glGetAttribLocation", C.c_int, C.c_uint, C.c_char_p)
        for fragment, vertex, defines in (
            ("Character/jade", "forward_transparency_skinned", ""),
            ("Character/jade", "forward_transparency_skinned",
             "#define GE_CHARACTER_SCATTER 0.0\n#define GE_CHARACTER_FACETS 0.0"),
            ("Character/fabric", "opaque_skinned", ""),
            ("Character/fabric", "opaque_cloth", ""),
            ("shadow", "opaque_skinned_shadow", ""),
            ("shadow", "opaque_cloth_shadow", ""),
            ("Character/jade", "forward_transparency_skinned",
             "#define GE_CAMERA_RELATIVE\n#define GE_RELATIVE_BINDING 9"),
            ("Character/fabric", "opaque_skinned", "#define GE_CAMERA_RELATIVE"),
            ("Character/fabric", "opaque_cloth", "#define GE_CAMERA_RELATIVE"),
            ("shadow", "opaque_skinned_shadow", "#define GE_CAMERA_RELATIVE"),
            ("shadow", "opaque_cloth_shadow", "#define GE_CAMERA_RELATIVE"),
        ):
            linked = gl.compile([(0x8B31, shader_source(shaders / (vertex + ".vs.glsl"), defines)),
                        (0x8B30, shader_source(shaders / (fragment + ".fs.glsl"), defines))],
                       f"{fragment}/{vertex}")
            if not defines and vertex in ("forward_transparency_skinned", "opaque_skinned_shadow"):
                attributes = {name: gl.glGetAttribLocation(linked, name.encode()) for name in
                    ("a_Position", "a_Normal", "a_Tangents", "a_Color", "a_TexCoords")}
                observations["attributes"][vertex] = attributes
                check(vertex + "_shared_vao_locations", all(location in (-1, index)
                    for index, location in enumerate(attributes.values())))
            variant = " camera relative" if "GE_CAMERA_RELATIVE" in defines else ""
            print(f"PASS production link {fragment}/{vertex}{variant}", flush=True)

        jade = gl.compile([(0x8B31, VERTEX), (0x8B30, shader_source(shaders / "Character/jade.fs.glsl"))], "jade pixels")
        relative_vertex = VERTEX.replace("viewPosition=position-vec3(0,0,2);",
            "viewPosition=position-vec3(0,0,2); position=viewPosition;")
        relative_jade = gl.compile([(0x8B31, relative_vertex),
            (0x8B30, shader_source(shaders / "Character/jade.fs.glsl",
                "#define GE_CAMERA_RELATIVE\n#define GE_RELATIVE_BINDING 9"))], "relative jade pixels")
        fabric = gl.compile([(0x8B31, VERTEX), (0x8B30, shader_source(shaders / "Character/fabric.fs.glsl"))], "fabric pixels")
        relative_fabric = gl.compile([(0x8B31, VERTEX),
            (0x8B30, shader_source(shaders / "Character/fabric.fs.glsl", "#define GE_CAMERA_RELATIVE"))],
            "relative fabric pixels")
        fabric_back = gl.compile([(0x8B31, VERTEX.replace("gl_Position=vec4(p*2-1,0,1)",
            "gl_Position=vec4((p*2-1).yx,0,1)")),
            (0x8B30, shader_source(shaders / "Character/fabric.fs.glsl"))], "fabric backface pixels")
        tilted_vertex = VERTEX.replace("basis=mat3(1)", "basis=mat3(vec3(.8,0,-.6),vec3(0,1,0),vec3(.6,0,.8))")
        facets = {factor: gl.compile([(0x8B31, tilted_vertex),
            (0x8B30, shader_source(shaders / "Character/jade.fs.glsl", f"#define GE_CHARACTER_FACETS {factor}"))],
            f"jade facets {factor}") for factor in (0.0, 0.4, 0.8)}
        scatter = {factor: gl.compile([(0x8B31, VERTEX),
            (0x8B30, shader_source(shaders / "Character/jade.fs.glsl", f"#define GE_CHARACTER_SCATTER {factor}"))],
            f"jade scatter {factor}") for factor in (0.0, 0.9)}
        degenerate = gl.compile([(0x8B31, VERTEX.replace("basis=mat3(1)", "basis=mat3(0)")),
            (0x8B30, shader_source(shaders / "Character/jade.fs.glsl"))], "jade degenerate basis")
        nan_vertex = VERTEX.replace("basis=mat3(1)",
            "basis=mat3(vec3(uintBitsToFloat(0x7fc00000u)),vec3(uintBitsToFloat(0x7fc00000u)),vec3(0,0,1))")
        nan_basis = gl.compile([(0x8B31, nan_vertex),
            (0x8B30, shader_source(shaders / "Character/jade.fs.glsl"))], "jade NaN tangent basis")
        grazing_vertex = VERTEX.replace("basis=mat3(1)",
            "basis=mat3(vec3(.2,0,-.9797959),vec3(0,1,0),vec3(.9797959,0,.2))")
        grazing_ibl = gl.compile([(0x8B31, grazing_vertex),
            (0x8B30, shader_source(shaders / "Character/jade.fs.glsl", "#define GE_CHARACTER_FACETS 0.0"))], "jade grazing IBL")
        gl.buffer(struct.pack("<52f", 0., 0., 2., 0., *IDENTITY, *IDENTITY, *IDENTITY), 0)
        material_buffer = gl.buffer(64, 2)
        misc_buffer = gl.buffer(32, 3)
        light_buffer = gl.buffer(80, 4)
        gl.buffer(80 * 6, 5)
        white = gl.texture((1, 1), value=(1., 1., 1., 1.))
        black = gl.texture((1, 1), value=(0., 0., 0., 1.))
        skin = gl.texture((1, 1), internal=RGBA32F, value=(0.55, 0.72, 0.42, 1.))
        invisible = gl.texture((1, 1), value=(1., 1., 1., 0.1))
        normal = gl.texture((1, 1), value=(0.5, 0.5, 1., 1.))
        black_cube = gl.texture((1, 1), target=TEXTURE_CUBE_MAP, value=(0., 0., 0., 1.))
        diffuse_cube = gl.texture((1, 1), target=TEXTURE_CUBE_MAP, value=(.2, .2, .2, 1.))
        specular_cube = gl.texture((1, 1), target=TEXTURE_CUBE_MAP, internal=RGBA32F, value=(.3, .3, .3, 1.))
        depth = gl.texture((1, 1, 6), target=TEXTURE_2D_ARRAY, value=(1., 1., 1., 1.))
        brdf = gl.texture((1, 1), value=(0., 0., 0., 1.))
        known_brdf = gl.texture((1, 1), internal=RGBA32F, value=(.7, .1, 0., 1.))
        for unit, texture in ((0, skin), (1, normal), (2, white), (3, white), (4, white), (8, brdf)):
            gl.sampler(unit, texture)
        gl.sampler(5, depth, TEXTURE_2D_ARRAY)
        gl.sampler(6, black_cube, TEXTURE_CUBE_MAP)
        gl.sampler(7, black_cube, TEXTURE_CUBE_MAP)

        def material(roughness, metallic=0., normal_strength=1., ao=1., emission=0.):
            # StructUBM: vec4 + 2 vec2 + 5 floats; array stride rounded to 64.
            gl.write(material_buffer, struct.pack("<16f", 1., 1., 1., 1., 0., 0., 1., 1.,
                     metallic, roughness, normal_strength, ao, emission, 0., 0., 0.))

        def light(count=1, direction=(0., 0., -1.), ambient=0.):
            gl.write(misc_buffer, struct.pack("<iffffI8x", count, 0., 2.2, ambient, 60., 0))
            data = bytearray(80)
            struct.pack_into("<3f", data, 16, 1., 1., 1.)
            struct.pack_into("<3f", data, 32, *direction)
            struct.pack_into("<ffi i i i ff", data, 44, 10., 45., 0, -1, -1, -1, 0., 0.)
            gl.write(light_buffer, bytes(data))

        def render(program=jade, outputs=1):
            gl.glActiveTexture(0x84C0 + 15)  # allocation must not replace input samplers
            targets = [gl.texture((1, 1), internal=RGBA32F, value=(-9., -9., -9., -9.)) for _ in range(outputs)]
            gl.glDisable(0x0B44)  # cull face: test both sides deliberately
            gl.fullscreen(program, 1, 1, targets)
            return [gl.texels(target, (1, 1)) for target in targets]

        material(0.30)
        light(0)
        dark = render()[0]
        assert max(abs(x) for x in dark[:3]) < 1e-7 and dark[3] == 1., dark
        light()
        lit = render()[0]
        assert all(math.isfinite(x) for x in lit) and lit[1] > lit[0] > lit[2] > 0., lit
        material(0.16)
        polished = render()[0]
        material(0.75)
        rough = render()[0]
        assert polished[1] > rough[1], (polished, rough)
        # Light beyond the local tangent still reaches the broad volume lobe.
        light(direction=(-math.sqrt(0.96), 0., 0.2))
        side = render()[0]
        assert all(math.isfinite(x) for x in side) and side[1] > 0., side
        gl.sampler(0, invisible)
        assert render()[0] == (-9., -9., -9., -9.), "jade alpha mask must discard"
        gl.sampler(0, skin)
        light()
        material(.3, metallic=0.)
        dielectric = render()[0]
        material(.3, metallic=1.)
        metal = render()[0]
        observations["pixels"].update(metallic_0=dielectric, metallic_1=metal)
        check("metallic_scalar_affects_direct_light", max(abs(a-b) for a,b in zip(dielectric, metal)) > .02)
        gl.sampler(2, black)
        metallic_mask_zero = render()[0]
        observations["pixels"]["metallic_texture_zero"] = metallic_mask_zero
        check("metallic_texture_controls_response", max(abs(a-b) for a,b in zip(dielectric, metallic_mask_zero)) < 1e-5)
        gl.sampler(2, white)
        material(.08)
        iris_polished = render()[0]
        material(.16)
        iris_rougher = render()[0]
        observations["pixels"].update(roughness_008=iris_polished, roughness_016=iris_rougher)
        check("iris_roughness_below_016_is_effective", max(abs(a-b) for a,b in zip(iris_polished, iris_rougher)) > .02)
        check("polished_iris_has_brighter_peak", iris_polished[1] > iris_rougher[1])
        material(.3)
        facet_pixels = {str(factor): render(program)[0] for factor,program in facets.items()}
        observations["pixels"]["facets"] = facet_pixels
        check("facets_04_and_08_are_distinct", max(abs(a-b) for a,b in zip(facet_pixels['0.4'], facet_pixels['0.8'])) > .01)
        light(direction=(-math.sqrt(.96), 0., .2))
        scatter_pixels = {str(factor): render(program)[0] for factor,program in scatter.items()}
        observations["pixels"]["scatter"] = scatter_pixels
        check("scatter_illuminates_beyond_tangent", max(scatter_pixels['0.0'][:3]) < 1e-7 and max(scatter_pixels['0.9'][:3]) > 1e-4)
        light(count=0, ambient=.35)
        gl.sampler(6, diffuse_cube, TEXTURE_CUBE_MAP)
        material(.3, metallic=0.)
        diffuse_dielectric = render()[0]
        material(.3, metallic=1.)
        diffuse_metal = render()[0]
        observations["pixels"].update(diffuse_ibl_dielectric=diffuse_dielectric, diffuse_ibl_metal=diffuse_metal)
        check("metal_has_no_diffuse_ibl", max(diffuse_dielectric[:3]) > 1e-4 and max(abs(x) for x in diffuse_metal[:3]) < 1e-7)
        gl.sampler(6, black_cube, TEXTURE_CUBE_MAP)
        light(count=0)
        gl.sampler(7, specular_cube, TEXTURE_CUBE_MAP)
        gl.sampler(8, known_brdf)
        for metallic in (0., 1.):
            material(.3, metallic=metallic)
            reflected = render(grazing_ibl)[0]
            f0 = [channel ** 2.2 for channel in (.55, .72, .42)] if metallic else [.0478515625] * 3
            expected = [.3 * (channel * .7 + .1) for channel in f0]
            observations["pixels"][f"grazing_ibl_metallic_{metallic}"] = reflected
            check(f"ibl_split_sum_uses_f0_metallic_{metallic}", max(abs(a-b) for a,b in zip(reflected[:3], expected)) < 1e-5)
        gl.sampler(7, black_cube, TEXTURE_CUBE_MAP)
        gl.sampler(8, brdf)
        material(.3, ao=0., emission=2.)
        emissive = render()[0]
        observations["pixels"]["emission_without_light_or_ao"] = emissive
        check("emission_survives_zero_light_and_ao", max(emissive[:3]) > .1 and all(math.isfinite(x) for x in emissive))
        light()
        material(.3, normal_strength=0.)
        invalid_basis = render(degenerate)[0]
        check("degenerate_tangent_basis_remains_finite", all(math.isfinite(x) for x in invalid_basis))
        invalid_tangents = render(nan_basis)[0]
        reference_without_normal_map = render()[0]
        check("unused_nan_tangents_do_not_change_shading", all(math.isfinite(x) for x in invalid_tangents) and
            max(abs(a-b) for a,b in zip(invalid_tangents, reference_without_normal_map)) < 1e-5)
        material(0.1, metallic=.4)  # Explicit edits must reach the actual G-buffer.
        front = render(fabric, 4)
        relative_front = render(relative_fabric, 4)
        back = render(fabric_back, 4)
        check("relative_fabric_sets_only_lighting_marker", relative_front[2][3] == 2.
            and all(abs(a-b) < 1e-6 for index, (legacy, relative) in enumerate(zip(front, relative_front))
                for channel, (a, b) in enumerate(zip(legacy, relative)) if (index, channel) != (2, 3)))
        observations["pixels"]["fabric_material"] = front[3]
        check("fabric_metallic_and_roughness_reach_gbuffer", abs(front[3][0]-.4) < 1e-6 and abs(front[3][1]-.1) < 1e-6)
        assert front[1][2] > 0.99 and back[1][2] < -0.99, (front, back)
        material(.5, ao=0., emission=2.)
        fabric_emissive = render(fabric, 4)
        observations["pixels"]["fabric_emission_tag"] = fabric_emissive[0][1]
        check("fabric_emission_uses_existing_tag", abs(fabric_emissive[0][1]-2.) < 1e-6)
        gl.sampler(0, invisible)
        assert render(fabric, 4)[2] == (-9., -9., -9., -9.), "fabric alpha mask must discard"
        gl.sampler(0, skin)
        material(.3)
        relative_buffer = gl.buffer(160 + 16, 9)
        # A local point light must keep identical lighting when the absolute
        # world origin changes. The legacy light buffer deliberately contains
        # huge positions in the distant case, so an accidental absolute lookup
        # cannot pass this comparison.
        for status in (0, 1, 2):
            light()
            data = bytearray(gl.read(light_buffer, 80))
            struct.pack_into("<3f", data, 0, .4, .2, 2.5)
            struct.pack_into("<i", data, 52, status)
            gl.write(light_buffer, bytes(data))
            reference = render(jade)[0]
            for origin in ((0., 0., 2.), (1.e8, -1.e8, 1.e8)):
                gl.write(relative_buffer, struct.pack("<36f4I4f", *IDENTITY, *IDENTITY,
                    *origin, 0., 0, 1, 0, 0, .4, .2, .5, 0.))
                struct.pack_into("<3f", data, 0, origin[0]+.4, origin[1]+.2, origin[2]+.5)
                gl.write(light_buffer, bytes(data))
                actual = render(relative_jade)[0]
                check(f"relative_jade_light_{status}_origin_{origin[0]}",
                    max(abs(a-b) for a,b in zip(reference, actual)) < 1e-5)
        gl.check("character fragment behavior")
        print("PASS jade: finite lighting, green tint, no unlit emission, roughness response, volume lobe, alpha mask", flush=True)
        print("PASS fabric: material controls, outward front/back normals, alpha mask", flush=True)
        print(json.dumps(observations, indent=2), flush=True)
        if options.report:
            options.report.parent.mkdir(parents=True, exist_ok=True)
            options.report.write_text(json.dumps(observations, indent=2) + "\n")


if __name__ == "__main__":
    main()

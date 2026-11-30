#!/usr/bin/env python3
"""Link a bounded scene to the production objects of an existing Ninja build.

No renderer substitute or source patching: only the executable's Main object is
replaced by this test entry point. Requires a completed offline GCC/Clang Ninja
build, an OpenGL display (or --xvfb), and the committed character assets.
"""
from __future__ import annotations

import argparse
import ctypes
import json
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]


def compile_smoke(build: Path, temporary: Path, movement: bool = False, footsteps: bool = False,
                  trail: bool = False, entry: str | None = None) -> Path:
    commands = subprocess.check_output(
        ["ninja", "-C", str(build), "-t", "commands", "ANTAGONIZ"], text=True
    ).splitlines()
    source = str(ROOT / "ANTAGONIZ/Source/Main.cpp")
    compile_line = next(line for line in commands if source in line and " -c " in line)
    command = shlex.split(compile_line)
    clean, skip = [], False
    for argument in command:
        if skip:
            skip = False
            continue
        if argument in ("-MT", "-MF"):
            skip = True
        elif argument not in ("-MD", "-MMD"):
            clean.append(argument)
    obj = temporary / "smoke.cpp.o"
    clean[clean.index("-o") + 1] = str(obj)
    entry = entry or ("speed_trail_smoke.cpp" if trail else "footstep_smoke.cpp" if footsteps else "movement_smoke.cpp" if movement else "engine_smoke.cpp")
    clean[clean.index(source)] = str(ROOT / "Tests/Character" / entry)
    subprocess.run(clean, cwd=build, check=True)
    link_line = next(line for line in reversed(commands) if "Source/Main.cpp.o" in line and " -o " in line)
    link = shlex.split(link_line)
    if link[:2] == [":", "&&"]:
        link = link[2:]
    if link[-2:] == ["&&", ":"]:
        link = link[:-2]
    link = [argument for argument in link if not argument.startswith("-Wl,--dependency-file=")]
    link.append("-rdynamic")
    for index, argument in enumerate(link):
        if argument.endswith("/Source/Main.cpp.o"):
            link[index] = str(obj)
    binary = temporary / "character-engine-smoke"
    link[link.index("-o") + 1] = str(binary)
    subprocess.run(link, cwd=build, check=True)
    return binary


def start_display(executable: Path, environment: dict, output: Path):
    # TCP also works in sandboxes that disallow filesystem Unix sockets.
    display = 91 + os.getpid() % 100
    environment["DISPLAY"] = f"127.0.0.1:{display}"
    environment["PATH"] = str(executable.parent) + os.pathsep + environment.get("PATH", "")
    xkb = executable.parent.parent / "share/X11/xkb"
    if xkb.is_dir():
        environment["XKB_CONFIG_ROOT"] = str(xkb)
    log = (output / "xvfb.log").open("w")
    server = subprocess.Popen(
        [str(executable), f":{display}", "-screen", "0", "1024x1024x24",
         "-nolisten", "unix", "-listen", "tcp", "-ac", "-noreset"],
        stdout=log, stderr=subprocess.STDOUT, env=environment,
    )
    x11 = ctypes.CDLL("libX11.so.6")
    x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
    x11.XOpenDisplay.restype = ctypes.c_void_p
    x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
    for _ in range(100):
        display_ptr = x11.XOpenDisplay(environment["DISPLAY"].encode())
        if display_ptr:
            x11.XCloseDisplay(display_ptr)
            return server, log
        if server.poll() is not None:
            break
        time.sleep(0.05)
    server.terminate()
    server.wait(timeout=5)
    log.close()
    raise RuntimeError("Xvfb did not accept a connection; see xvfb.log")


def check_garment_silhouette(output: Path, report: dict) -> None:
    """Detect stretched cloth in the unobstructed side-view running fixture.

    The course floor is blue-grey, the body green and the garments tan. This
    checks actual rendered pixels independently of the solver and SSBO layout;
    it is deliberately restricted to the fixed running-camera section.
    """
    from PIL import Image
    checked = 0
    for sample in report.get("video_frames", []):
        if sample["phase"] != "accelerate":
            continue
        file = output / sample["file"]
        if not file.exists():
            file = file.with_suffix(".ppm")
        capture = Image.open(file).convert("RGB")
        width, _ = capture.size
        garment, outside = 0, 0
        for index, (red, green, blue) in enumerate(capture.getdata()):
            if red > 50 and red > green * 1.08 and green > blue * 1.08:
                garment += 1
                x = index % width
                outside += x < width * .10 or x > width * .90
        if garment < 200 or outside > 20:
            raise RuntimeError(f"Unbounded or missing garment silhouette in {file.name}: "
                               f"{garment} tan pixels, {outside} outside the actor region")
        checked += 1
    if checked:
        report["bounded_garment_frames"] = checked



def translation_shading_report(output: Path) -> dict:
    """Measure identical unshadowed views, excluding silhouettes/background.

    Values are display RGB levels (0..255), useful for comparing a deliberately
    broken baseline with the corrected shader; exact GPU checks live separately.
    """
    from PIL import Image, ImageChops, ImageFilter, ImageStat
    result = {}
    for suffix in ("04", "0"):
        origin = Image.open(output / f"origin_facets_{suffix}.png").convert("RGB")
        altitude = Image.open(output / f"altitude_4096_facets_{suffix}.png").convert("RGB")
        background = Image.new("RGB", origin.size, origin.getpixel((0, origin.height - 1)))
        masks = [ImageChops.difference(frame, background).convert("L").point(lambda v: 255 if v > 8 else 0)
                 for frame in (origin, altitude)]
        mask = ImageChops.multiply(*masks).filter(ImageFilter.MinFilter(9))
        difference = ImageStat.Stat(ImageChops.difference(origin, altitude), mask)
        result[f"facets_{suffix}"] = {"mean_absolute_rgb_levels": sum(difference.mean) / 3,
            "rms_rgb_levels": (sum(v*v for v in difference.rms) / 3) ** .5,
            "compared_pixels": difference.count[0]}
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--xvfb", type=Path, help="Start this Xvfb alongside the engine")
    parser.add_argument("--timeout", type=float, default=180)
    parser.add_argument("--no-cloth", action="store_true", help="Diagnostic skinning-only garment comparison")
    parser.add_argument("--no-shadows", action="store_true", help="Diagnostic unshadowed lighting comparison")
    parser.add_argument("--no-normal-maps", action="store_true", help="Diagnostic geometry-normal comparison")
    parser.add_argument("--atmosphere", action="store_true", help="Run the existing game atmosphere at low quality, without terrain/clouds/moon")
    parser.add_argument("--closeup", action="store_true", help="Freeze a face closeup and compare shadows/normal maps on the same geometry")
    parser.add_argument("--caster-probe", action="store_true", help="With --closeup, isolate skin and hair shadow casters")
    parser.add_argument("--translation-probe", action="store_true", help="With --closeup, compare altitude 4096m with FACETS .4 and 0, no shadows")
    parser.add_argument("--closeup-back", action="store_true", help="With --closeup, inspect hair from above and behind")
    parser.add_argument("--movement", action="store_true", help="Run the movement, contacts and attachment scenario against real Bullet geometry")
    parser.add_argument("--terrain", action="store_true", help="Include bounded production terrain streaming in the movement scene")
    parser.add_argument("--start-phase", choices=("all", "hands", "air", "turnaround", "steering", "footsteps", "trail"), default="all",
                        help="Select a bounded scenario; steering validates fast turns and airborne corrections")
    options = parser.parse_args()
    if options.start_phase in ("footsteps", "trail") and (not options.movement or options.terrain):
        parser.error("Footstep/trail scenarios require --movement and use their own bounded Bullet terrain fixture")
    if options.terrain and not options.movement:
        parser.error("--terrain requires --movement")
    if options.closeup and (options.movement or options.no_shadows or options.no_normal_maps):
        parser.error("--closeup performs its own controlled shadow/normal-map comparisons")
    if (options.caster_probe or options.closeup_back or options.translation_probe) and not options.closeup:
        parser.error("--caster-probe, --closeup-back and --translation-probe require --closeup")
    if options.caster_probe and options.translation_probe:
        parser.error("--caster-probe and --translation-probe are separate controlled scenarios")
    build, output = options.build_dir.resolve(), options.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    environment = os.environ.copy()
    environment.setdefault("ALSOFT_DRIVERS", "null")
    environment["ENDURANCE_SMOKE_START_PHASE"] = options.start_phase
    if options.start_phase == "trail":
        options.atmosphere = True  # Night-only effect needs the real celestial source.
    for name in ("NO_CLOTH", "NO_SHADOWS", "NO_NORMAL_MAPS", "ATMOSPHERE", "TERRAIN", "MOVEMENT", "CLOSEUP", "CASTER_PROBE", "CLOSEUP_BACK", "TRANSLATION_PROBE"):
        if getattr(options, name.lower()):
            environment[f"ENDURANCE_SMOKE_{name}"] = "1"
    server, server_log = None, None
    with tempfile.TemporaryDirectory(prefix="character-engine-smoke-") as directory:
        binary = compile_smoke(build, Path(directory), options.movement, options.start_phase == "footsteps", options.start_phase == "trail")
        try:
            if options.xvfb:
                server, server_log = start_display(options.xvfb.resolve(), environment, output)
            with (output / "engine.log").open("w") as log:
                subprocess.run([str(binary), str(ROOT), str(output)], check=True,
                               env=environment, stdout=log, stderr=subprocess.STDOUT,
                               timeout=options.timeout)
        finally:
            if server:
                server.terminate()
                server.wait(timeout=5)
                server_log.close()
    report = json.loads((output / "report.json").read_text())
    # PNG previews are convenience outputs, not a dependency of runtime checks.
    try:
        from PIL import Image
        for image in output.glob("*.ppm"):
            Image.open(image).save(image.with_suffix(".png"))
        if options.translation_probe:
            report["translation_comparison"] = translation_shading_report(output)
            (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    except ImportError:
        pass
    if options.movement:
        try:
            check_garment_silhouette(output, report)
            (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
        except ImportError:
            pass
        from make_movement_preview import create_preview
        create_preview(output, report)
        summary = {key: value for key, value in report.items() if key not in ("captures", "video_frames")}
        summary["captured_motion_frames"] = len(report.get("video_frames", []))
        print(json.dumps(summary, indent=2))
    else:
        print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()

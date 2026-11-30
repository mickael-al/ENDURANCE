#!/usr/bin/env python3
"""Encode unmodified engine captures with a separate timing/contact overlay.

The trace and original PNGs remain the source of truth. Large unrecorded gaps
are explicit cuts; durations within each captured sequence follow simulation
sample times. This is a review artifact, not a frame-rate benchmark.
"""
from __future__ import annotations
import argparse
import json
from pathlib import Path
import shutil
import subprocess


def timestamp(seconds: float) -> str:
    milliseconds = int(round(seconds * 1000))
    hours, milliseconds = divmod(milliseconds, 3600000)
    minutes, milliseconds = divmod(milliseconds, 60000)
    whole, milliseconds = divmod(milliseconds, 1000)
    return f"{hours:02}:{minutes:02}:{whole:02},{milliseconds:03}"


def create_preview(output: Path, report: dict) -> None:
    frames = report.get("video_frames", [])
    if not frames or not shutil.which("ffmpeg"):
        return
    # A compact phase/contact strip is useful even where video playback is
    # unavailable. Each tile is an actual capture, with its own sample time.
    try:
        from PIL import Image, ImageDraw
        targets = [("accelerate", t) for t in (1.05, 14.1)] + [
            ("jump_land", 1.85), ("turnaround", 1.2),
            ("long_fall", 1.4), ("long_fall", 2.8),
            ("long_fall", 3.9), ("long_fall", 4.6)]
        if report.get("scenario_start") == "steering":
            targets = [("accelerate", 14.1), ("turn_left_40", .5), ("turn_left_40", 1.1),
                ("turn_right_40", .5), ("turn_right_40", 1.1), ("air_steer_40", 1.),
                ("air_steer_40", 1.6), ("air_steer_40", 3.2)]
        selected = []
        for phase, target in targets:
            candidates = [item for item in frames if item["phase"] == phase]
            if candidates:
                selected.append(min(candidates, key=lambda item: abs(item["phase_time"] - target)))
        if not selected:
            count = min(4, len(frames))
            selected = [frames[index * (len(frames) - 1) // max(1, count - 1)]
                        for index in range(count)]
        strip = Image.new("RGB", (4 * 240, ((len(selected) + 3) // 4) * 296), "#202832")
        draw = ImageDraw.Draw(strip)
        for index, frame in enumerate(selected):
            path = output / frame["file"]
            if not path.exists(): path = path.with_suffix(".ppm")
            capture = Image.open(path).convert("RGB").resize((240, 270))
            x, y = (index % 4) * 240, (index // 4) * 296
            strip.paste(capture, (x, y))
            draw.text((x + 5, y + 274), f"{frame['phase']} {frame['phase_time']:.2f}s", fill="white")
        strip.save(output / "movement-strip.png")
    except ImportError:
        pass
    concat, subtitles, elapsed = ["ffconcat version 1.0"], [], 0.0
    for index, frame in enumerate(frames):
        file = output / frame["file"]
        if not file.exists():
            file = file.with_suffix(".ppm")
        duration = .1
        if index + 1 < len(frames):
            next_frame = frames[index + 1]
            delta = next_frame["time"] - frame["time"]
            if next_frame["phase"] == frame["phase"] and .02 <= delta <= .35:
                duration = delta
        concat.extend([f"file '{file.name}'", f"duration {duration:.6f}"])
        speed = sum(value * value for value in frame["velocity"]) ** .5
        animation = frame.get("animation", {})
        weights = animation.get("contacts", [float(value) for value in frame["planted"]])
        contacts = ''.join('L' if side == 0 else 'R' for side, weight in enumerate(weights)
                           if frame["grounded"] and weight > .5) or "none"
        clip = animation.get("clip", "").split('|')[-1]
        label = (f"{frame['phase']} | {frame['phase_time']:.2f}s | {speed:.1f} m/s | "
                 f"{clip} | clip contacts {contacts}")
        if "facing_travel_angle_degrees" in frame:
            label += f" | visible drift {frame['facing_travel_angle_degrees']:.1f} deg"
        subtitles.extend([str(index + 1), f"{timestamp(elapsed)} --> {timestamp(elapsed + duration)}", label, ""])
        elapsed += duration
    concat.append(concat[-2])  # Last frame is required to retain its duration.
    (output / "movement.ffconcat").write_text('\n'.join(concat) + '\n')
    (output / "movement.srt").write_text('\n'.join(subtitles))
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-safe", "0",
        "-f", "concat", "-i", "movement.ffconcat", "-vf",
        "subtitles=movement.srt:force_style='FontName=DejaVu Sans,FontSize=15,Outline=2,MarginV=12'",
        "-fps_mode", "vfr", "-c:v", "libx264", "-crf", "20", "-pix_fmt", "yuv420p",
        "-movflags", "+faststart", "movement.mp4"], cwd=output, check=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    output = args.output.resolve()
    report = output / "report.json"
    if not report.exists(): report = output / "report.partial.json"
    create_preview(output, json.loads(report.read_text()))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Translate the real animated character renderer by 100 and 1000 km.

Requires a completed offline Ninja engine build, committed character assets,
and OpenGL 4.6 (an Xvfb path can be supplied). Shader/unit fixtures are faster;
this bounded integration check additionally covers model/camera publication,
deferred cloth, forward jade, real shadow maps, and asynchronous hair/belt.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import statistics
import subprocess
import tempfile

from run_engine_smoke import ROOT, compile_smoke, start_display


def verify(report: dict) -> dict:
    assert report["completed"]
    assert report["duplicate_frame_rejected"]
    precise = {name: result for name, result in report["comparisons"].items()
               if name.startswith("relative_") and not name.endswith("_origin")}
    legacy = {name: result for name, result in report["comparisons"].items()
              if name.startswith("legacy_") and "1000km" in name}
    assert len(precise) == 12 and len(legacy) == 6
    for name, result in precise.items():
        # Half-float G-buffer rounding can change a few edge pixels. Directional
        # cascades deliberately snap to a world-anchored texel grid: translating
        # the scene changes its shadow sampling phase even with exact geometry.
        # Test lighting separately without shadows instead of weakening geometry
        # checks or changing the engine's established cascade policy for a test.
        assert result["silhouette_mismatch_fraction"] < .002, (name, result)
        assert result["depth_max_absolute"] < 1.e-5, (name, result)
        assert result["hdr"]["relative_l1"] < (.002 if "unshadowed" in name else .015), (name, result)
        assert result["albedo"]["relative_l1"] < .002, (name, result)
        assert result["normals"]["relative_l1"] < .002, (name, result)
    for name, result in report["near_path_parity"].items():
        assert result["silhouette_mismatch_fraction"] < .002, (name, result)
        assert result["hdr"]["relative_l1"] < .002, (name, result)
    # A positive control proves this camera scale actually exposes the old
    # float-world failure, instead of passing because both paths were hidden.
    legacy_error = max(item["hdr"]["relative_l1"] for item in legacy.values())
    precise_error = max(item["hdr"]["relative_l1"] for item in precise.values())
    assert legacy_error > max(.005, precise_error * 5), (legacy_error, precise_error)
    assert report["secondary_motion_far"]["hair_bones"] > 0
    assert report["secondary_motion_far"]["ready_cloth"] == 1
    summary = {"legacy_far_worst_hdr_relative_l1": legacy_error,
               "relative_far_worst_hdr_relative_l1": precise_error,
               "relative_comparisons": len(precise)}
    for path in ("legacy", "relative"):
        rows = [row for row in report["timings"] if row["case"].startswith(path) and "unshadowed" not in row["case"]]
        summary[path + "_timings"] = {key + "_median": statistics.median(row[key] for row in rows)
            for key in ("camera_cpu_ms", "prepare_cpu_ms", "render_cpu_ms", "precision_cpu_ms", "gpu_ms")}
        summary[path + "_timings"]["max_uploads"] = max(row["uploads"] for row in rows)
        summary[path + "_timings"]["max_uploaded_bytes"] = max(row["uploaded_bytes"] for row in rows)
        assert all(row["uploads"] == (1 if path == "relative" else 0) for row in rows), rows
        assert all(row["uploaded_bytes"] == row["buffer_bytes"] for row in rows), rows
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--xvfb", type=Path)
    parser.add_argument("--timeout", type=float, default=360.)
    parser.add_argument("--diagnose", action="store_true", help="Capture metrics without accepting the result as a pass")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    environment = os.environ.copy()
    # Precision probe controls these policies itself; stale smoke settings must
    # not silently remove shadows, cloth, or turn the studio into a terrain test.
    for key in tuple(environment):
        if key.startswith("ENDURANCE_SMOKE_"):
            del environment[key]
    environment.setdefault("ALSOFT_DRIVERS", "null")
    server, server_log = None, None
    with tempfile.TemporaryDirectory(prefix="character-world-precision-") as temporary:
        binary = compile_smoke(args.build_dir.resolve(), Path(temporary), entry="world_precision_smoke.cpp")
        try:
            if args.xvfb:
                server, server_log = start_display(args.xvfb.resolve(), environment, output)
            with (output / "engine.log").open("w") as log:
                subprocess.run([str(binary), str(ROOT), str(output)], env=environment,
                    stdout=log, stderr=subprocess.STDOUT, check=True, timeout=args.timeout)
        finally:
            if server:
                server.terminate()
                server.wait(timeout=5)
                server_log.close()
    report = json.loads((output / "report.json").read_text())
    try:
        from PIL import Image
        for file in output.glob("*.ppm"):
            Image.open(file).save(file.with_suffix(".png"))
    except ImportError:
        pass
    if not args.diagnose:
        report["verification"] = verify(report)
    report["timing_scope"] = "Actual engine; informational driver-specific measurements, not a hardware framerate claim"
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report.get("verification", report["comparisons"]), indent=2))


if __name__ == "__main__":
    main()

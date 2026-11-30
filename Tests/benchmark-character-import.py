#!/usr/bin/env python3
"""Time real FBX imports; optionally compare every clip field against a git revision."""

import argparse
import os
from pathlib import Path
import statistics
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
MODEL = "ANTAGONIZ/Source/Rendering/Shape/ModelManager.cpp"
SKELETON = "ANTAGONIZ/Source/Rendering/Shape/ShapeBufferSkeleton.cpp"
FBX = "ThirdParty/OpenFBX/src/ofbx.cpp"


def build(directory, name, revision=None, release=False):
    sources = [ROOT / path for path in (MODEL, SKELETON, FBX)]
    if revision:
        sources = []
        for path in (MODEL, SKELETON, FBX):
            target = directory / f"{name}-{Path(path).name}"
            target.write_bytes(subprocess.check_output(["git", "show", f"{revision}:{path}"], cwd=ROOT))
            sources.append(target)
    includes = ["Rendering/Shape", "Rendering/Shader", "Rendering/Materials", "Interface",
                "Struct", "Miscellaneous", "Debug"]
    command = [os.environ.get("CXX", "g++"), "-std=c++17", "-ffunction-sections",
               "-fdata-sections", "-DGLEW_NO_GLU", "-DGLFW_INCLUDE_NONE"]
    command += (["-O3", "-march=native", "-ffast-math", "-flto", "-fno-plt"]
                if release else ["-O2", "-fno-fast-math"])
    command += [f"-I{ROOT / 'ANTAGONIZ/Header' / path}" for path in includes]
    command += [f"-I{ROOT / path}" for path in
                ("ThirdParty", "ThirdParty/glm", "ThirdParty/glfw/include", "ThirdParty/OpenFBX/src")]
    binary = directory / name
    command += [str(ROOT / "Tests/CharacterImportBenchmark.cpp"), *map(str, sources),
                str(ROOT / "ThirdParty/OpenFBX/src/miniz.c"), "-Wl,--gc-sections", "-o", str(binary)]
    subprocess.run(command, cwd=ROOT, check=True)
    return binary


def run(binary, asset, snapshot):
    output = subprocess.check_output([str(binary), str(asset), str(snapshot)], cwd=ROOT, text=True)
    print(f"{binary.name}: {output.strip()}", flush=True)
    return {key: float(value) for key, value in (part.split("=") for part in output.split())}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline-ref", help="Git revision to build as the comparison importer")
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--release", action="store_true", help="Use the engine's release optimization flags")
    parser.add_argument("--asset", type=Path, default=ROOT / "ENDURANCE/Ressources/Model/Character/Endurance.fbx")
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    with tempfile.TemporaryDirectory(prefix="endurance-import-benchmark-") as temporary:
        directory = Path(temporary)
        binaries = {}
        if args.baseline_ref:
            binaries["baseline"] = build(directory, "baseline", args.baseline_ref, args.release)
        binaries["current"] = build(directory, "current", release=args.release)
        results = {name: [] for name in binaries}
        for iteration in range(args.runs):
            # Alternate order to reduce bias from CPU temperature and file caching.
            names = list(binaries)
            if iteration % 2:
                names.reverse()
            for name in names:
                results[name].append(run(binaries[name], args.asset, directory / f"{name}.snapshot"))
            if "baseline" in binaries:
                if (directory / "baseline.snapshot").read_bytes() != (directory / "current.snapshot").read_bytes():
                    raise RuntimeError("Imported clip timing, curves, or sampled poses differ from baseline")
        for name, values in results.items():
            print(f"{name} median: " + " ".join(
                f"{field}={statistics.median(value[field] for value in values):.3f}"
                for field in ("geometry_ms", "animation_ms", "total_ms")))
        if "baseline" in binaries:
            print("Exact comparison passed: all clip names, timing, source curves and sampled pose fields.")


if __name__ == "__main__":
    main()

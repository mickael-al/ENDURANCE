#!/usr/bin/env python3
"""Exercise production character audio against real Bullet/animation/OpenAL."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
from run_engine_smoke import ROOT, compile_smoke, start_display

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--build-dir", type=Path, required=True)
parser.add_argument("--output", type=Path, required=True)
parser.add_argument("--xvfb", type=Path)
parser.add_argument("--timeout", type=float, default=180)
args = parser.parse_args()
output = args.output.resolve()
output.mkdir(parents=True, exist_ok=True)
environment = os.environ.copy()
environment["ALSOFT_DRIVERS"] = "null"
environment["ENDURANCE_SMOKE_MOVEMENT"] = "1"
environment["ENDURANCE_SMOKE_NO_SHADOWS"] = "1"
server = log = None
with tempfile.TemporaryDirectory(prefix="character-audio-smoke-") as temporary:
    binary = compile_smoke(args.build_dir.resolve(), Path(temporary), entry="audio_smoke.cpp")
    try:
        if args.xvfb:
            server, log = start_display(args.xvfb.resolve(), environment, output)
        with (output / "engine.log").open("w") as engine_log:
            subprocess.run([str(binary), str(ROOT), str(output)], check=True, env=environment,
                           stdout=engine_log, stderr=subprocess.STDOUT, timeout=args.timeout)
    finally:
        if server:
            server.terminate()
            server.wait(timeout=5)
            log.close()
print(json.dumps(json.loads((output / "report.json").read_text()), indent=2))

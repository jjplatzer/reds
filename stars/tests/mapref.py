#!/usr/bin/env python3
"""Capture actual REDS map geometry hashes without modifying its checkout.

Usage: python3 stars/tests/mapref.py ../reds stars/tests/reference/maps.json
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("reds", type=Path)
p.add_argument("output", type=Path)
args = p.parse_args()
reds = args.reds.resolve()
here = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix="stars-map-reference-") as temporary:
    work = Path(temporary)
    subprocess.run([sys.executable, str(here.parents[1] / "cmd/crc2stars/maps.py"),
                    str(here / "reference/videomaps.json"), str(work / "resources/videomaps")], check=True)
    source = (here / "mapref.go.in").read_text()
    for key, value in {"ROOT": str(work), "OUTPUT": str(args.output.resolve())}.items():
        subprocess.run([sys.executable, str(here.parents[1] / "cmd/crc2stars/maps.py"),
                    str(here / "reference/videomaps.json"), str(work / "resources/videomaps")], check=True)
    source = source.replace("@" + key + "@", json.dumps(value)[1:-1])
    (work / "reference_test.go").write_text(source)
    overlay = {"Replace": {str(reds / "stars/mapreference_test.go"): str(work / "reference_test.go")}}
    (work / "overlay.json").write_text(json.dumps(overlay))
    subprocess.run(["go", "test", "-overlay", str(work / "overlay.json"), "./stars",
                    "-run", "^TestMapReference$", "-count=1", "-v"], cwd=reds, check=True)

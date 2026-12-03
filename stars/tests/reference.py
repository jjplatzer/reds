#!/usr/bin/env python3
"""Generate DCB reference images from REDS without editing its checkout.

Run on macOS with a desktop session and REDS' Go dependencies installed:
    python3 stars/tests/reference.py ../reds /tmp/dcb-reference
Compare the results with:
    STARS_TEST_DCB=1 STARS_DCB_REFERENCE=/tmp/dcb-reference build/stars/stars_dcb_tests
The recorded source hashes in reference/source.json identify the checked-in images.
"""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("reds", type=Path)
parser.add_argument("output", type=Path)
parser.add_argument("--font-b", action="store_true", help="Capture font set B instead of legacy A")
args = parser.parse_args()
reds, output = args.reds.resolve(), args.output.resolve()
output.mkdir(parents=True, exist_ok=True)
here = Path(__file__).resolve().parent
config = here.parents[1] / "resources/config/N90.json.zst"
with tempfile.TemporaryDirectory(prefix="stars-dcb-") as temporary:
    work = Path(temporary)
    source = (reds / "stars/dcb.go").read_text()
    signature = "func (d *dcbDrawer) button(text string, flags dcbFlags, selected bool, onClick func()) {"
    if source.count(signature) != 1:
        raise SystemExit("REDS' button signature changed; review the reference exporter")
    source = source.replace(signature,
        "var referenceButton func(string, dcbFlags, bool, float32, float32)\n" + signature +
        "\nif referenceButton != nil { referenceButton(text, flags, selected, d.cursor.X, d.cursor.Y) }")
    (work / "dcb.go").write_text(source)
    template = (here / "reference.go.in").read_text()
    if args.font_b:
        template = template.replace("systemFont:newSystemFont(false)", "systemFont:newSystemFont(true),useFontSetB:true")
    # Go string contents, safely escaped even for paths containing quotes.
    template = template.replace("@CONFIG@", json.dumps(str(config))[1:-1])
    template = template.replace("@OUTPUT@", json.dumps(str(output))[1:-1])
    (work / "reference_test.go").write_text(template)
    overlay = {"Replace": {
        str(reds / "stars/dcb.go"): str(work / "dcb.go"),
        str(reds / "stars/reference_test.go"): str(work / "reference_test.go"),
    }}
    (work / "overlay.json").write_text(json.dumps(overlay))
    subprocess.run(["go", "test", "-overlay", str(work / "overlay.json"), "./stars",
                    "-run", "^TestReferenceDCB$", "-count=1", "-v"], cwd=reds, check=True)

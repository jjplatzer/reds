import hashlib
import io
import json
from contextlib import redirect_stdout
from pathlib import Path
import tempfile
import unittest
import zipfile

import benchmark


class BenchmarkTest(unittest.TestCase):
    def test_active_fields(self):
        row = dict(
            diagnostics=[
                dict(
                    interpretation=dict(
                        fields=[
                            dict(kind="heading", value="270", superseded=True),
                            dict(kind="heading", value="180", superseded=False),
                        ]
                    )
                ),
                dict(
                    interpretation=dict(
                        fields=[dict(kind="heading", value="090", superseded=False)]
                    )
                ),
            ]
        )
        self.assertEqual(
            benchmark.active_fields(row, "interpretation"), {"heading": ["180", "090"]}
        )

    def test_paired_results(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            archive = root / "data.zip"
            clips = [
                dict(audio="a", split="validation", text="Delta 123"),
                dict(audio="b", split="validation", text="Tower 119.1"),
                dict(audio="unused", split="train", text="United 123"),
            ]
            with zipfile.ZipFile(archive, "w") as z:
                z.writestr("manifest.json", json.dumps(dict(pilot=None, clips=clips)))
            digest = hashlib.sha256(archive.read_bytes()).hexdigest()
            snapshot = archive.rename(root / f"whisper-{digest}.zip")

            def run(name, strength, texts):
                path = root / name
                path.write_text(
                    "".join(
                        json.dumps(
                            dict(
                                path=f"{key}.pcm",
                                startMs=1000,
                                candidates=[
                                    "Delta 12",
                                    "Delta 123",
                                    "tower 119.1",
                                    "tower 119.2",
                                ],
                                diagnostics=[
                                    dict(tokens=[dict(id=12, p=0.2 + strength * 0.1)])
                                ],
                                strength=strength,
                                segments=[[0, 1000, text]],
                            )
                        )
                        + "\n"
                        for key, text in zip("ab", texts)
                    )
                )
                return path

            baseline = run("off", 0, ["Delta", "Tower 119.1"])
            boosted = run("on", 1, ["Delta 123", "Tower 119.2"])
            output = io.StringIO()
            with redirect_stdout(output):
                benchmark.compare(snapshot, baseline, boosted)
            totals = json.loads(output.getvalue().splitlines()[-1])
            self.assertEqual(totals["clips"], 2)
            self.assertEqual(totals["probability_shift"], 2)
            self.assertEqual(totals["reference_phrases"], 2)
            self.assertEqual(totals["possible_phantoms"], 1)
            self.assertEqual(totals["lost"], 1)
            self.assertEqual(totals["recovered"], 1)
            with self.assertRaisesRegex(ValueError, "Incomplete"):
                benchmark.compare(snapshot, baseline, run("partial", 1, ["Delta"]))
            with self.assertRaisesRegex(ValueError, "matched"):
                benchmark.compare(snapshot, boosted, baseline)

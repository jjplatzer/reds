from datetime import date
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import recordings
import review


class RecordingsTest(unittest.TestCase):
    def test_strata(self):
        for title, expected in [
            ("KDEN Approach (North Arrival/Initial)", "Initial"),
            ("Chicago Approach (NE Feeder)", "Initial"),
            ("Boston Departure (Initial)", "Departure"),
            ("KIAH Final Approach", "Final"),
            ("ATIS Arrival", None),
            ("ZHU Houston Center (Approach)", None),
            ("Houston Approach (NW Satellite)", "Satellite"),
            ("KSDF App/Dep #1", "Mixed"),
        ]:
            self.assertEqual(recordings.phase(title), expected)
        feeds = [
            dict(facility="I90", mount="used", phase="Final"),
            dict(facility="I90", mount="new", phase="Departure"),
            dict(facility="D01", mount="west", phase="Approach"),
            dict(facility="D01", mount="north", phase="Initial"),
        ]
        rows = [dict(facility="I90", session="abc", mount="used", phase="Final")] * 5
        result = recordings.plan(feeds, rows, date(2026, 1, 1))
        self.assertEqual([r["mount"] for r in result], ["north", "new"])
        self.assertEqual(result[1]["sessions"], 1)
        self.assertEqual(result[0]["stamp"], "202512291500")

    def test_sampling(self):
        for count in (10, 20, 40):
            for size in (2, count, count + 1, 150):
                source = list(range(size))
                selected = review.sample(source, count)
                self.assertEqual(len(selected), min(size, count))
                self.assertEqual(selected, sorted(set(selected)))
                if size > count:
                    for i in range(0, count, 5):
                        self.assertEqual(selected[i + 4] - selected[i], 4)
        self.assertEqual(review.sample([1, 2], 0), [1, 2])

    def test_exact_download(self):
        name = recordings.filename("kden_app", "202612252330")
        self.assertEqual(name, "REDS-kden_app-Dec-25-2026-2330Z.mp3")
        with self.assertRaises(ValueError):
            recordings.filename("kden_app", "202612252335")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for wrong in (
                name + ".crdownload",
                name.replace("2330", "2300"),
                "other" + name,
            ):
                (root / wrong).touch()
            self.assertIsNone(recordings.completed(root, name))
            actual = root / name.replace(".mp3", " (1).mp3")
            actual.touch()
            self.assertEqual(recordings.completed(root, name), actual)
            job = recordings.Importer(root, "model")
            meta = dict(
                facility="D01",
                icao="KDEN",
                phase="Initial",
                mount="kden_app",
                stamp="202612252330",
                sample="10",
                split="test",
                draft=True,
            )
            with self.assertRaises(ValueError):
                job.start(meta, b"", [])
            with self.assertRaises(ValueError):
                job.start(dict(meta, file="../invalid.mp3"), b"ID3", [])
            with (
                patch.object(recordings, "completed", return_value=actual),
                patch.object(recordings.subprocess, "run") as worker,
            ):
                worker.return_value.returncode = 0
                job.start(meta, b"", [meta])
                job.thread.join(3)
                self.assertEqual(job.status["state"], "ready")
                worker.assert_called_once()
                self.assertIn("prepare", worker.call_args.args[0])


if __name__ == "__main__":
    unittest.main()

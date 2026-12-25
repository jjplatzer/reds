import hashlib
import json
from pathlib import Path
import tempfile
import unittest
import zipfile

import review
import snapshot


class SnapshotTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.labels = []

    def add(self, facility, split, text, status="approved", sample=1):
        session = f"{len(self.labels):064x}"
        clip = dict(
            id=session + "-0-16000",
            session=session,
            facility=facility,
            source_utc="2026-12-20T15:00:00Z",
            start=0,
            end=16000,
            rate=16000,
            split=split,
        )
        review.write(self.root / (session + ".jsonl"), review.jsonl([clip]))
        review.write(self.root / (session + ".pcm"), bytes([sample]) * 32000)
        self.labels.append(
            dict(id=clip["id"], status=status, text=text, note="private")
        )
        review.write(self.root / "reviews.jsonl", review.jsonl(self.labels))

    def test_isolation(self):
        self.add("C90", "train", "hello")
        self.add("N90", "validation", "maintain 3000", sample=2)
        self.add("I90", "test", "secret")
        self.add("C90", "train", "partial [...]")
        self.add("C90", "train", "maybe", "uncertain")
        self.add("C90", "train", "", "noise")
        path, counts = snapshot.freeze(self.root)
        self.assertEqual(counts, {"train": 1, "validation": 1})
        original = path.read_bytes()
        self.assertEqual(path.stem, "whisper-" + hashlib.sha256(original).hexdigest())
        with zipfile.ZipFile(path) as z:
            self.assertEqual(len(z.namelist()), 3)
            manifest = json.loads(z.read("manifest.json"))
            self.assertNotIn("private", str(manifest))
            self.assertEqual(
                [r["text"] for r in manifest["clips"]], ["hello", "maintain 3000"]
            )
            self.assertEqual(
                z.read(manifest["clips"][0]["audio"] + ".pcm"), bytes([1]) * 32000
            )
        self.assertEqual(snapshot.freeze(self.root)[0], path)
        self.add("C90", "train", "later", sample=3)
        self.assertNotEqual(snapshot.freeze(self.root)[0], path)
        self.assertEqual(path.read_bytes(), original)

    def test_pilot(self):
        self.add("C90", "train", "a")
        self.add("N90", "train", "b", sample=2)
        with self.assertRaises(ValueError):
            snapshot.freeze(self.root)
        path, _ = snapshot.freeze(self.root, "C90")
        with zipfile.ZipFile(path) as z:
            self.assertEqual(json.loads(z.read("manifest.json"))["pilot"], "C90")
        self.assertTrue(all(c["split"] == "train" for c in review.clips(self.root)))
        self.add("I90", "validation", "c", sample=3)
        with self.assertRaises(ValueError):
            snapshot.freeze(self.root, "C90")

    def test_leakage(self):
        self.add("C90", "train", "a")
        self.add("N90", "validation", "b")
        with self.assertRaisesRegex(ValueError, "Duplicate audio"):
            snapshot.freeze(self.root)
        self.assertFalse(list(self.root.glob("*.zip")))

    def test_mixed_group(self):
        self.add("N90", "train", "a")
        self.add("N90", "test", "b", sample=2)
        with self.assertRaisesRegex(ValueError, "Mixed splits"):
            snapshot.freeze(self.root)

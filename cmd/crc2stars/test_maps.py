import hashlib
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from maps import install


class MapCacheTest(unittest.TestCase):
    def test_release_cache_and_checksum_failure(self):
        data = b"fixture"
        sha = hashlib.sha256(data).hexdigest()
        manifest = {"N90": {"release": "videomaps-test", "sha256": sha}}
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            out, cache = root / "installed", root / "cache"
            target = out / "N90.json.zst"
            with patch("maps.download", side_effect=lambda url, p: p.write_bytes(data)) as get:
                install(manifest, out, cache)
                self.assertEqual(target.read_bytes(), data)
                target.unlink()
                install(manifest, out, cache)
                self.assertEqual(get.call_count, 1)
            manifest["N90"]["sha256"] = "0" * 64
            with patch("maps.download", side_effect=lambda url, p: p.write_bytes(b"bad")):
                with self.assertRaisesRegex(ValueError, "Checksum mismatch"):
                    install(manifest, out, cache)
            self.assertEqual(target.read_bytes(), data)
            self.assertFalse((cache / ("0" * 64)).exists())


if __name__ == "__main__":
    unittest.main()

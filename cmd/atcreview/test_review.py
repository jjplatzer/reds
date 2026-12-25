import io
import json
from pathlib import Path
import tempfile
import threading
import unittest
from urllib.request import Request, urlopen
from urllib.error import HTTPError
import wave

import review


class ReviewTest(unittest.TestCase):
    def test_midnight(self):
        time = review.origin(Path("KIAH-Dec-20-2026-2330Z (2).mp3"))
        self.assertEqual(review.utc(time, 1800 * 16000), "2026-12-21T00:00:00Z")
        with self.assertRaises(ValueError):
            review.origin(Path("unknown.mp3"))

    def test_review(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for i, split in enumerate(review.SPLITS):
                session = str(i) * 64
                row = dict(id=split, session=session, split=split, start=2, end=6)
                review.write(root / (session + ".jsonl"), review.jsonl([row]))
                review.write(root / (session + ".pcm"), bytes(16))
            review.write(
                root / "drafts.jsonl",
                review.jsonl(dict(id=s, draft="hypothesis") for s in review.SPLITS),
            )
            with review.server_for(root, 0) as server:
                thread = threading.Thread(target=server.serve_forever, daemon=True)
                thread.start()
                url = "http://" + server.host

                def save(state, text, revision=0, origin=url):
                    data = dict(
                        id="train", revision=revision, status=state, text=text, note=""
                    )
                    request = Request(
                        url + "/save",
                        data=json.dumps(data).encode(),
                        headers={"Content-Type": "application/json", "Origin": origin},
                    )
                    return json.load(urlopen(request))

                try:
                    server.importer.status = {"state": "drafting", "session": "0" * 64}
                    job = json.load(urlopen(url + "/job"))
                    self.assertEqual((job["completed"], job["total"]), (1, 1))
                    server.importer.status = {"state": "idle"}
                    rows = json.load(urlopen(url + "/queue"))
                    self.assertEqual(["draft" in r for r in rows], [True, False, False])
                    with wave.open(
                        io.BytesIO(urlopen(url + "/audio/train").read())
                    ) as f:
                        self.assertEqual(f.getnframes(), 4)
                    for args, code in [
                        (("approved", ""), 400),
                        (("noise", "speech"), 400),
                        (("approved", "x", 0, "http://other"), 403),
                    ]:
                        with self.assertRaises(HTTPError) as err:
                            save(*args)
                        self.assertEqual(err.exception.code, code)
                    save("uncertain", "maybe")
                    self.assertFalse(urlopen(url + "/export/train").read())
                    with self.assertRaises(HTTPError) as err:
                        save("approved", "stale")
                    self.assertEqual(err.exception.code, 409)
                    save("approved", "verified", 1)
                    self.assertEqual(
                        json.load(urlopen(url + "/export/train"))["text"], "verified"
                    )
                    self.assertFalse(urlopen(url + "/export/test").read())
                finally:
                    server.shutdown()
                    thread.join()
            with review.server_for(root, 0) as server:
                self.assertEqual(server.rows["train"]["review"]["text"], "verified")


if __name__ == "__main__":
    unittest.main()

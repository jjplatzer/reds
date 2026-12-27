from pathlib import Path
import unittest
from unittest.mock import patch

import window_score
import windows


class WindowTest(unittest.TestCase):
    def test_padding_limits(self):
        target = dict(id="target", start=1000, end=18000, samples=26000, rate=16000)
        before = dict(id="left", start=0, end=600)
        after = dict(id="right", start=22000, end=23000)
        self.assertEqual(windows.bounds(target, [target], 600), (0, 26000))
        self.assertEqual(windows.bounds(target, [before, after], 600), (600, 22000))
        self.assertEqual(windows.bounds(target, [before, after], 0), (1000, 18000))
        with self.assertRaises(ValueError):
            windows.bounds(target, [dict(before, end=1001)], 250)
        with self.assertRaises(ValueError):
            windows.bounds(target, [], -1)

    def test_unmatched_and_recovered(self):
        def row(words, call):
            fields = {"callsign": [call]} if call else {}
            return dict(
                text=" ".join(words), words=words, context=fields, literal=fields
            )

        ref = row(["DELTA", "123", "119.1"], "DAL123")
        base = row(["DELTA", "456", "119.1"], "DAL456")
        hyp = row(["DELTA", "456", "119.1", "119.1"], "DAL456")
        counts, fields, flags = window_score.measure(ref, hyp, base)
        self.assertEqual(flags["added"], ["119.1"])
        self.assertEqual(flags["added_calls"], [])
        self.assertEqual(counts["unmatched_values"], 2)
        self.assertEqual(fields["callsign"]["context"], 0)
        empty = row([], None)
        counts, _, flags = window_score.measure(ref, hyp, empty)
        self.assertEqual(counts["recovered_blank"], 1)
        self.assertEqual(flags["added_calls"], ["DAL456"])
        counts, _, _ = window_score.measure(ref, empty, hyp)
        self.assertEqual(counts["lost_to_blank"], 1)
        self.assertIsNone(window_score.summary(counts)["precision"])

    @patch("window_score.replay")
    def test_split_before_normalizing(self, replay):
        def entry(word):
            parsed = dict(words=[[word, 0, 1]], fields=[], summary="hint " + word)
            return dict(literal=parsed, interpretation=parsed)

        replay.return_value = {"key": [entry("1"), entry("23")]}
        result = window_score.parse_texts(
            None, {}, {"key": {"ref": "one [unintelligible] two three"}}
        )
        self.assertEqual(result["key"]["ref"]["words"], ["1", "23"])
        self.assertEqual(result["key"]["ref"]["hints"], ["hint 1", "hint 23"])
        self.assertEqual(result["key"]["ref"]["context"], {})
        self.assertEqual(
            [x["raw"] for x in replay.call_args.args[2]["key"]], ["one ", " two three"]
        )

    @patch("window_score.replay")
    def test_radar_display(self, replay):
        def run(check, files, batches):
            entries = []
            for item in batches["key"]:
                text = item["raw"]
                parsed = dict(words=[[word] for word in text.split()], fields=[])
                display = "BigStripe 881 " if item["allowCallsignCorrection"] else text
                entries.append(
                    dict(literal=parsed, interpretation=parsed, display=display)
                )
            return {"key": entries}

        replay.side_effect = run
        text = "United 81 [unintelligible] United 81"
        rows = window_score.parse_texts(None, {}, {"key": {"ref": text, "raw": text}})[
            "key"
        ]
        self.assertEqual(rows["ref"]["display"], text)
        self.assertEqual(rows["raw"]["text"], text)
        self.assertEqual(rows["raw"]["words"], ["United", "81", "United", "81"])
        self.assertEqual(
            rows["raw"]["display"], "BigStripe 881 [unintelligible] United 81"
        )

    @patch("windows.review.samples", return_value=b"changed")
    @patch("windows.score.sessions")
    @patch("windows.review.clips", return_value=[])
    def test_center_hash(self, clips, sessions, samples):
        sessions.return_value = [
            [
                dict(
                    audio="old",
                    id="a",
                    session="s",
                    start=0,
                    end=4,
                    samples=4,
                    rate=16000,
                )
            ]
        ]
        with self.assertRaisesRegex(ValueError, "Changed validation"):
            list(windows.windows(Path("."), {}, [0]))

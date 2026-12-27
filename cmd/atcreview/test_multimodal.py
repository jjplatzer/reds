import base64
import hashlib
import io
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import wave

import abstention
import audio_score
import candidates
import multimodal


class AudioTest(unittest.TestCase):
    def test_distance_and_decoy_collision(self):
        traffic = [
            dict(flight="DAL009", lat=40, lon=-71),
            dict(flight="DAL008", lat=40.2, lon=-70),
        ]
        phrases = [
            "Delta 009",
            "Delta 008",
            "tower 118.1",
            "runway 2R",
            "runway 2 right",
        ]
        ranked = candidates.rank(phrases, traffic, {"DELTA": ["DAL"]}, (40, -70))
        self.assertEqual(ranked, ["Delta 008", "Delta 009"])
        hints, shown = candidates.hints(phrases, ranked, 1, True)
        self.assertEqual(shown, ["Delta 010"])
        self.assertIn("Runways: 2R", hints)
        self.assertNotIn("Delta 009", hints)
        self.assertNotIn("right", hints)

    def test_numeric_and_phrase_scoring(self):
        counts = audio_score.metrics("Delta 123", "Delta one two three")
        self.assertFalse(counts["numeric_exact"])
        self.assertTrue(counts["normalized_numeric_exact"])
        self.assertEqual(counts["normalized_errors"], 0)
        self.assertEqual(
            audio_score.hits(["Delta 12", "Delta 123"], "Delta one two three"),
            {"Delta 123"},
        )

    @patch("multimodal.candidates.airports", return_value={"KABC": (40, -70)})
    @patch("multimodal.candidates.operators", return_value={})
    @patch("multimodal.benchmark.validation")
    @patch("multimodal.request")
    def test_isolated_inputs(self, request, validation, *_):
        pcm = b"\x01\x00" * 1600
        key = hashlib.sha256(pcm).hexdigest()
        utc = "2026-01-01T00:00:00Z"
        validation.return_value = {
            key: dict(text="SECRET", facility="ABC", start_utc=utc)
        }
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            args = SimpleNamespace(
                audio=root,
                baseline=root / "base",
                output=root / "out",
                snapshot=None,
                context=None,
                port=1,
                variants=(*multimodal.VARIANTS, "text", "text-draft"),
                limit=20,
            )
            path = root / (key + ".pcm")
            path.write_bytes(pcm)
            path.with_suffix(".json").write_text(
                json.dumps(dict(start=utc, facility="ABC", airport="KABC", traffic=[]))
            )
            args.baseline.write_text(
                json.dumps(
                    dict(
                        path=path.name,
                        startMs=1767225600000,
                        candidates=["Delta 123"],
                        strength=0,
                        segments=[[0, 100, "DRAFT"]],
                    )
                )
            )
            response = dict(
                choices=[
                    dict(
                        message=dict(content="Hello"),
                        finish_reason="stop",
                        logprobs=dict(content=[dict(token="Hello", logprob=-0.1)]),
                    )
                ]
            )
            request.side_effect = [dict(data=[dict(id="gemma")])] + [response] * 7
            multimodal.run(args)
            for variant, call in zip(
                args.variants, request.call_args_list[1:], strict=True
            ):
                content = call.args[2]["messages"][0]["content"]
                prompt = content[0]["text"]
                self.assertNotIn("SECRET", prompt)
                self.assertEqual(
                    "DRAFT" in prompt,
                    variant in ("draft", "both", "text", "text-draft"),
                )
                self.assertEqual(
                    "Delta 123" in prompt, variant in ("context", "both", "text")
                )
                self.assertEqual("Delta 124" in prompt, variant == "decoy")
                if variant in ("text", "text-draft"):
                    self.assertEqual(len(content), 1)
                else:
                    data = base64.b64decode(content[1]["input_audio"]["data"])
                    with wave.open(io.BytesIO(data)) as file:
                        self.assertEqual(file.getframerate(), 16000)
                        self.assertEqual(file.readframes(1600), pcm)
            draft = root / "qwen.jsonl"
            args.qwen_draft = draft
            args.variants = ["qwen-draft"]
            record = dict(
                path=path.name,
                text="QWEN",
                model="Qwen3-ASR",
                variant="audio",
                shown=[],
            )
            draft.write_text(json.dumps(record))
            request.side_effect = [dict(data=[dict(id="gemma")]), response]
            multimodal.run(args)
            prompt = request.call_args.args[2]["messages"][0]["content"][0]["text"]
            self.assertIn("QWEN", prompt)
            self.assertNotIn("DRAFT", prompt)
            self.assertNotIn("Delta 123", prompt)
            draft.write_text(json.dumps(dict(record, variant="context")))
            request.side_effect = [dict(data=[dict(id="gemma")])]
            with self.assertRaisesRegex(ValueError, "audio-only"):
                multimodal.run(args)
            request.reset_mock()
            path.write_bytes(b"other")
            with self.assertRaises(ValueError):
                multimodal.run(args)
            request.assert_not_called()

    def test_qwen_context_goes_in_system(self):
        system, user = multimodal.messages(True, "clip", "Delta 123", "")
        self.assertEqual(system["role"], "system")
        self.assertIn("Delta 123", system["content"])
        self.assertEqual([x["type"] for x in user["content"]], ["input_audio"])

    def test_scoring_rejects_mismatched_trials(self):
        row = dict(
            model="test",
            variant="context",
            limit=10,
            ranked=["Delta 123"],
            shown=["Delta 123"],
        )
        baseline = {"a": dict(candidates=["Delta 123"])}
        self.assertEqual(
            audio_score.validate_trial({"a": row}, baseline), ("test", "context", 10)
        )
        with self.assertRaisesRegex(ValueError, "Mixed"):
            audio_score.validate_trial(
                {"a": row, "b": dict(row, model="other")}, baseline
            )
        with self.assertRaisesRegex(ValueError, "shortlist"):
            audio_score.validate_trial({"a": dict(row, shown=[])}, baseline)
        with self.assertRaisesRegex(ValueError, "pool"):
            audio_score.validate_trial({"a": dict(row, ranked=[])}, baseline)

    def test_control_prompts(self):
        bare = multimodal.messages(True, "clip", "", "", "bare")
        self.assertEqual(bare[0]["content"], "")
        short = multimodal.messages(False, "clip", "", "", "short")
        self.assertEqual(
            [x["type"] for x in short[0]["content"]], ["input_audio", "text"]
        )

    def test_selective_scores(self):
        omitted = abstention.counts(
            "contact tower 119.2", "contact tower [unintelligible]"
        )
        self.assertEqual(omitted["errors"], 2)
        self.assertIsNone(abstention.summarize(omitted)["covered_wer"])
        self.assertIsNone(abstention.summarize(omitted)["value_precision"])
        other = abstention.counts("contact 119.2", "contact 119.3")
        total = abstention.summarize(omitted + other)
        self.assertEqual(total["coverage"], 0.5)
        self.assertEqual(total["unmatched_values"], 1)
        self.assertAlmostEqual(total["covered_wer"], 1 / 3)
        self.assertEqual(total["value_precision"], 0)

    def test_confidence_alignment(self):
        row = dict(
            raw="Test",
            tokens=[("language", -1), ("<asr_text>", -2), ("Test", -0.5), ("", -1)],
        )
        tokens = abstention.evidence(row)
        self.assertEqual(len(tokens), 1)
        self.assertEqual(tokens[0]["text"], "Test")
        with self.assertRaises(ValueError):
            abstention.evidence(dict(row, raw="wrong"))
        self.assertTrue(
            abstention.rejected(
                dict(text="US air traffic control radio communication.", finish="stop")
            )
        )
        self.assertFalse(
            abstention.rejected(dict(text="Delta 123 good day", finish="stop"))
        )

    def test_normalized_coverage(self):
        for reference, caption in [
            ("tower 119.3", "tower one one niner point three"),
            ("tower one one niner point three", "tower 119.3"),
        ]:
            counts = abstention.summarize(abstention.counts(reference, caption))
            self.assertGreater(counts["wer"], 0)
            self.assertEqual(counts["normalized_wer"], 0)
            self.assertEqual(counts["normalized_covered_wer"], 0)
            self.assertEqual(counts["normalized_numeric_exact"], 1)
        masked = abstention.summarize(
            abstention.counts("heading 123", "heading one [unintelligible] two three")
        )
        self.assertIsNone(masked["normalized_covered_wer"])
        self.assertNotEqual(masked["normalized_wer"], 0)
        self.assertEqual(masked["normalized_numeric_exact"], 0)

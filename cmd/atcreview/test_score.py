import unittest

from phraseology import canonical
from resolve import normalize
from score import compare, fields, predictions


class ScoreTest(unittest.TestCase):
    def test_equivalent_forms(self):
        for spoken, written in [
            ("United four five one zero", "United 4510"),
            ("United forty-five ten", "United 4510"),
            ("descend and maintain five thousand", "descend and maintain 5,000"),
            ("six thousand five hundred", "6500"),
            ("heading two one zero", "heading 210"),
            ("maintain one niner zero knots", "maintain 190 knots"),
            ("runway two seven right", "runway 27R"),
            (
                "contact approach one two four point three five",
                "contact approach 124.350",
            ),
        ]:
            self.assertEqual(normalize(spoken), normalize(written))
            self.assertEqual(canonical(spoken), canonical(written))
        self.assertNotEqual(
            normalize("runway eight right"), normalize("runway eight left")
        )
        self.assertEqual(
            canonical("one more, 10-ten thousand"), "one more, 10-ten thousand"
        )

    def test_matched_comparison(self):
        context = dict(
            operators={"UNITED": ["UAL"]},
            routes=[dict(name="I08R", arrival=False, fixes=[["JELLI", -95, 30]])],
        )
        traffic = [dict(flight="UAL4510", address="123abc", source="ADS-B", delta=0)]
        ref = fields(normalize("United 4510 direct JELLI heading 210"), context)
        hyp = normalize("4510 direct Jelly heading 210")
        counts = compare(ref, fields(hyp, context), fields(hyp, context, traffic))
        self.assertEqual(counts["callsign"]["fixed"], 1)
        self.assertEqual(counts["fix"]["fixed"], 1)
        self.assertEqual(counts["heading"]["raw"], 1)
        self.assertEqual(compare(ref, ref, {})["fix"]["broken"], 1)

    def test_export_integrity(self):
        p = dict(audio="abc", start_utc="t", end_utc="u", raw="hello")
        batch = dict(epoch=0, predictions=[p])
        report = dict(epochs=[batch], history=[{}])
        valid = {"abc": dict(p)}
        self.assertEqual(predictions(report, valid), [{"abc": "hello"}])
        for bad in [[], [p, p], [dict(p, start_utc="x")], [dict(p, audio="train")]]:
            batch["predictions"] = bad
            with self.assertRaises(ValueError):
                predictions(report, valid)

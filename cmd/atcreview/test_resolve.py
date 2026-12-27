import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

import resolve as r

CONTEXT = Path("build/stars/atc_context")
OPS = {
    "UNITED": ["UAL"],
    "AIR SHUTTLE": ["ASH"],
    "RYAN AIR": ["RYA", "RYR"],
    "SPECIAL": [],
}


def plane(flight, address="ace123"):
    return dict(
        flight=flight,
        address=address,
        source="ADS-B",
        delta=0,
        lat=30,
        lon=-95,
        track=90,
    )


class ResolverTest(unittest.TestCase):
    def call(self, text, *traffic):
        return r.identify(r.normalize(text), OPS, traffic)

    def test_glossary(self):
        self.assertEqual(
            r.normalize("instrument landing system glide slope"), "ILS GLIDESLOPE"
        )
        self.assertEqual(
            r.normalize("area navigation G P S runway 18"), "RNAV GPS RUNWAY 18"
        )
        self.assertEqual(r.normalize("intercept localizer"), "INTERCEPT LOCALIZER")
        for text in (
            "I [unintelligible] S approach",
            "contact [unintelligible] 120.5",
            "cross [unintelligible] at 5000",
            "squawk [unintelligible] 2345",
        ):
            self.assertIn("UNINTELLIGIBLE", r.normalize(text))
            self.assertEqual(r.slots(r.normalize(text)), [])

    def test_faa_cues(self):
        def fields(text):
            return [(s["kind"], s["value"]) for s in r.slots(r.normalize(text))]

        self.assertEqual(
            fields(
                "turn twenty degrees left fly heading zero eight zero reduce speed by twenty knots increase speed to 170"
            ),
            [
                ("turn", "left 20"),
                ("heading", "080"),
                ("speed_change", "reduce 20"),
                ("speed", "170"),
            ],
        )
        self.assertEqual(
            fields("cross JELLI at five thousand cleared localizer runway eight right"),
            [("altitude", "5000"), ("approach", "LOC"), ("runway", "08R")],
        )
        self.assertEqual(
            fields("change to my frequency 123.4 squawk code 2345 and ident"),
            [("frequency", "123.4"), ("squawk", "2345")],
        )
        self.assertEqual(fields("at 1400 fly present heading"), [])
        self.assertEqual(fields("climb to reach 8000"), [("altitude", "8000")])
        crossing = "CROSS DEER PARK AT 15000"
        self.assertEqual(r.FIX.findall(crossing), ["DEER PARK"])
        self.assertEqual(fields(crossing), [("altitude", "15000")])
        self.assertEqual(fields("intercept 19 center localizer"), [("runway", "19C")])
        ops = {"REACH": ["RCH"]}
        self.assertNotIn("flight", r.identify("CLIMB TO REACH 8000", ops, []))
        self.assertEqual(r.identify("REACH 8000", ops, [])["flight"], "RCH8000")

    def test_dictionary(self):
        self.assertEqual(self.call("Air Shuttle 6-1-12, descend")["flight"], "ASH6112")
        self.assertEqual(
            self.call("United one two three", plane("DAL123"))["evidence"], []
        )
        self.assertEqual(self.call("Ryan Air 74")["kind"], "ambiguous")
        self.assertEqual(self.call("Ryan Air 74", plane("RYR74"))["flight"], "RYR74")
        self.assertEqual(
            self.call("Special 123", plane("DAL123"))["kind"], "telephony only"
        )

    def test_weak(self):
        traffic = plane("UAL123")
        for text in [
            "heading 123",
            "maintain 123 knots",
            "!",
            "unknown 123E1",
            "unknown 123 miles",
        ]:
            self.assertFalse(self.call(text, traffic))
        self.assertEqual(self.call("unclear 123", traffic)["kind"], "number only")
        self.assertEqual(
            self.call("unclear 123", traffic, plane("DAL123"))["kind"], "ambiguous"
        )
        self.assertEqual(
            self.call("United 123", traffic, plane("UAL123", "ace124"))["kind"],
            "ambiguous",
        )

    def test_bare_flight_number(self):
        united = plane("UAL4510")
        context = dict(operators=OPS, routes=[], telephony={"UAL": "UNITED"})
        for text in ["4510", "four five one zero", "4510 turn heading 270", "KI4510"]:
            call = r.resolve(r.normalize(text), context, [united])["call"]
            self.assertEqual(call["flight"], "UAL4510")
            self.assertEqual(call["spoken"], "United 4510")
            self.assertEqual(call["kind"], "number only")
        for other in [plane("AAL4510", "ace456"), plane("UAL4510", "ace456")]:
            self.assertEqual(self.call("4510", united, other)["kind"], "ambiguous")
        self.assertFalse(self.call("4510", plane("UAL14510"), plane("N4510")))
        self.assertFalse(self.call("FL350", plane("UAL350")))
        self.assertFalse(self.call("AAL4510", united))
        self.assertEqual(self.call("N4510", united)["flight"], "N4510")
        self.assertFalse(self.call("4510", dict(united, source="TAIS")))
        for text in ["4510 feet", "squawk 4510", "maintain 4510", "4510.2"]:
            self.assertFalse(self.call(text, united))

    def test_tail(self):
        for text in [
            "November four Quebec Sierra",
            "Citation for Quebec Sierra",
            "N4QS",
        ]:
            self.assertEqual(self.call(text, plane("N954QS"))["flight"], "N954QS")
        self.assertNotIn(
            "flight",
            self.call("November four Quebec Sierra", plane("N954QS"), plane("N34QS")),
        )

    def test_slots(self):
        values = r.slots(
            r.normalize(
                "descend and maintain five thousand, correction, make that 6,000. Maintain 210, maintain one seven zero knots, cleared ILS runway eight right, contact tower now 125.35"
            )
        )
        self.assertTrue(values[0]["superseded"])
        self.assertEqual(
            [(s["kind"], s["value"]) for s in values[1:]],
            [
                ("altitude", "6000"),
                ("untyped", "210"),
                ("speed", "170"),
                ("approach", "ILS"),
                ("runway", "08R"),
                ("frequency", "125.35"),
            ],
        )
        self.assertEqual(r.slots("SQUAWK 8911 HEADING 999 RUNWAY 44"), [])

    def test_readback(self):
        def row(text):
            return r.resolve(r.normalize(text), dict(operators=OPS, routes=[]), [])

        prior = row("United 21 turn heading 270")
        self.assertTrue(r.readback(prior, row("heading 270, United 21")))
        self.assertFalse(r.readback(prior, row("heading 270, United 22")))
        self.assertFalse(r.readback(prior, row("heading 280, United 21")))
        self.assertFalse(
            r.readback(
                row("United 21 heading 270 maintain 5000"),
                row("heading 270 maintain 6000 United 21"),
            )
        )
        reply = row("heading 270 United 21")
        prior["call"]["evidence"] = [plane("UAL21")]
        reply["call"]["evidence"] = [plane("UAL21", "ace124")]
        self.assertFalse(r.readback(prior, reply))

    def test_locality(self):
        routes = [
            dict(
                name="I08R",
                arrival=False,
                fixes=[["JELLI", -94.9, 30], ["GELLI", -95.1, 30]],
            )
        ]
        self.assertNotIn("fix", r.rank_fix("JELLY", routes, "08R", None))
        p = plane("UAL21")
        self.assertEqual(r.rank_fix("JELLY", routes, "08R", p)["fix"], "JELLI")
        p["track"] = 270
        self.assertEqual(r.rank_fix("JELLY", routes, "08R", p)["fix"], "GELLI")
        self.assertNotIn("fix", r.rank_fix("JELLY", routes, "08L", p))
        self.assertNotIn("fix", r.rank_fix("UNKNOWN", routes, "08R", p))

    @unittest.skipUnless(
        CONTEXT.exists() and shutil.which("zstd"),
        "Build atc_context and install zstd for native check",
    )
    def test_local_archive(self):
        with tempfile.TemporaryDirectory() as folder:
            target = (
                Path(folder)
                / "tais/v1/I90/2026/12/20/23/2300-00000000-0000-0000-0000-000000000000.jsonl.zst"
            )
            target.parent.mkdir(parents=True)
            stamp = "2026-12-20T23:00:00Z"
            records = "".join(
                f"<record><track><trackNum>{i}</trackNum><lat>30</lat><lon>-95.3</lon><mrtTime>{stamp}</mrtTime><status>{status}</status></track><flightPlan><acid>UAL{i}</acid></flightPlan></record>"
                for i, status in enumerate(["active", "coast", "drop"], 1)
            )
            payload = dict(
                version=1,
                facility="I90",
                receivedAt=stamp,
                sequence=1,
                writer="test",
                queue="test",
                encoding="text",
                body=f"<TATrackAndFlightPlan><src>I90</src>{records}</TATrackAndFlightPlan>",
            )
            target.write_bytes(
                subprocess.check_output(
                    ["zstd", "-q", "-c"], input=(json.dumps(payload) + "\n").encode()
                )
            )
            request = dict(
                icao="KIAH",
                facility="I90",
                times=[1797807600000, 1797807630001],
                tais=folder,
                phrases=["UNITED", "NASA"],
            )
            data = json.loads(
                subprocess.check_output(
                    [str(CONTEXT)], input=json.dumps(request).encode()
                )
            )
            self.assertIn("UAL", data["operators"]["UNITED"])
            self.assertEqual(data["telephony"]["UAL"], "UNITED")
            self.assertIn("NASA", data["operators"]["NASA"])
            self.assertTrue(data["routes"])
            self.assertEqual([p["flight"] for p in data["traffic"][0]], ["UAL1"])
            self.assertFalse(data["traffic"][1])

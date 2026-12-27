"""Generate private, review-only suggestions from training drafts and local caches."""

import argparse
from collections import defaultdict
from datetime import datetime
from difflib import SequenceMatcher
from html import escape
import json
import math
from pathlib import Path
import re
import subprocess

import review
from phraseology import DIGITS, canonical, glossary

NATO = dict(
    zip(
        "ALFA BRAVO CHARLIE DELTA ECHO FOXTROT GOLF HOTEL INDIA JULIETT KILO LIMA MIKE NOVEMBER OSCAR PAPA QUEBEC ROMEO SIERRA TANGO UNIFORM VICTOR WHISKEY XRAY YANKEE ZULU".split(),
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ",
    )
)
NATO.update(ALPHA="A", JULIET="J", WHISKY="W")
COMMAND = set(
    "UNINTELLIGIBLE CRUISE EXCEED TURN HEADING MAINTAIN DESCEND CLIMB SPEED REDUCE SQUAWK ALTITUDE CONTACT APPROACH RUNWAY EXPECT DIRECT FLIGHT LEVEL TOWER FREQUENCY DEPARTURE CLEARED CROSS ABOVE BELOW".split()
)


def normalize(text):
    text = re.sub(r"(?<=\d)(?:-|,\s*)(?=\d)", "", text.upper())
    text = canonical(text)
    return glossary(" ".join(re.findall(r"[A-Z0-9]+(?:\.\d+)?", text)))


def mentions(text):
    """Collect spoken operator candidates separately from bare flight numbers."""
    words = text.removeprefix("THE ").split()
    for i, number in enumerate(words):
        if not re.fullmatch(r"\d{1,4}", number):
            continue
        for start in range(max(0, i - 5), i):
            if start and i != len(words) - 1:
                continue
            prefix = words[start:i]
            if start and words[start - 1] == "TO" and prefix == ["REACH"]:
                continue
            if not all(w.isalpha() for w in prefix):
                continue
            yield " ".join(prefix), number, "end" if start else "start"


def flight_number(text):
    # Only use a leading number or a short garbled operator. Do not search
    # through instructions for numbers that happen to match nearby traffic.
    # Whisper can attach an abbreviated operator directly to the digits.
    # Leave full ICAO identifiers, flight levels and US registrations intact.
    words = re.sub(r"^(?!FL|RW)([A-Z]{2})(\d{3,4})\b", r"\1 \2", text).split()
    for i, word in enumerate(words[:4]):
        if word.isalpha():
            continue
        if not re.fullmatch(r"\d{3,4}", word):
            return None
        prefix = words[:i]
        if len(prefix) > 1 and prefix[0] == "TOWER":
            prefix = prefix[1:]
        if COMMAND.intersection(prefix):
            return None
        if i + 1 < len(words) and words[i + 1] in {
            "KNOTS",
            "FEET",
            "MILES",
            "DEGREES",
            "POINT",
            "THOUSAND",
        }:
            return None
        return word
    return None


def identify(text, operators, traffic):
    def result(candidates, kind, side):
        matches = [p for p in traffic if p["flight"] in candidates]
        ids = {p["flight"] for p in matches} or set(candidates)
        if len(ids) != 1 or len({p["address"] for p in matches}) > 1:
            return dict(kind="ambiguous", candidates=sorted(ids))
        code = next(iter(ids))
        return dict(
            flight=code,
            kind=kind,
            side=side,
            evidence=sorted(matches, key=lambda p: abs(p["delta"])),
        )

    for phrase, num, side in mentions(text):
        if phrase in operators:
            codes = operators[phrase]
            if not codes:
                return dict(kind="telephony only", operator=phrase)
            return result([c + num for c in codes], "FAA", side)

    # A shortened US registration needs a unique nearby tail, including its letters.
    tokens = text.split()
    tail = (
        tokens
        and re.fullmatch(r"N[1-9]\d{0,4}[A-Z]{0,2}", tokens[0])
        and len(tokens[0]) <= 6
    )
    if tail or tokens[:1] in (["NOVEMBER"], ["CITATION"], ["CESSNA"], ["PIPER"]):
        suffix = tokens[0][1:] if tail else ""
        for t in tokens[1:]:
            if tail:
                break
            part = NATO.get(
                t, DIGITS.get(t, "4" if t == "FOR" else t if t.isdigit() else "")
            )
            if not part:
                break
            suffix += part
        if re.fullmatch(r"\d{1,4}[A-Z]{1,2}", suffix) and len(suffix) >= 3:
            ids = {
                p["flight"]
                for p in traffic
                if re.fullmatch(r"N[1-9]\d{0,4}[A-Z]{0,2}", p["flight"])
                and p["flight"].endswith(suffix)
            }
            if ids:
                return result(
                    ids,
                    "registration" if tail and ids == {tokens[0]} else "tail suffix",
                    "start",
                )
        if tail:
            return result([tokens[0]], "registration", "start")
    if num := flight_number(text):
        ids = {
            p["flight"]
            for p in traffic
            if re.fullmatch("[A-Z]{3,4}" + num, p["flight"])
        }
        if any(
            p["flight"] in ids and p["source"] in ("ADS-B", "ADS-R") for p in traffic
        ):
            return result(ids, "number only", "start")
    return {}


FIX_NAME = (
    r"(?:(?:(?<=CROSS )|(?<=CROSS AT ))[A-Z]{3,12} (?!VOR\b|MAINTAIN\b|HEADING\b|SQUAWK\b|RUNWAY\b|SPEED\b|ALTIMETER\b)"
    r"[A-Z]{3,12}(?= AT\b| \d{4,5}\b)|[A-Z]{3,12})"
)

SLOTS = re.compile(
    r"\b(?:"
    r"(?P<correction>CORRECTION|MAKE THAT)(?! \d{4,5}\b)|"
    r"(?:RUNWAY|INTERCEPT(?= \d{1,2}(?: ?(?:LEFT|RIGHT|CENTER|[LCR]))? LOCALIZER\b)) (?P<runway>0?[1-9]|[12]\d|3[0-6])(?: ?(?P<side>LEFT|CENTER|RIGHT|[LCR]))?|"
    r"(?P<approach>ILS|RNAV|VISUAL|GPS|LOC|VOR|LDA)(?: GPS| DME)?(?: [XYZ])?(?= (?:APPROACH|RUNWAY)\b)|"
    r"HEADING (?P<heading>\d{3})|"
    r"SQUAWK (?:CODE )?(?P<squawk>[0-7]{4})|"
    r"(?:FLIGHT LEVEL |FL ?)(?P<level>\d{2,3})|"
    r"(?:CONTACT|MONITOR|CHANGE TO MY FREQUENCY|DEPARTURE FREQUENCY) (?:(?!UNINTELLIGIBLE\b|HEADING\b|MAINTAIN\b|SQUAWK\b)[A-Z]+ ){0,4}(?P<frequency>1\d\d\.\d{1,3})|"
    r"TURN (?P<turn>\d{1,3}) DEGREES (?:LEFT|RIGHT)|"
    r"(?:REDUCE|INCREASE) SPEED (?:BY )?(?P<speed_change>\d{1,3}) KNOTS|"
    r"(?P<speed>\d{2,3}) KNOTS|(?:REDUCE SPEED TO|SPEED|INCREASE SPEED TO) (?P<assigned>\d{2,3})|"
    r"(?P<instruction>(?:DESCEND|CLIMB) (?:AND MAINTAIN|TO REACH|TO LEAVE|TO)|MAINTAIN|CRUISE|CROSS(?: AT)? (?!RUNWAY\b)"
    + FIX_NAME
    + r"(?: VOR)? AT|AT OR ABOVE|AT OR BELOW|MAKE THAT|CORRECTION) (?P<number>\d{2,5})"
    r")\b"
)


def slots(text):
    out = []
    correct = False
    for m in SLOTS.finditer(text):
        kind = m.lastgroup
        value = m[kind]
        if kind == "correction":
            correct = True
            continue
        if kind in ("side", "runway"):
            kind = "runway"
            value = m["runway"].zfill(2) + (m["side"] or "")[:1]
        elif kind == "number":
            if text[m.end() :].startswith(" KNOTS"):
                kind = "speed"
            elif len(value) >= 4 or (
                len(value) == 3 and text[m.end() :].startswith(" FEET")
            ):
                kind = "altitude"
            else:
                kind = "untyped"
        elif kind == "assigned":
            kind = "speed"
        elif kind == "heading" and not 1 <= int(value) <= 360:
            continue
        elif kind == "frequency" and not 118 <= float(value) < 137:
            continue
        if kind == "turn":
            value = m[0].split()[-1].lower() + " " + value
        elif kind == "speed_change":
            value = m[0].split()[0].lower() + " " + value
        if correct or m["instruction"] in ("CORRECTION", "MAKE THAT"):
            for prev in reversed(out):
                if prev["kind"] == kind:
                    prev["superseded"] = True
                    break
            correct = False
        out.append(dict(kind=kind, value=value))
    return out


FIX = re.compile(
    r"\b(?:DIRECT|CROSS(?: AT)?(?! RUNWAY\b)|MILES FROM|KNOTS(?: OR GREATER)? TO|AFTER PASSING|AFTER|AT(?= [A-Z]+ CLEAR)) ("
    + FIX_NAME
    + r")\b"
)


def sounds(word):
    word = re.sub("G(?=[EI])", "J", word.replace("Y", "I").replace("PH", "F"))
    return re.sub(r"(.)\1+", r"\1", word)


def rank_fix(word, routes, runway, plane):
    # Compare pronunciations first. Proximity alone cannot supply a missing fix.
    spoken = sounds(word)
    candidates = {}
    for route in routes:
        if runway and (route["arrival"] or not route["name"][1:].startswith(runway)):
            continue
        for name, lon, lat in route["fixes"]:
            if not re.fullmatch("[A-Z]{3,5}", name) or name in candidates:
                continue
            key = sounds(name)
            similarity = SequenceMatcher(None, spoken, key).ratio()
            consonants = re.sub("[AEIOU]", "", spoken)
            if len(consonants) >= 3 and consonants == re.sub("[AEIOU]", "", key):
                similarity = max(similarity, 0.9)
            if similarity < 0.72:
                continue
            score = similarity + (0.16 if name == word else 0)
            if plane:
                x = (lon - plane["lon"]) * 60 * math.cos(math.radians(lat))
                y = (lat - plane["lat"]) * 60
                distance = math.hypot(x, y)
                score -= min(distance / 200, 0.25)
                if plane["track"] >= 0:
                    t = math.radians(plane["track"])
                    ahead = x * math.sin(t) + y * math.cos(t)
                    if ahead < -2:
                        score -= 0.14
            candidates[name] = score
    ranked = sorted(candidates, key=lambda k: (-candidates[k], k))
    result = dict(spoken=word, candidates=ranked[:3])
    if (
        ranked
        and candidates[ranked[0]] >= 0.65
        and (len(ranked) == 1 or candidates[ranked[0]] - candidates[ranked[1]] > 0.06)
    ):
        result["fix"] = ranked[0]
    return result


def resolve(text, context, traffic):
    call = identify(text, context["operators"], traffic)
    if call.get("kind") == "number only":
        flight = call["flight"]
        prefix = flight.rstrip("0123456789")
        name = context.get("telephony", {}).get(prefix)
        if name:
            call["spoken"] = name.title() + " " + flight[len(prefix) :]
    evidence = call.get("evidence")
    plane = evidence[0] if evidence and call["kind"] != "number only" else None
    values = slots(text)
    runways = {
        s["value"] for s in values if s["kind"] == "runway" and not s.get("superseded")
    }
    runway = next(iter(runways)) if len(runways) == 1 else ""
    fixes = [
        rank_fix(word, context["routes"], runway, plane)
        for word in FIX.findall(text)
        if word not in COMMAND
    ]
    return dict(call=call, slots=values, fixes=fixes, nearby=len(traffic))


def readback(previous, current):
    a, b = previous["call"], current["call"]
    if not (
        a.get("flight")
        and a["flight"] == b.get("flight")
        and a["side"] == "start"
        and b["side"] == "end"
        and "number only" not in (a["kind"], b["kind"])
    ):
        return False

    def values(row):
        return {
            (s["kind"], s["value"])
            for s in row["slots"]
            if not s.get("superseded") and s["kind"] != "untyped"
        }

    addresses = {p["address"] for call in (a, b) for p in call["evidence"]}
    if len(addresses) > 1:
        return False
    before, after = values(previous), values(current)
    shared = {k for k, _ in before} & {k for k, _ in after}
    return bool(shared) and not any(k in shared for k, _ in before ^ after)


def load_context(args, rows, texts):
    request = dict(
        icao=rows[0]["icao"],
        facility=rows[0]["facility"],
        adsb=str(args.adsb),
        tais=str(args.tais or ""),
        phrases=sorted({phrase for text in texts for phrase, *_ in mentions(text)}),
        times=[
            round(
                datetime.fromisoformat(
                    r["source_utc"].replace("Z", "+00:00")
                ).timestamp()
                * 1000
                + 500 * (r["start"] + r["end"]) / r["rate"]
            )
            for r in rows
        ],
    )
    return json.loads(
        subprocess.check_output([str(args.context)], input=json.dumps(request).encode())
    )


def recording(args, rows, drafts):
    rows.sort(key=lambda r: r["start"])
    texts = [normalize(drafts.get(r["id"], "")) for r in rows]
    context = load_context(args, rows, texts)
    previous = None
    for i, (r, text, traffic) in enumerate(
        zip(rows, texts, context["traffic"], strict=True)
    ):
        if r["id"] not in drafts:
            previous = None
            continue
        row = dict(
            id=r["id"],
            utc=r["utc"],
            icao=r["icao"],
            draft=drafts[r["id"]],
            **resolve(text, context, traffic),
        )
        if (
            previous
            and 0 <= r["start"] - rows[i - 1]["end"] <= 35 * r["rate"]
            and r.get("ordinal", i) == rows[i - 1].get("ordinal", i - 1) + 1
            and readback(previous, row)
        ):
            row["possible_readback_of"] = previous["id"]
        yield row
        previous = row


def report(rows):
    yield """<!doctype html><meta charset="utf-8"><title>REDS · Draft context</title>
<style>body{max-width:56rem;margin:3rem auto;background:#14222c;color:#eef;font:16px/1.5 system-ui}article{padding:1em;border-top:1px solid #456}small{color:#abd}b{color:#8edfc1}</style>
<h1>Draft context</h1><p>Training clips only. Nearby traffic is partial and does not establish who transmitted. All suggestions require review.</p>"""
    for r in rows:
        a = r["call"]
        sources = ", ".join(
            f"{p['source']} {p['delta'] / 1000:+.1f}s" for p in a.get("evidence", [])
        )
        label = " · ".join(
            filter(
                None,
                [
                    a.get("flight", " / ".join(a.get("candidates", []))),
                    a.get("spoken"),
                    a.get("kind", "unresolved"),
                    sources,
                ],
            )
        )
        detail = [
            s["kind"] + " " + s["value"] for s in r["slots"] if not s.get("superseded")
        ]
        detail.extend(f["spoken"] + " → " + f.get("fix", "?") for f in r["fixes"])
        if "possible_readback_of" in r:
            detail.append("Possible readback")
        yield f"<article><small>{escape(r['icao'])} {escape(r['utc'])}</small><br><b>{escape(label)}</b><p>{escape(r['draft'])}</p>{escape(' · '.join(detail))}</article>"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, default=Path(".atcreview"))
    parser.add_argument("--context", type=Path, default=Path("build/stars/atc_context"))
    parser.add_argument(
        "--adsb", type=Path, default=Path.home() / "Library/Caches/STARS/adsb/v1"
    )
    parser.add_argument("--tais", type=Path, help="Local directory containing tais/v1")
    parser.add_argument("--session", default="", help="Recording SHA-256 prefix")
    args = parser.parse_args()
    drafts = {r["id"]: r["draft"] for r in review.read(args.data / "drafts.jsonl")}
    sessions = defaultdict(list)
    for r in review.clips(args.data):
        if r["split"] == "train" and r["session"].startswith(args.session):
            sessions[r["session"]].append(r)
    results = [
        row
        for rows in sessions.values()
        if any(r["id"] in drafts for r in rows)
        for row in recording(args, rows, drafts)
    ]
    if not results:
        parser.error("No matching training drafts")
    review.write(args.data / "suggestions.jsonl", review.jsonl(results))
    review.write(args.data / "suggestions.html", "\n".join(report(results)).encode())
    print(len(results), "suggestions in", args.data / "suggestions.html")


if __name__ == "__main__":
    main()

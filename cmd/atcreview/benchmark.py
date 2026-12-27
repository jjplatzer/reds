"""Prepare validation-only audio and time-matched evidence for stt_check."""

import argparse
import hashlib
import json
import re
from collections import Counter, defaultdict
from pathlib import Path
import zipfile

import resolve
import score


def validation(snapshot):
    with snapshot.open("rb") as source:
        digest = hashlib.file_digest(source, "sha256").hexdigest()
    if snapshot.stem != "whisper-" + digest:
        raise ValueError("Snapshot checksum mismatch")
    with zipfile.ZipFile(snapshot) as archive:
        manifest = json.loads(archive.read("manifest.json"))
        if manifest["pilot"]:
            raise ValueError("Expected a non-pilot validation snapshot")
        valid = {r["audio"]: r for r in manifest["clips"] if r["split"] == "validation"}
        if not valid:
            raise ValueError("No validation clips")
        return valid


def prepare(args):
    valid = validation(args.snapshot)
    with zipfile.ZipFile(args.snapshot) as archive:
        groups = score.sessions(args.data, valid, None)
        args.output.mkdir(mode=0o700, parents=True, exist_ok=False)
        for group in groups:
            group.sort(key=lambda r: r["start"])
            # No labels or recognized phrases are inputs to the decoder.
            evidence = resolve.load_context(args, group, [])
            for row, traffic in zip(group, evidence["traffic"], strict=True):
                key = row["audio"]
                pcm = archive.read(key + ".pcm")
                if hashlib.sha256(pcm).hexdigest() != key:
                    raise ValueError("Audio mismatch")
                (args.output / (key + ".pcm")).write_bytes(pcm)
                (args.output / (key + ".json")).write_text(
                    json.dumps(
                        dict(
                            airport=row["icao"],
                            facility=row["facility"],
                            start=row["utc"],
                            traffic=traffic,
                        )
                    )
                )
    print(len(valid), "validation clips")


def tokens(text):
    return re.findall("[a-z0-9]+", re.sub(r"(?<=\d),(?=\d)|'", "", text.lower()))


def numbers(words):
    return [word for word in words if any(c.isdigit() for c in word)]


def read_run(path, valid):
    result = {}
    for line in path.read_text().splitlines():
        row = json.loads(line)
        key = Path(row["path"]).stem
        if key in result or key not in valid:
            raise ValueError("Duplicate or unknown clip")
        result[key] = row
    if result.keys() != valid.keys():
        raise ValueError("Incomplete validation run")
    return result


def score_shift(before, after):
    """Compare only shared decoded prefixes, stopping at the first divergence."""

    def stream(row):
        for segment in row["diagnostics"]:
            yield from segment["tokens"]

    for old, new in zip(stream(before), stream(after)):
        if old["id"] != new["id"]:
            break
        if abs(old["p"] - new["p"]) > 1e-5:
            return True
    return False


def compare(snapshot, baseline, boosted):
    valid = validation(snapshot)
    before, after = (read_run(p, valid) for p in (baseline, boosted))
    if len({(r["strength"], r.get("opener", 0)) for r in after.values()}) != 1:
        raise ValueError("Mixed boost strengths")
    counts = Counter()
    for key, ref in valid.items():
        a, b = before[key], after[key]
        if (
            a["strength"] != 0
            or a.get("opener", 0) != 0
            or (b["strength"] <= 0 and b.get("opener", 0) <= 0)
            or a["candidates"] != b["candidates"]
            or a["startMs"] != b["startMs"]
        ):
            raise ValueError("Expected matched baseline and boosted context")
        texts = [ref["text"]] + [" ".join(s[2] for s in r["segments"]) for r in (a, b)]
        truth, raw, hyp = map(tokens, texts)
        first, last = (score.distance(truth, t) for t in (raw, hyp))
        digits = list(map(numbers, (truth, raw, hyp)))
        counts.update(
            numeric_clips=bool(digits[0]),
            numeric_before=bool(digits[0]) and digits[0] == digits[1],
            numeric_after=bool(digits[0]) and digits[0] == digits[2],
            probability_shift=score_shift(a, b),
            clips=1,
            words=len(truth),
            baseline_errors=first,
            boosted_errors=last,
            changed=raw != hyp,
            improved=last < first,
            worse=last > first,
            empty_before=not raw,
            empty_after=not hyp,
        )
        # Compare whole phrases, never a substring such as 12 in 123.
        normalized = [" " + resolve.normalize(t) + " " for t in texts]
        candidates = {" " + resolve.normalize(p) + " " for p in b["candidates"]}
        hits = [{p for p in candidates if p in text} for text in normalized]
        missing = hits[0] - hits[2]
        new = hits[2] - hits[1]
        suspect = new - hits[0]
        counts.update(
            reference_phrases=len(hits[0]),
            matched_before=len(hits[0] & hits[1]),
            matched_after=len(hits[0] & hits[2]),
            recovered=len(new & hits[0]),
            lost=len(missing & hits[1]),
            possible_phantoms=len(suspect),
            possible_phantom_clips=bool(suspect),
        )
        if raw != hyp or suspect:
            print(
                json.dumps(
                    dict(
                        audio=key,
                        reference=texts[0],
                        baseline=texts[1],
                        boosted=texts[2],
                        suspect=sorted(suspect),
                    )
                )
            )
    for name in ("baseline", "boosted"):
        counts[name + "_wer"] = counts[name + "_errors"] / counts["words"]
    counts["possible_phantom_rate"] = counts["possible_phantom_clips"] / counts["clips"]
    print(json.dumps(counts))


def active_fields(row, variant):
    fields = defaultdict(list)
    for entry in row["diagnostics"]:
        for field in entry[variant]["fields"]:
            if not field["superseded"]:
                kind, value = field["kind"], field["value"]
                # Equal magnitudes in opposite directions are different instructions.
                if kind == "turn":
                    value = field["action"].split()[-1] + " " + value
                elif kind == "speed_change":
                    value = field["action"].split()[0] + " " + value
                fields[kind].append(value)
    return dict(fields)


def interpretations(args):
    """Compare native value lists against independently parsed validation labels."""
    valid = validation(args.snapshot)
    results = read_run(args.output, valid)
    totals = defaultdict(Counter)
    # The recognizer already finished. Only dictionary lookups are needed
    # to parse the human references, never radar-assisted reference labels.
    args.adsb = ""
    args.tais = None
    for rows in score.sessions(args.data, valid, None):
        rows.sort(key=lambda r: r["start"])
        labels = [resolve.normalize(valid[r["audio"]]["text"]) for r in rows]
        context = resolve.load_context(args, rows, labels)
        for clip, label in zip(rows, labels, strict=True):
            row = results[clip["audio"]]
            ref = score.fields(label, context)
            literal = active_fields(row, "literal")
            assisted = active_fields(row, "interpretation")
            for key, counts in score.compare(ref, literal, assisted).items():
                totals[key].update(counts)
    print(json.dumps(dict(clips=len(results), fields=totals), sort_keys=True, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("snapshot", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--data", type=Path, default=Path(".atcreview"))
    parser.add_argument("--context", type=Path, default=Path("build/stars/atc_context"))
    parser.add_argument(
        "--adsb", type=Path, default=Path.home() / "Library/Caches/STARS/adsb/v1"
    )
    parser.add_argument("--tais", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--interpretations",
        action="store_true",
        help="Score stt_check --replay output against the validation snapshot",
    )
    mode.add_argument(
        "--compare",
        type=Path,
        metavar="BOOSTED_JSONL",
        help="Treat output as the baseline JSONL and print paired changes",
    )
    args = parser.parse_args()
    if args.interpretations:
        interpretations(args)
    elif args.compare:
        compare(args.snapshot, args.output, args.compare)
    else:
        prepare(args)

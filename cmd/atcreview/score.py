"""Score private validation predictions with and without REDS context."""

import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import zipfile

import resolve
import review


def predictions(report, valid):
    epochs = []
    for i, batch in enumerate(report["epochs"]):
        rows = batch["predictions"]
        texts = {p["audio"]: p["raw"] for p in rows}
        if (
            batch["epoch"] != i
            or len(texts) != len(rows)
            or texts.keys() != valid.keys()
        ):
            raise ValueError(
                "Incomplete, duplicated or mismatched validation predictions"
            )
        for p in rows:
            if any(p[k] != valid[p["audio"]][k] for k in ("start_utc", "end_utc")):
                raise ValueError("Validation timing changed")
        epochs.append(texts)
    if not epochs or len(epochs) != len(report["history"]):
        raise ValueError("Missing epochs")
    return epochs


def sessions(root, valid, pilot):
    # Recover the original recording metadata by PCM hash, independent of edits
    # to reviews since export. Never load test audio or live label text.
    groups = defaultdict(list)
    for clip in review.clips(root):
        if clip["split"] != "validation" and not (
            pilot and clip["split"] == "train" and clip["facility"] == pilot
        ):
            continue
        pcm = review.samples(root, clip, clip["start"], clip["end"])
        key = hashlib.sha256(pcm).hexdigest()
        if (
            key in valid
            and clip["facility"] == valid[key]["facility"]
            and clip["utc"] == valid[key]["start_utc"]
        ):
            groups[clip["session"]].append(dict(clip, audio=key))
    if Counter(r["audio"] for rows in groups.values() for r in rows) != Counter(
        valid.keys()
    ):
        raise ValueError("Local recordings do not match validation snapshot")
    return groups.values()


def fields(text, context, traffic=None):
    """References and unassisted outputs get literal fixes and FAA lookup only."""
    values = defaultdict(list)
    if traffic is None:
        call = resolve.identify(text, context["operators"], [])
        values["fix"] = [
            w for w in resolve.FIX.findall(text) if w not in resolve.COMMAND
        ]
    else:
        candidate = resolve.resolve(text, context, traffic)
        call = candidate["call"]
        values["fix"] = [f.get("fix", f["spoken"]) for f in candidate["fixes"]]
    if "flight" in call:
        values["callsign"] = [call["flight"]]
    for slot in resolve.slots(text):
        if not slot.get("superseded") and slot["kind"] != "untyped":
            values[slot["kind"]].append(slot["value"])
    return {k: v for k, v in values.items() if v}


def compare(ref, raw, assisted):
    # Missing reference fields can mean a parser miss. Keep extra proposals
    # separate instead of counting every unmatched field as a false positive.
    result = {}
    for key in ref.keys() | raw.keys() | assisted.keys():
        if key not in ref:
            result[key] = Counter(
                extra_raw=int(key in raw), extra_context=int(key in assisted)
            )
            continue
        before = raw.get(key) == ref[key]
        after = assisted.get(key) == ref[key]
        result[key] = Counter(
            total=1,
            raw=int(before),
            context=int(after),
            fixed=int(after and not before),
            broken=int(before and not after),
        )
    return result


def distance(a, b):
    cost = list(range(len(b) + 1))
    for i, x in enumerate(a, 1):
        row = [i]
        for j, y in enumerate(b, 1):
            row.append(min(row[-1] + 1, cost[j] + 1, cost[j - 1] + (x != y)))
        cost = row
    return cost[-1]


def score(args):
    report = json.loads(args.predictions.read_text())
    digest = report["settings"]["snapshot"]
    if not re.fullmatch("[0-9a-f]{64}", digest):
        raise ValueError("Invalid snapshot ID")
    with (args.data / f"whisper-{digest}.zip").open("rb") as f:
        if hashlib.file_digest(f, "sha256").hexdigest() != digest:
            raise ValueError("Snapshot checksum mismatch")
        with zipfile.ZipFile(f) as archive:
            manifest = json.loads(archive.read("manifest.json"))
    valid = {r["audio"]: r for r in manifest["clips"] if r["split"] == "validation"}
    epochs = predictions(report, valid)
    scores = [defaultdict(lambda: defaultdict(Counter)) for _ in epochs]
    for rows in sessions(args.data, valid, manifest["pilot"]):
        rows.sort(key=lambda r: r["start"])
        texts = [
            [resolve.normalize(src[r["audio"]]) for r in rows]
            for src in [{k: v["text"] for k, v in valid.items()}, *epochs]
        ]
        # Batch dictionary lookups across epochs. Exact lookups never alter the
        # candidate set for another phrase. Decode surveillance once per session.
        context = resolve.load_context(
            args, rows, [t for group in texts for t in group]
        )
        for i, (r, traffic) in enumerate(zip(rows, context["traffic"], strict=True)):
            reference = texts[0][i]
            ref = fields(reference, context)
            for totals, group in zip(scores, texts[1:], strict=True):
                hyp = group[i]
                counts = compare(
                    ref, fields(hyp, context), fields(hyp, context, traffic)
                )
                numbers = re.findall(r"\d+(?:\.\d+)?", reference)
                counts["normalized"] = Counter(
                    clips=1,
                    with_traffic=int(bool(traffic)),
                    words=len(reference.split()),
                    errors=distance(reference.split(), hyp.split()),
                    numeric_clips=int(bool(numbers)),
                    numeric_exact=int(
                        bool(numbers) and numbers == re.findall(r"\d+(?:\.\d+)?", hyp)
                    ),
                )
                for site in ("overall", r["facility"]):
                    for key, values in counts.items():
                        totals[site][key].update(values)
    for totals in scores:
        for metrics in totals.values():
            counts = metrics["normalized"]
            counts["wer"] = counts["errors"] / max(1, counts["words"])
    return [dict(epoch=i, metrics=x) for i, x in enumerate(scores)]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("predictions", type=Path)
    parser.add_argument("--data", type=Path, default=Path(".atcreview"))
    parser.add_argument("--context", type=Path, default=Path("build/stars/atc_context"))
    parser.add_argument(
        "--adsb", type=Path, default=Path.home() / "Library/Caches/STARS/adsb/v1"
    )
    parser.add_argument("--tais", type=Path)
    args = parser.parse_args()
    print(json.dumps(score(args), indent=2, sort_keys=True))

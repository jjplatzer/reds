"""Score matched Qwen windows via native REDS normalization and interpretation."""

import argparse
from collections import Counter, defaultdict
from datetime import datetime
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

import abstention
import benchmark
import score
import windows

GATES = ("raw", "0.05", "0.2", "0.3")


def context_files(folder, valid):
    result = {}
    for key, ref in valid.items():
        path = folder / (key + ".pcm")
        data = json.loads(path.with_suffix(".json").read_text())
        if (
            hashlib.sha256(path.read_bytes()).hexdigest() != key
            or data["start"] != ref["start_utc"]
            or data["facility"] != ref["facility"]
        ):
            raise ValueError("Mismatched target audio or context")
        result[key] = dict(
            path=str(path),
            startMs=round(datetime.fromisoformat(data["start"]).timestamp() * 1000),
        )
    return result


def replay(check, files, batches):
    # Batch all texts for a given target together so that every alternative
    # sees the same traffic snapshot and the same catalogue.
    with tempfile.TemporaryDirectory() as temp:
        path = Path(temp) / "inputs.jsonl"
        with path.open("w") as out:
            for key, batch in batches.items():
                row = dict(
                    **files[key],
                    segments=[[0, 0, d["raw"]] for d in batch],
                    diagnostics=batch,
                )
                print(json.dumps(row), file=out)
        output = subprocess.check_output([str(check), "--replay", str(path)])
    return {
        Path(row["path"]).stem: row["diagnostics"]
        for row in map(json.loads, output.splitlines())
    }


def captions(check, files, run):
    diagnostics = replay(
        check,
        files,
        {
            k: [dict(raw=r["raw"], tokens=abstention.evidence(r))]
            for k, r in run.items()
        },
    )
    result = {}
    for key, row in run.items():
        levels = {"raw": row["text"]}
        for t in GATES[1:]:
            levels[t] = (
                abstention.MARKER
                if abstention.rejected(row)
                else diagnostics[key][0]["captions"][t]
            )
        result[key] = levels
    return result


def parse_texts(check, files, texts):
    # Parse spans separately. Masked digits must never join into a new number.
    batches = {}
    for k, variants in texts.items():
        batches[k] = [
            dict(
                raw=part,
                tokens=[],
                allowCallsignCorrection=i == 0 and name not in ("ref", "prior"),
            )
            for name, text in variants.items()
            for i, part in enumerate(text.split(abstention.MARKER))
        ]
    results = replay(check, files, batches)
    parsed = {}
    for k, variants in texts.items():
        entries = iter(results[k])
        parsed[k] = {}
        for name, text in variants.items():
            spans = [next(entries) for _ in text.split(abstention.MARKER)]
            parsed[k][name] = dict(
                text=text,
                # Keep the original text and words for acoustic scoring.
                display=abstention.MARKER.join(
                    span.get("display", part)
                    for span, part in zip(spans, text.split(abstention.MARKER))
                ),
                hints=[
                    span["interpretation"]["summary"]
                    for span in spans
                    if span["interpretation"].get("summary")
                ],
                words=[word[0] for span in spans for word in span["literal"]["words"]],
                literal=benchmark.active_fields(dict(diagnostics=spans), "literal"),
                context=benchmark.active_fields(
                    dict(diagnostics=spans), "interpretation"
                ),
            )
    return parsed


def changes(ref, hyp, base, extract):
    expected = Counter(extract(ref))
    unmatched = Counter(extract(hyp)) - expected
    added = unmatched - (Counter(extract(base)) - expected)
    return list(unmatched.elements()), list(added.elements())


def values(row):
    return benchmark.numbers(row["words"])


def calls(row):
    return row["context"].get("callsign", [])


def measure(ref, hyp, base):
    unmatched, added = changes(ref, hyp, base, values)
    suspect, added_calls = changes(ref, hyp, base, calls)
    complete = bool(hyp["words"]) and abstention.MARKER not in hyp["text"]
    errors = score.distance(ref["words"], hyp["words"])
    counts = Counter(
        clips=1,
        words=len(ref["words"]),
        errors=errors,
        blank=not hyp["words"],
        complete=complete,
        covered_words=len(ref["words"]) if complete else 0,
        covered_errors=errors if complete else 0,
        reference_values=len(values(ref)),
        emitted_values=len(values(hyp)),
        unmatched_values=len(unmatched),
        new_unmatched=len(added),
        new_calls=len(added_calls),
        numeric_clips=bool(values(ref)),
        numeric_exact=bool(values(ref)) and values(ref) == values(hyp),
        recovered_blank=not base["words"] and bool(hyp["words"]),
        lost_to_blank=bool(base["words"]) and not hyp["words"],
    )
    fields = score.compare(ref["literal"], hyp["literal"], hyp["context"])
    return (
        counts,
        fields,
        dict(
            unmatched=unmatched,
            added=added,
            suspect_calls=suspect,
            added_calls=added_calls,
        ),
    )


def summary(total):
    def ratio(a, b):
        return a / b if b else None

    good = total["emitted_values"] - total["unmatched_values"]
    return dict(
        total,
        nwer=ratio(total["errors"], total["words"]),
        complete_nwer=ratio(total["covered_errors"], total["covered_words"]),
        precision=ratio(good, total["emitted_values"]),
        recall=ratio(good, total["reference_values"]),
    )


def evaluate(args):
    valid = benchmark.validation(args.snapshot)
    groups = {"all": valid}
    for key, r in valid.items():
        groups.setdefault(r["facility"], {})[key] = r
    if args.prior:
        prior = benchmark.validation(args.prior)
        if not prior.keys() <= valid.keys():
            raise ValueError("Earlier split is not a subset")
        groups["prior"] = prior
    files = context_files(args.context, valid)
    runs = {
        ms: benchmark.read_run(args.runs / f"{ms}.jsonl", valid) for ms in args.widths
    }
    if (
        0 not in runs
        or len({r["model"] for run in runs.values() for r in run.values()}) != 1
    ):
        raise ValueError("Need a matched zero-padding control and one model")
    for meta, _ in windows.windows(args.data, valid, args.widths, args.neighbors):
        row = runs[meta["padding_ms"]][Path(meta["path"]).stem]
        if any(row[k] != v for k, v in meta.items()):
            raise ValueError("Window metadata or hash changed")
    texts = {k: {"ref": r["text"]} for k, r in valid.items()}
    for key, ref in groups.get("prior", {}).items():
        texts[key]["prior"] = ref["text"]
    for ms, run in runs.items():
        for key, levels in captions(args.check, files, run).items():
            for level, text in levels.items():
                texts[key][ms, level] = text
    parsed = parse_texts(args.check, files, texts)
    for name, group in groups.items():
        for ms in runs:
            for level in GATES:
                total = Counter()
                fields = defaultdict(Counter)
                legacy = Counter()
                for key in group:
                    data = parsed[key]
                    ref = data["prior" if name == "prior" else "ref"]
                    hyp = data[ms, level]
                    counts, comparison, flags = measure(ref, hyp, data[0, level])
                    total.update(counts)
                    legacy.update(abstention.counts(ref["text"], hyp["text"]))
                    for kind, stats in comparison.items():
                        fields[kind].update(stats)
                    if name == "all":
                        print(
                            json.dumps(
                                dict(audio=key, padding=ms, gate=level, **hyp, **flags)
                            )
                        )
                print(
                    json.dumps(
                        dict(
                            group=name,
                            padding=ms,
                            gate=level,
                            metrics=summary(total),
                            python_metrics=abstention.summarize(legacy),
                            fields=fields,
                        )
                    )
                )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("snapshot", type=Path)
    parser.add_argument("context", type=Path)
    parser.add_argument("runs", type=Path)
    parser.add_argument("--prior", type=Path)
    parser.add_argument("--check", type=Path, default=Path("build/stt/stt_check"))
    parser.add_argument("--neighbors", type=Path)
    parser.add_argument("--data", type=Path, default=Path(".atcreview"))
    parser.add_argument("--widths", type=int, nargs="+", default=[0, 250, 600])
    evaluate(parser.parse_args())

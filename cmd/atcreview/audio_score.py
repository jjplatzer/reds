"""Score completed audio trials offline. Never send labels to the server."""

import argparse
from collections import Counter
import json
from pathlib import Path
import statistics
import subprocess
import tempfile

import benchmark
import candidates
import resolve
import score


def hits(phrases, text):
    normalized = " " + resolve.normalize(text) + " "
    return {p for p in phrases if " " + resolve.normalize(p) + " " in normalized}


def metrics(reference, hypothesis, *, normalized_pair=None):
    result = {}
    raw = (reference, hypothesis)
    if normalized_pair is None:
        normalized_pair = tuple(map(resolve.normalize, raw))
    for prefix, pair in [("", raw), ("normalized_", normalized_pair)]:
        truth, predicted = map(benchmark.tokens, pair)
        digits = benchmark.numbers(truth)
        result[prefix + "words"] = len(truth)
        result[prefix + "errors"] = score.distance(truth, predicted)
        result[prefix + "numeric_clips"] = bool(digits)
        result[prefix + "numeric_exact"] = bool(digits) and digits == benchmark.numbers(
            predicted
        )
    return result


def replay(binary, baseline, run, token_reader=None):
    # Only the confidence sweep needs model probabilities. Timing is clip-level.
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "clips.jsonl"
        with path.open("w") as file:
            for key, row in run.items():
                source = baseline[key]
                text = row["raw"] if token_reader else row["text"]
                clip = dict(
                    path=source["path"],
                    startMs=source["startMs"],
                    segments=[[0, round(row["duration"] * 1000), text]],
                    diagnostics=[
                        dict(raw=text, tokens=token_reader(row) if token_reader else [])
                    ],
                )
                print(json.dumps(clip), file=file)
        output = subprocess.check_output([str(binary), "--replay", str(path)])
    return {Path(r["path"]).stem: r for r in map(json.loads, output.splitlines())}


def summarize(valid, labels, baseline, run, parsed):
    totals = Counter()
    field_scores = {}
    suspects = []
    for key, ref in valid.items():
        row = run[key]
        text = row["text"]
        truth = ref["text"]
        totals.update(metrics(truth, text))
        ranked = row["ranked"]
        matches = hits(ranked, truth)
        for k in (10, 20, 30):
            totals[f"covered_{k}"] += bool(matches.intersection(ranked[:k]))
        pool = set(baseline[key]["candidates"]) | set(row["shown"])
        unmatched = hits(pool, text) - hits(pool, truth)
        shown = unmatched.intersection(row["shown"])
        literal = benchmark.active_fields(parsed[key], "literal")
        assisted = benchmark.active_fields(parsed[key], "interpretation")
        unexpected = set(literal.get("callsign", [])) - set(
            labels[key].get("callsign", [])
        )
        if unmatched or unexpected:
            suspects.append(
                dict(audio=key, phrases=sorted(unmatched), callsigns=sorted(unexpected))
            )
        totals.update(
            clips=1,
            available=bool(matches),
            empty=not text,
            truncated=row["finish"] == "length",
            suspect_clips=bool(unmatched),
            suspect_prompt_calls=bool(shown),
            unmatched_literal_calls=bool(unexpected),
            seconds=row["seconds"],
            duration=row["duration"],
        )
        for field, counts in score.compare(labels[key], literal, assisted).items():
            field_scores.setdefault(field, Counter()).update(counts)
    for prefix in ("", "normalized_"):
        totals[prefix + "wer"] = totals[prefix + "errors"] / totals[prefix + "words"]
    totals["rtf"] = totals["seconds"] / totals["duration"]
    totals["median_seconds"] = statistics.median(r["seconds"] for r in run.values())
    return dict(metrics=totals, fields=field_scores, suspects=suspects)


def validate_trial(run, baseline):
    configs = {(r["model"], r["variant"], r["limit"]) for r in run.values()}
    if len(configs) != 1:
        raise ValueError("Mixed experiment settings")
    model, variant, limit = configs.pop()
    for key, row in run.items():
        phrases = baseline[key]["candidates"]
        if sorted(row["ranked"]) != sorted(set(candidates.calls(phrases))):
            raise ValueError("Candidate pool changed")
        expected = []
        if variant in ("context", "both", "text", "decoy"):
            _, expected = candidates.hints(
                phrases, row["ranked"], limit, variant == "decoy"
            )
        if row["shown"] != expected:
            raise ValueError("Unexpected shortlist")
    return model, variant, limit


def main(args):
    valid = benchmark.validation(args.snapshot)
    baseline = benchmark.read_run(args.baseline, valid)
    # FAA dictionary lookup only, independent of shortlist and hypotheses.
    phrases = {
        p
        for ref in valid.values()
        for p, *_ in resolve.mentions(resolve.normalize(ref["text"]))
    }
    first = Path(next(iter(baseline.values()))["path"])
    airport = json.loads(first.with_suffix(".json").read_text())["airport"]
    names = candidates.operators(args.context, airport, phrases)
    labels = {
        key: score.fields(resolve.normalize(ref["text"]), dict(operators=names))
        for key, ref in valid.items()
    }
    for path in args.runs:
        run = benchmark.read_run(path, valid)
        model, variant, limit = validate_trial(run, baseline)
        if path == args.runs[0]:
            whisper = {
                key: dict(
                    text=" ".join(s[2] for s in r["segments"]),
                    shown=[],
                    ranked=run[key]["ranked"],
                    duration=run[key]["duration"],
                    seconds=r["elapsedMs"] / 1000,
                    finish="stop",
                )
                for key, r in baseline.items()
            }
            parsed = subprocess.check_output(
                [str(args.check), "--replay", str(args.baseline)]
            )
            native = {
                Path(r["path"]).stem: r for r in map(json.loads, parsed.splitlines())
            }
            print(
                json.dumps(
                    dict(
                        model="Whisper",
                        variant="baseline",
                        **summarize(valid, labels, baseline, whisper, native),
                    )
                ),
                flush=True,
            )
        print(
            json.dumps(
                dict(
                    model=model,
                    variant=variant,
                    limit=limit,
                    **summarize(
                        valid, labels, baseline, run, replay(args.check, baseline, run)
                    ),
                )
            ),
            flush=True,
        )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("snapshot", type=Path)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("runs", type=Path, nargs="+")
    parser.add_argument("--context", type=Path, default=Path("build/stars/atc_context"))
    parser.add_argument("--check", type=Path, default=Path("build/stt/stt_check"))
    main(parser.parse_args())

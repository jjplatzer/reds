"""Measure caption coverage separately from recognition errors."""

import argparse
from collections import Counter
import json
import math
from pathlib import Path
import re
import subprocess

import audio_score
import benchmark
import resolve
import multimodal

MARKER = "[unintelligible]"


def evidence(row):
    """Align the returned text without scoring ASR language tags or EOS."""
    text = row["raw"]
    parts = []
    remaining = text
    for piece, logp in reversed(row["tokens"]):
        if not remaining:
            break
        if not piece:
            continue
        if not remaining.endswith(piece) or not math.isfinite(logp) or logp > 0:
            raise ValueError("Unaligned token probabilities")
        remaining = remaining[: -len(piece)]
        parts.append(dict(text=piece, p=math.exp(logp), plog=logp))
    if remaining:
        raise ValueError("Missing transcript tokens")
    return list(reversed(parts))


def rejected(row):
    if row["finish"] != "stop" or not row["text"]:
        return True
    # Match the experimental prompt, never a particular flight or clearance.
    text = resolve.normalize(row["text"])
    return "AIR TRAFFIC CONTROL RADIO COMMUNICATION" in text or text == "ENGLISH"


def counts(reference, caption):
    # The marker is never a recognized word. Full WER still charges omissions.
    accepted = bool(benchmark.tokens(caption)) and MARKER not in caption
    visible = caption.replace(MARKER, " ")
    # Never join spoken digits across a withheld span.
    truth = resolve.normalize(reference)
    normalized = " ".join(resolve.normalize(part) for part in caption.split(MARKER))
    metrics = audio_score.metrics(
        reference, visible, normalized_pair=(truth, normalized)
    )
    result = Counter(
        clips=1,
        complete=accepted,
        blank=not benchmark.tokens(visible),
        normalized_words=metrics["normalized_words"],
        normalized_errors=metrics["normalized_errors"],
        normalized_numeric_exact=metrics["normalized_numeric_exact"],
        normalized_numeric_clips=metrics["normalized_numeric_clips"],
        normalized_covered_words=metrics["normalized_words"] if accepted else 0,
        normalized_covered_errors=metrics["normalized_errors"] if accepted else 0,
        words=metrics["words"],
        errors=metrics["errors"],
        covered_words=metrics["words"] if accepted else 0,
        covered_errors=metrics["errors"] if accepted else 0,
    )

    def values(text):
        return Counter(re.findall(r"\b\w*\d\w*(?:\.\d+)?\b", text))

    ref = values(truth)
    emitted = values(normalized)
    result.update(
        reference_values=ref.total(),
        emitted_values=emitted.total(),
        unmatched_values=(emitted - ref).total(),
    )
    return result


def summarize(total):
    return dict(
        total,
        normalized_wer=(
            total["normalized_errors"] / total["normalized_words"]
            if total["normalized_words"]
            else None
        ),
        normalized_covered_wer=(
            total["normalized_covered_errors"] / total["normalized_covered_words"]
            if total["normalized_covered_words"]
            else None
        ),
        wer=total["errors"] / total["words"] if total["words"] else None,
        covered_wer=(
            total["covered_errors"] / total["covered_words"]
            if total["covered_words"]
            else None
        ),
        coverage=total["complete"] / total["clips"],
        value_precision=(
            1 - total["unmatched_values"] / total["emitted_values"]
            if total["emitted_values"]
            else None
        ),
    )


def evaluate(args):
    valid = benchmark.validation(args.snapshot)
    baseline = benchmark.read_run(args.baseline, valid)
    drafts = None
    if args.trial:
        trial = benchmark.read_run(args.trial, valid)
        _, variant, _ = audio_score.validate_trial(trial, baseline)
        if variant == "qwen-draft":
            if not args.qwen_draft:
                raise ValueError("Supply the original --qwen-draft for echo detection")
            drafts = multimodal.qwen_drafts(args.qwen_draft, valid)
        parsed = audio_score.replay(args.check, baseline, trial, token_reader=evidence)
    else:
        replay = subprocess.check_output(
            [str(args.check), "--replay", str(args.baseline)]
        )
        parsed = {Path(r["path"]).stem: r for r in map(json.loads, replay.splitlines())}
    levels = sorted(
        {
            level
            for row in parsed.values()
            for d in row["diagnostics"]
            for level in d.get("captions", {})
        }
    )
    if not levels:
        raise ValueError(
            "No confidence data. Check model output and rebuild stt_check."
        )
    totals = {level: Counter() for level in ["raw", *levels]}
    for key, ref in valid.items():
        segments = parsed[key]["diagnostics"]
        raw = (
            trial[key]["text"]
            if args.trial
            else " ".join(s[2] for s in baseline[key]["segments"])
        )
        captions = {"raw": raw}
        totals["raw"].update(counts(ref["text"], raw))
        for level in levels:
            text = " ".join(d.get("captions", {}).get(level, MARKER) for d in segments)
            if args.trial and (
                rejected(trial[key]) or (drafts and rejected(drafts[key]))
            ):
                text = MARKER
            captions[level] = text or MARKER
            totals[level].update(counts(ref["text"], captions[level]))
        print(json.dumps(dict(audio=key, captions=captions)))
    print(json.dumps({level: summarize(total) for level, total in totals.items()}))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("snapshot", type=Path)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("--trial", type=Path)
    parser.add_argument("--qwen-draft", type=Path)
    parser.add_argument("--check", type=Path, default=Path("build/stt/stt_check"))
    evaluate(parser.parse_args())

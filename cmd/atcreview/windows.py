"""Decode matched validation windows with a fixed Qwen ATC prompt."""

import argparse
from collections import defaultdict
import hashlib
import json
from pathlib import Path

import benchmark
import multimodal
import review
import score


def bounds(row, neighbors, ms):
    if row["rate"] != review.RATE or not 0 <= ms <= 1000:
        raise ValueError("Invalid sample rate or padding")
    a, b = row["start"], row["end"]
    pad = ms * review.RATE // 1000
    start, end = max(0, a - pad), min(row["samples"], b + pad)
    for other in neighbors:
        if other["id"] == row["id"]:
            continue
        if other["end"] <= a:
            start = max(start, other["end"])
        elif other["start"] >= b:
            end = min(end, other["start"])
        else:
            raise ValueError("Overlapping target clips")
    return start, end


def windows(root, valid, widths, extra=None):
    neighbors = defaultdict(list)
    for row in review.clips(root):
        if row["split"] == "validation":
            neighbors[row["session"]].append(row)
    # Review exports can sample only some of the VAD regions. Include
    # additional known boundaries without using transcripts or radar.
    if extra:
        for line in extra.read_text().splitlines():
            item = json.loads(line)
            if not 0 <= item["start"] < item["end"]:
                raise ValueError("Invalid neighbor interval")
            neighbors[item["session"]].append(dict(item, id=None))
    for group in score.sessions(root, valid, None):
        for row in group:
            key = row["audio"]
            for ms in widths:
                start, end = bounds(row, neighbors[row["session"]], ms)
                pcm = review.samples(root, row, start, end)
                left, right = row["start"] - start, end - row["end"]
                core = pcm[2 * left : len(pcm) - 2 * right]
                if hashlib.sha256(core).hexdigest() != key:
                    raise ValueError("Changed validation audio")
                yield dict(
                    path=key + ".pcm",
                    padding_ms=ms,
                    left_samples=left,
                    right_samples=right,
                    window_hash=hashlib.sha256(pcm).hexdigest(),
                ), pcm


def run(args):
    valid = benchmark.validation(args.snapshot)
    model = multimodal.request(args.port, "models")["data"][0]["id"]
    if "qwen3-asr" not in model.lower():
        raise ValueError("Expected a Qwen3-ASR server")
    args.output.mkdir(mode=0o700, parents=True, exist_ok=False)
    for ms in args.widths:
        with (args.output / f"{ms}.jsonl").open("x") as out:
            for meta, pcm in windows(args.data, valid, [ms], args.neighbors):
                inputs = multimodal.messages(True, multimodal.wav(pcm), "", "")
                result = multimodal.decode(args.port, model, inputs, True)
                print(json.dumps(dict(**meta, **result)), file=out, flush=True)
        print(ms, "ms complete", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("snapshot", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--neighbors", type=Path)
    parser.add_argument("--data", type=Path, default=Path(".atcreview"))
    parser.add_argument("--port", type=int, default=18765)
    parser.add_argument("--widths", type=int, nargs="+", default=[0, 250, 600])
    run(parser.parse_args())

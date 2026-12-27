"""Private validation-only audio trials against a local llama-server."""

import argparse
import base64
from datetime import datetime
import hashlib
import http.client
import io
import json
from pathlib import Path
import re
import time
import wave

import benchmark
import candidates

VARIANTS = ("audio", "context", "draft", "both", "decoy")


def wav(pcm):
    output = io.BytesIO()
    with wave.open(output, "wb") as file:
        file.setparams((1, 2, 16000, 0, "NONE", "NONE"))
        file.writeframes(pcm)
    return base64.b64encode(output.getvalue()).decode("ascii")


def messages(qwen, audio, hints, draft, variant="audio"):
    prompt = "US air traffic control radio communication in English."
    if variant == "english":
        prompt = "English"
    if not qwen:
        prompt += (
            " Transcribe the audio verbatim."
            if audio
            else " Correct the draft conservatively."
        )
        prompt += (
            " Use digits for numbers, spoken airline names and decimal frequencies."
            " Return only the transcript. Omit uncertain words. Hints may be wrong."
        )
    if hints:
        prompt += "\n" + hints
    if draft:
        prompt += "\nUnverified draft: " + draft
    content = []
    result = []
    if qwen:
        result.append(dict(role="system", content="" if variant == "bare" else prompt))
    elif variant != "short":
        content.append(dict(type="text", text=prompt))
    if audio:
        content.append(
            dict(type="input_audio", input_audio=dict(data=audio, format="wav"))
        )
    if variant == "short":
        content.append(
            dict(type="text", text="Transcribe this ATC audio in English. Use digits.")
        )
    result.append(dict(role="user", content=content))
    return result


def request(port, path, body=None):
    # Avoid proxies and redirects. Private audio must stay on this machine.
    server = http.client.HTTPConnection("127.0.0.1", port, timeout=120)
    try:
        server.request(
            "POST" if body else "GET",
            "/v1/" + path,
            json.dumps(body) if body else None,
            {"Content-Type": "application/json"},
        )
        response = server.getresponse()
        data = response.read()
        if response.status != 200:
            raise RuntimeError(f"llama-server {response.status}: {data[:500]}")
        return json.loads(data)
    finally:
        server.close()


def prepare(args, valid, rows):
    centers = candidates.airports()
    audio = {}
    names = candidates.operators(
        args.context,
        json.loads((args.audio / (next(iter(rows)) + ".json")).read_text())["airport"],
        (
            p.upper().rsplit(" ", 1)[0]
            for row in rows.values()
            for p in candidates.calls(row["candidates"])
        ),
    )
    for key, row in rows.items():
        path = args.audio / (key + ".pcm")
        audio[key] = path.read_bytes()
        evidence = json.loads(path.with_suffix(".json").read_text())
        start = datetime.fromisoformat(evidence["start"].replace("Z", "+00:00"))
        if (
            hashlib.sha256(audio[key]).hexdigest() != key
            or evidence["facility"] != valid[key]["facility"]
            or evidence["start"] != valid[key]["start_utc"]
            or round(start.timestamp() * 1000) != row["startMs"]
            or row["strength"]
            or row.get("opener")
        ):
            raise ValueError(f"Unmatched audio, context or draft: {key}")
        row["ranked"] = candidates.rank(
            row["candidates"], evidence["traffic"], names, centers[evidence["airport"]]
        )
    return audio


def qwen_drafts(path, valid):
    drafts = benchmark.read_run(path, valid)
    if any(
        "qwen3-asr" not in d["model"].lower() or d["variant"] != "audio" or d["shown"]
        for d in drafts.values()
    ):
        raise ValueError("Expected audio-only Qwen drafts")
    return drafts


def run(args):
    valid = benchmark.validation(args.snapshot)
    rows = benchmark.read_run(args.baseline, valid)
    audio = prepare(args, valid, rows)
    model = request(args.port, "models")["data"][0]["id"]
    qwen = "qwen3-asr" in model.lower()
    variants = args.variants or (("audio", "bare") if qwen else ("audio", "draft"))
    drafts = None
    if "qwen-draft" in variants:
        if qwen or not args.qwen_draft:
            raise ValueError("Provide --qwen-draft to an instruction model")
        drafts = qwen_drafts(args.qwen_draft, valid)
    if "english" in variants and not qwen:
        raise ValueError("English control requires Qwen3-ASR")
    if not qwen and "bare" in variants:
        raise ValueError("Bare audio is for Qwen3-ASR")
    if qwen and set(variants).intersection({"text", "short", "text-draft"}):
        raise ValueError("These controls require an instruction model")
    args.output.mkdir(mode=0o700, parents=True, exist_ok=True)
    for variant in variants:
        with (args.output / (variant + ".jsonl")).open("x") as out:
            for key, row in rows.items():
                pcm = audio[key]
                hints, shown = "", []
                if variant in ("context", "both", "decoy", "text"):
                    hints, shown = candidates.hints(
                        row["candidates"], row["ranked"], args.limit, variant == "decoy"
                    )
                draft = ""
                if variant in ("draft", "both", "text", "text-draft"):
                    draft = " ".join(s[2] for s in row["segments"])
                if variant == "qwen-draft":
                    draft = drafts[key]["text"]
                inputs = messages(
                    qwen,
                    None if variant in ("text", "text-draft") else wav(pcm),
                    hints,
                    draft,
                    variant,
                )
                start = time.monotonic()
                response = request(
                    args.port,
                    "chat/completions",
                    dict(
                        model=model,
                        messages=inputs,
                        temperature=0,
                        logprobs=True,
                        top_logprobs=1,
                        seed=42,
                        max_tokens=96,
                    ),
                )
                elapsed = time.monotonic() - start
                choice = response["choices"][0]
                raw = choice["message"]["content"]
                text = re.sub(r"^language [^<]*<asr_text>", "", raw) if qwen else raw
                record = dict(
                    path=key + ".pcm",
                    model=model,
                    variant=variant,
                    limit=args.limit,
                    ranked=row["ranked"],
                    shown=shown,
                    seconds=elapsed,
                    duration=len(pcm) / 32000,
                    tokens=[
                        (t["token"], t["logprob"])
                        for t in choice["logprobs"]["content"]
                    ],
                    prefix=(
                        choice["message"].get("reasoning_content", "") if qwen else ""
                    ),
                    finish=choice["finish_reason"],
                    raw=raw,
                    text=text.strip(),
                )
                print(json.dumps(record), file=out, flush=True)
        print(model, variant, "complete", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("snapshot", type=Path)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("audio", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--context", type=Path, default=Path("build/stars/atc_context"))
    parser.add_argument("--qwen-draft", type=Path)
    parser.add_argument("--limit", type=int, choices=(10, 20, 30), default=20)
    parser.add_argument("--port", type=int, default=18765)
    parser.add_argument(
        "--variants",
        nargs="+",
        choices=(
            *VARIANTS,
            "qwen-draft",
            "english",
            "bare",
            "text",
            "short",
            "text-draft",
        ),
    )
    run(parser.parse_args())

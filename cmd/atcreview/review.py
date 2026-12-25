"""Private, local ATC speech corpus preparation and review."""

import argparse
from datetime import datetime, timedelta, timezone
import hashlib
from http.server import BaseHTTPRequestHandler, HTTPServer
import io
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
from urllib.parse import urlsplit, parse_qs
import wave
import recordings

RATE = 16000
SPLITS = ("train", "validation", "test")
STAMP = re.compile(r"-(\w{3}-\d\d-\d{4}-\d{4})Z(?: \(\d+\))?\.mp3$", re.I)


def write(path, data):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    os.replace(f.name, path)


def jsonl(rows):
    return "".join(json.dumps(row, ensure_ascii=False) + "\n" for row in rows).encode()


def read(path):
    return (
        [json.loads(line) for line in path.read_text().splitlines()]
        if path.exists()
        else []
    )


def origin(path):
    match = STAMP.search(path.name)
    if not match:
        raise ValueError(f"Expected a LiveATC UTC filename: {path.name}")
    return datetime.strptime(match[1], "%b-%d-%Y-%H%M").replace(tzinfo=timezone.utc)


def utc(start, sample):
    return (start + timedelta(seconds=sample / RATE)).isoformat().replace("+00:00", "Z")


def sample(rows, count):
    # Spread short runs over the recording, retaining neighboring readbacks.
    if not count or len(rows) <= count:
        return rows
    result = []
    for i in range(count // 5):
        middle = (2 * i + 1) * len(rows) * 5 // (2 * count)
        result.extend(rows[middle - 2 : middle + 3])
    return result


def prepare(args):
    import imageio_ffmpeg
    import torch
    from silero_vad import get_speech_timestamps, load_silero_vad

    torch.set_num_threads(1)
    vad = load_silero_vad(onnx=True)
    for path in args.files:
        start = origin(path)
        if any(
            row["facility"] == args.facility
            and row["source_utc"][:10] == start.date().isoformat()
            and row["split"] != args.split
            for row in clips(args.data)
        ):
            raise ValueError("Keep the same facility and UTC date in one split")
        with path.open("rb") as f:
            session = hashlib.file_digest(f, "sha256").hexdigest()
        manifest = args.data / (session + ".jsonl")
        existing = read(manifest)
        if existing:
            row = existing[0]
            if (row["split"], row["facility"], row["icao"], row["source_utc"]) != (
                args.split,
                args.facility,
                args.icao,
                utc(start, 0),
            ):
                raise ValueError("Recording already assigned with different metadata")
            print("Already indexed", path.name)
            continue
        # Keep a time-preserving reference signal. Test filtering separately.
        pcm = subprocess.check_output(
            [
                imageio_ffmpeg.get_ffmpeg_exe(),
                "-nostdin",
                "-protocol_whitelist",
                "file",
                "-f",
                "mp3",
                "-v",
                "error",
                "-i",
                str(path),
                "-t",
                "1920",
                "-ac",
                "1",
                "-ar",
                str(RATE),
                "-f",
                "s16le",
                "-",
            ]
        )
        size = len(pcm) // 2
        if not 0 < size <= RATE * 1920:
            raise ValueError("Expected at most 32 minutes of audio")
        audio = torch.frombuffer(bytearray(pcm), dtype=torch.int16).float() / 32768
        segments = get_speech_timestamps(
            audio,
            vad,
            sampling_rate=RATE,
            speech_pad_ms=200,
            min_silence_duration_ms=440,
            max_speech_duration_s=28,
        )
        rows = []
        for ordinal, seg in enumerate(segments):
            a, b = int(seg["start"]), int(seg["end"])
            if b > 1800 * RATE or not 0.7 * RATE <= b - a <= 28 * RATE:
                continue
            rows.append(
                dict(
                    id=f"{session}-{a}-{b}",
                    source=path.name,
                    session=session,
                    facility=args.facility,
                    icao=args.icao,
                    source_utc=utc(start, 0),
                    split=args.split,
                    phase=args.phase,
                    ordinal=ordinal,
                    mount=args.mount,
                    start=a,
                    end=b,
                    samples=size,
                    rate=RATE,
                    offset_start_s=a / RATE,
                    offset_end_s=b / RATE,
                    utc=utc(start, a),
                )
            )
        if not rows:
            raise ValueError("No eligible clips detected")
        write(args.data / (session + ".pcm"), pcm)
        write(manifest, jsonl(sample(rows, args.sample)))
        print(
            path.name,
            len(rows),
            "clips,",
            len(segments) - len(rows),
            "outside duration or slot",
        )


def samples(root, row, a, b):
    with (root / (row["session"] + ".pcm")).open("rb") as f:
        f.seek(2 * a)
        data = f.read(2 * (b - a))
    if len(data) != 2 * (b - a):
        raise ValueError("Incomplete audio cache")
    return data


def clips(root):
    for path in sorted(root.glob("*.jsonl")):
        if re.fullmatch("[a-f0-9]{64}", path.stem):
            yield from read(path)


def draft(args):
    import mlx_whisper
    import numpy as np

    path = args.data / "drafts.jsonl"
    drafts = read(path)
    seen = {d["id"] for d in drafts + read(args.data / "reviews.jsonl")}
    count = 0
    for row in clips(args.data):
        if args.session and row["session"] != args.session:
            continue
        if row["split"] != "train" or row["id"] in seen:
            continue
        pcm = samples(args.data, row, row["start"], row["end"])
        result = mlx_whisper.transcribe(
            np.frombuffer(pcm, "<i2").astype("float32") / 32768,
            path_or_hf_repo=args.model,
            language="en",
            condition_on_previous_text=False,
            # VAD clips fit one window. Avoid re-seeking on a zero timestamp.
            without_timestamps=True,
            temperature=0.0,
            verbose=None,
        )
        drafts.append(
            dict(id=row["id"], model=args.model, draft=result["text"].strip())
        )
        count += 1
        write(path, jsonl(drafts))
        if count == args.limit:
            break
    print("New drafts", count)


def validate(row, edit):
    status = edit["status"]
    text = edit["text"].strip()
    if status not in ("editing", "approved", "uncertain", "noise", "skip"):
        raise ValueError("Invalid status")
    if status == "approved" and not text or status == "noise" and text:
        raise ValueError("Check transcript and status")
    if row["split"] != "train" and edit.get("draft"):
        raise ValueError("Blind review required")
    speaker = edit.get("speaker", "")
    if speaker not in ("", "controller", "pilot", "mixed", "other"):
        raise ValueError("Invalid speaker")
    return dict(
        id=row["id"],
        speaker=speaker,
        text=text,
        status=status,
        note=edit["note"].strip(),
        revision=edit["revision"] + 1,
    )


class Review(BaseHTTPRequestHandler):
    timeout = 5

    def send(self, body, mime="application/json"):
        self.send_response(200)
        self.send_header("Content-Type", mime)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.headers.get("Host") != self.server.host:
            return self.send_error(403)
        job = self.server.importer.status
        if job["state"] in ("ready", "error") and job is not self.server.published:
            self.server.rows = load_rows(self.server.root)
            self.server.published = job
        if self.path == "/recordings":
            return self.send(
                Path(__file__).with_name("recordings.html").read_bytes(),
                "text/html; charset=utf-8",
            )
        if self.path == "/catalogue":
            feeds = self.server.feeds
            plan = recordings.plan(
                feeds, self.server.rows.values(), datetime.now(timezone.utc).date()
            )
            return self.send(
                json.dumps(
                    dict(feeds=feeds, plan=plan, phases=recordings.PHASES)
                ).encode()
            )
        if self.path == "/job":
            if job["state"] == "drafting":
                root = self.server.root
                clips = read(root / (job["session"] + ".jsonl"))
                seen = {
                    r["id"]
                    for name in ("drafts.jsonl", "reviews.jsonl")
                    for r in read(root / name)
                }
                job = dict(
                    job,
                    completed=sum(r["id"] in seen for r in clips),
                    total=len(clips),
                )
            return self.send(json.dumps(job).encode())
        if self.path == "/":
            return self.send(
                Path(__file__).with_name("review.html").read_bytes(),
                "text/html; charset=utf-8",
            )
        if self.path == "/queue":
            return self.send(json.dumps(list(self.server.rows.values())).encode())
        if self.path.startswith("/audio/"):
            row = self.server.rows.get(self.path[7:])
            if row:
                buffer = io.BytesIO()
                with wave.open(buffer, "wb") as wav:
                    wav.setparams((1, 2, RATE, 0, "NONE", ""))
                    wav.writeframes(
                        samples(self.server.root, row, row["start"], row["end"])
                    )
                return self.send(buffer.getvalue(), "audio/wav")
        if self.path.startswith("/export/"):
            split = self.path[8:]
            if split in SPLITS:
                return self.send(
                    jsonl(
                        {
                            **row,
                            "text": row["review"]["text"],
                            "status": row["review"]["status"],
                        }
                        for row in self.server.rows.values()
                        if row["split"] == split
                        and row.get("review", {}).get("status") in ("approved", "noise")
                    ),
                    "application/x-ndjson",
                )
        self.send_error(404)

    def do_POST(self):
        route = urlsplit(self.path)
        if (
            route.path not in ("/save", "/import", "/cancel")
            or self.headers.get("Host") != self.server.host
            or self.headers.get("Origin") != "http://" + self.server.host
            or self.headers.get("Content-Type")
            != ("audio/mpeg" if route.path == "/import" else "application/json")
        ):
            return self.send_error(403)
        try:
            n = int(self.headers["Content-Length"])
            if route.path == "/cancel":
                self.server.importer.stop.set()
                return self.send(b"{}")
            if route.path == "/import":
                if not 0 <= n <= 32 * 1024**2:
                    return self.send_error(413)
                meta = {k: v[0] for k, v in parse_qs(route.query).items()}
                meta["draft"] = meta.get("draft") == "yes"
                try:
                    self.server.importer.start(
                        meta, self.rfile.read(n), self.server.feeds
                    )
                except ValueError as exc:
                    return self.send(json.dumps({"error": str(exc)}).encode())
                return self.send(b"{}")
            if not 0 < n <= 16384:
                raise ValueError
            edit = json.loads(self.rfile.read(n))
            row = self.server.rows[edit["id"]]
            if edit["revision"] != row.get("review", {}).get("revision", 0):
                return self.send_error(409)
            review = validate(row, edit)
        except (KeyError, ValueError, TypeError, AttributeError):
            return self.send_error(400)
        try:
            write(
                self.server.root / "reviews.jsonl",
                jsonl(
                    review if r is row else r["review"]
                    for r in self.server.rows.values()
                    if r is row or "review" in r
                ),
            )
        except OSError:
            return self.send_error(500)
        row["review"] = review
        self.send(json.dumps(review).encode())


def load_rows(root):
    rows = {r["id"]: r for r in clips(root)}
    for d in read(root / "drafts.jsonl"):
        row = rows[d["id"]]
        if row["split"] == "train":
            row.update(d)
    for review in read(root / "reviews.jsonl"):
        rows[review["id"]]["review"] = review
    return rows


def server_for(root, port, model="mlx-community/whisper-small.en-mlx", feeds=()):
    server = HTTPServer(("127.0.0.1", port), Review)
    server.host = f"127.0.0.1:{server.server_port}"
    server.root = root
    server.rows = load_rows(root)
    server.feeds = feeds
    server.importer = recordings.Importer(root, model)
    server.published = None
    return server


def serve(args):
    with server_for(
        args.data, args.port, args.model, recordings.catalogue(args.feeds)
    ) as server:
        print("http://" + server.host, len(server.rows), "clips", flush=True)
        server.serve_forever()


if __name__ == "__main__":
    cli = argparse.ArgumentParser()
    cli.add_argument("--data", type=Path, default=Path(".atcreview"))
    commands = cli.add_subparsers(dest="command", required=True)
    p = commands.add_parser("prepare")
    p.add_argument("--facility", type=str.upper, required=True)
    p.add_argument("--icao", type=str.upper, required=True)
    p.add_argument("--split", choices=SPLITS, required=True)
    p.add_argument("--phase", choices=recordings.PHASES)
    p.add_argument("--mount", default="")
    p.add_argument("--sample", type=int, choices=(0, 10, 20, 40), default=0)
    p.add_argument("files", nargs="+", type=Path)
    p = commands.add_parser("draft")
    p.add_argument("--model", default="mlx-community/whisper-small.en-mlx")
    p.add_argument("--limit", type=int, default=0)
    p.add_argument("--session")
    p = commands.add_parser("serve")
    p.add_argument("--port", type=int, default=8765)
    p.add_argument("--model", default="mlx-community/whisper-small.en-mlx")
    p.add_argument("--feeds", type=Path, default=recordings.FEEDS)
    options = cli.parse_args()
    options.data.mkdir(parents=True, exist_ok=True, mode=0o700)
    {"serve": serve, "prepare": prepare, "draft": draft}[options.command](options)

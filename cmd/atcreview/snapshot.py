"""Freeze approved speech and exact PCM excerpts for private Whisper training."""

import argparse
from collections import Counter
from datetime import datetime
import hashlib
import json
import os
from pathlib import Path
import tempfile
import zipfile

import review
from phraseology import canonical


def freeze(root, pilot=None):
    labels = {row["id"]: row for row in review.read(root / "reviews.jsonl")}
    manifest = []
    groups = {}
    seen = set()
    with tempfile.NamedTemporaryFile(dir=root, delete=False) as tmp:
        path = Path(tmp.name)
    try:
        with zipfile.ZipFile(path, "w") as archive:
            for clip in sorted(review.clips(root), key=lambda r: r["id"]):
                split = clip["split"]
                if split not in review.SPLITS:
                    raise ValueError("Invalid split")
                site = clip["facility"]
                if pilot and split == "validation":
                    raise ValueError(
                        "Use the existing validation split without --pilot"
                    )
                if split == "train" and site == pilot:
                    split = "validation"
                group = site, clip["source_utc"][:10]
                if groups.setdefault(group, split) != split:
                    raise ValueError("Mixed splits for a facility and UTC date")
                label = labels.get(clip["id"], {})
                if split == "test" or label.get("status") != "approved":
                    continue
                text = label["text"].strip()
                if not text or "[" in text or "..." in text or "…" in text:
                    continue
                a, b = clip["start"], clip["end"]
                if clip["rate"] != review.RATE or not (
                    0 <= a < b <= 1800 * review.RATE and b - a <= 28 * review.RATE
                ):
                    raise ValueError("Invalid audio offsets")
                pcm = review.samples(root, clip, a, b)
                key = hashlib.sha256(pcm).hexdigest()
                if key in seen:
                    raise ValueError("Duplicate audio in snapshot")
                seen.add(key)
                archive.writestr(zipfile.ZipInfo(key + ".pcm"), pcm)
                manifest.append(
                    dict(
                        audio=key,
                        split=split,
                        facility=site,
                        day=group[1],
                        text=canonical(text) if split == "train" else text,
                    )
                )
                if split == "validation":
                    start = datetime.fromisoformat(clip["source_utc"])
                    manifest[-1].update(
                        start_utc=review.utc(start, a), end_utc=review.utc(start, b)
                    )
            counts = Counter(r["split"] for r in manifest)
            if not counts["train"] or not counts["validation"]:
                raise ValueError(
                    "Need approved train and validation speech. For a dry run reserve one training facility with --pilot SITE."
                )
            archive.writestr(
                zipfile.ZipInfo("manifest.json"),
                json.dumps(
                    dict(version=2, pilot=pilot, clips=manifest), sort_keys=True
                ),
            )
        with path.open("rb") as f:
            digest = hashlib.file_digest(f, "sha256").hexdigest()
        target = root / f"whisper-{digest}.zip"
        os.replace(path, target)
        return target, counts
    finally:
        path.unlink(missing_ok=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, default=Path(".atcreview"))
    parser.add_argument(
        "--pilot", help="Reserve one training facility as a non-blind development check"
    )
    args = parser.parse_args()
    path, counts = freeze(args.data, args.pilot)
    print(path, dict(counts))

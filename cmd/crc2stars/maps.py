"""Install immutable per-facility release assets for an offline REDS build."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

RELEASES = "https://github.com/jjplatzer/reds/releases/download"


def digest(path):
    checksum = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            checksum.update(chunk)
    return checksum.hexdigest()


def download(url, output):
    subprocess.run(["curl", "--fail", "--silent", "--show-error", "--location",
                    "--proto", "=https", "--proto-redir", "=https", "--retry", "3",
                    "--connect-timeout", "20", "--max-time", "180", "--output",
                    str(output), url], check=True)


def install(manifest, destination, cache):
    destination.mkdir(parents=True, exist_ok=True)
    cache.mkdir(parents=True, exist_ok=True)

    def fetch(item):
        facility, entry = item
        sha, tag = entry["sha256"], entry["release"]
        if not (re.fullmatch(r"[A-Z0-9]+", facility) and
                re.fullmatch(r"[a-f0-9]{64}", sha) and
                re.fullmatch(r"videomaps-[A-Za-z0-9.-]+", tag)):
            raise ValueError(f"Invalid manifest entry for {facility!r}")
        name = facility + ".json.zst"
        target = destination / name
        if target.is_file() and digest(target) == sha:
            return
        blob = cache / sha
        if not blob.is_file() or digest(blob) != sha:
            with tempfile.TemporaryDirectory(dir=cache) as tmp:
                part = Path(tmp) / name
                download(f"{RELEASES}/{tag}/{name}", part)
                if digest(part) != sha:
                    raise ValueError(f"Checksum mismatch for {tag}/{name}")
                os.replace(part, blob)
        with tempfile.TemporaryDirectory(dir=destination) as tmp:
            part = Path(tmp) / name
            shutil.copyfile(blob, part)
            os.replace(part, target)

    with ThreadPoolExecutor(max_workers=4) as pool:
        list(pool.map(fetch, manifest.items()))
    for old in destination.glob("*.json.zst"):
        if old.name.removesuffix(".json.zst") not in manifest:
            old.unlink()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--cache", type=Path, default=Path(os.environ.get(
        "STARS_VIDEOMAP_CACHE", Path.home() / ".cache" / "reds" / "videomaps")))
    args = parser.parse_args()
    install(json.loads(args.manifest.read_text()), args.destination, args.cache)

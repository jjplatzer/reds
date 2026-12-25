"""Private archive planner. Browser verification stays in the Chrome extension."""

from collections import Counter, defaultdict
from datetime import datetime, timedelta
from functools import lru_cache
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[2]
FEEDS = Path.home() / "Library/Application Support/STARS/feeds.jsonl"
PHASES = (
    "Initial",
    "Arrival",
    "Satellite",
    "Departure",
    "Approach",
    "Final",
    "Mixed",
    "Tower",
)
ALASKA = {"ANC": "PANC", "EDF": "PAED", "MRI": "PAMR", "LHD": "PALH"}


def phase(title):
    if re.search(r"\b(ATIS|center|ARTCC|Z[A-Z]{2})\b", title, re.I):
        return None
    for name, pattern in [
        ("Initial", r"initial|feeder"),
        ("Final", r"final"),
        ("Satellite", r"satellite|sat"),
        ("Arrival", r"arrivals?|arr"),
        (
            "Mixed",
            r"(?:app(?:roach)?|arr|twr|tower|dep|gnd)\s*\/\s*(?:dep(?:arture)?|app(?:roach)?)",
        ),
        ("Departure", r"departures?|dep"),
        ("Approach", r"approach|app|appr|radar|tracon|norcal|socal"),
        ("Tower", r"tower|twr"),
    ]:
        if name == "Initial" and re.search(r"\bdep(?:arture)?\b", title, re.I):
            continue
        if re.search(r"\b(?:" + pattern + r")\b", title, re.I):
            return name
    return None


@lru_cache(maxsize=1)
def airports():
    # Resolve airport ownership from CRC child positions, not receiver names.
    result = defaultdict(set)
    for path in sorted((ROOT / "resources/config").glob("*.json.zst")):
        data = json.loads(subprocess.check_output(["zstd", "-dcq", path]))
        site = data["facility"]
        if data["type"] != "Tracon" and site not in ("CVG", "SDF", "PHL", "MIA"):
            continue
        for row in data["positions"]:
            child = row["facility"]
            if child != site or data["type"] == "AtctTracon":
                result[site].add(ALASKA.get(child, "K" + child))
    return dict(result)


def catalogue(path=FEEDS):
    if not path.exists():
        return []
    owners = {code: site for site, codes in airports().items() for code in codes}
    result = {}
    for line in path.read_text().splitlines():
        if not line.strip():
            continue
        row = json.loads(line)
        title = row["title"]
        code = row["icao"]
        mount = row["mount_id"]
        category = phase(title)
        if (
            code not in owners
            or not category
            or not re.fullmatch(r"[a-zA-Z0-9_-]{1,128}", mount)
        ):
            continue
        freqs = sorted(
            set(
                f["frequency"]
                for f in row.get("frequencies") or []
                if f.get("frequency")
            )
        )
        result[code, mount] = dict(
            facility=owners[code],
            icao=code,
            mount=mount,
            title=title,
            phase=category,
            frequencies=freqs,
        )
    return list(result.values())


def plan(feeds, rows, today):
    # Balance whole recordings before increasing any one facility's clip count.
    sessions = {r["session"]: r for r in rows}.values()
    counts = Counter(r["facility"] for r in sessions)
    phases = Counter(r.get("phase", "") for r in sessions)
    used = {r.get("mount") for r in sessions}
    groups = defaultdict(list)
    for f in feeds:
        groups[f["facility"]].append(f)
    result = []
    # Scarce phases get first choice. Do not equate generic Approach with Initial.
    for site in sorted(
        groups,
        key=lambda s: (counts[s], min(PHASES.index(f["phase"]) for f in groups[s]), s),
    ):
        available = [f for f in groups[site] if f["mount"] not in used]
        if not available:
            continue

        def score(f):
            tag = f["phase"]
            return (
                tag == "Tower",
                tag == "Mixed",
                tag != "Initial",
                phases[tag],
                PHASES.index(tag),
                f["mount"],
            )

        feed = min(available, key=score)
        phases[feed["phase"]] += 1
        used.add(feed["mount"])
        idx = len(result)
        day = today - timedelta(days=3 + idx % 4)
        hour = (15, 20, 1, 23, 17, 5)[idx % 6]
        stamp = day.strftime("%Y%m%d") + f"{hour:02}{'30' if idx % 2 else '00'}"
        result.append(dict(**feed, stamp=stamp, sessions=counts[site]))
    return result


def filename(mount, stamp):
    if not re.fullmatch(r"\d{10}(?:00|30)", stamp):
        raise ValueError("Choose a UTC half-hour")
    start = datetime.strptime(stamp, "%Y%m%d%H%M")
    return f"REDS-{mount}-{start:%b-%d-%Y-%H%M}Z.mp3"


def completed(directory, expected):
    pattern = re.compile(re.escape(expected[:-4]) + r"(?: \(\d+\))?\.mp3", re.I)
    return max(
        (
            p
            for p in directory.iterdir()
            if pattern.fullmatch(p.name) and p.is_file() and not p.is_symlink()
        ),
        key=lambda p: p.stat().st_mtime_ns,
        default=None,
    )


class Importer:
    """One bounded job. Only the HTTP thread publishes completed results."""

    def __init__(self, root, model):
        self.root = root
        self.model = model
        self.thread = None
        self.stop = threading.Event()
        self.status = {"state": "idle"}

    def start(self, meta, body, feeds):
        if self.thread and self.thread.is_alive():
            raise ValueError("A recording is already being processed")
        if (
            meta["split"] not in ("train", "validation", "test")
            or meta["phase"] not in PHASES
        ):
            raise ValueError("Invalid split or phase")
        if meta["sample"] not in ("0", "10", "20", "40"):
            raise ValueError("Invalid sample size")
        if not re.fullmatch("[A-Z0-9]{3,4}", meta["facility"]) or not re.fullmatch(
            "[A-Z0-9]{4}", meta["icao"]
        ):
            raise ValueError("Check facility and ICAO")
        if body:
            if not re.fullmatch(r"[a-zA-Z0-9_. ()-]{1,200}\.mp3", meta["file"], re.I):
                raise ValueError("Invalid MP3 filename")
            if not (
                body.startswith(b"ID3")
                or body[0] == 255
                and body[1:2]
                and body[1] & 224 == 224
            ):
                raise ValueError("Expected an MP3 recording")
            meta["mount"] = ""
        else:
            if not any(
                all(f[k] == meta[k] for k in ("facility", "mount", "icao"))
                for f in feeds
            ):
                raise ValueError("Choose a listed feed")
            meta["file"] = filename(meta["mount"], meta["stamp"])
        self.stop.clear()
        self.status = {"state": "starting"}
        self.thread = threading.Thread(
            target=self.process, args=(meta, body), daemon=True
        )
        self.thread.start()

    def process(self, m, body):
        try:
            if shutil.disk_usage(self.root).free < 256 * 1024**2:
                raise ValueError("Free at least 256 MiB first")
            with tempfile.TemporaryDirectory(dir=self.root) as tmp:
                path = Path(tmp) / m["file"]
                if body:
                    path.write_bytes(body)
                else:
                    self.status = {"state": "waiting", "message": path.name}
                    for _ in range(300):
                        found = completed(Path.home() / "Downloads", path.name)
                        if found:
                            if found.stat().st_size > 32 * 1024**2:
                                raise ValueError("File exceeds 32 MiB")
                            shutil.copyfile(found, path)
                            break
                        if self.stop.wait(2):
                            raise ValueError("Watch stopped")
                    else:
                        raise ValueError("Timed out. Select the MP3 manually.")
                session = hashlib.sha256(path.read_bytes()).hexdigest()
                self.status = {"state": "slicing"}
                command = [
                    sys.executable,
                    str(Path(__file__).with_name("review.py")),
                    "--data",
                    str(self.root),
                ]

                def run(*args):
                    result = subprocess.run(
                        [*command, *args], capture_output=True, text=True, timeout=1800
                    )
                    if result.returncode:
                        raise ValueError(
                            result.stderr.strip().splitlines()[-1][:240]
                            if result.stderr.strip()
                            else "Processing failed"
                        )

                run(
                    "prepare",
                    "--facility",
                    m["facility"],
                    "--icao",
                    m["icao"],
                    "--split",
                    m["split"],
                    "--phase",
                    m["phase"],
                    "--mount",
                    m["mount"],
                    "--sample",
                    m["sample"],
                    path,
                )
                if m["split"] == "train" and m.get("draft") is True:
                    self.status = {"state": "drafting", "session": session}
                    run("draft", "--session", session, "--model", self.model)
                self.status = {"state": "ready", "session": session}
        except (ValueError, OSError, subprocess.SubprocessError) as error:
            self.status = {"state": "error", "message": str(error)}

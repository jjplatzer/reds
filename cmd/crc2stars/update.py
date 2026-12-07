"""Stage a complete CRC map update for the facilities configured in REDS."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import re
import subprocess

from maps import digest, download


def unpack(path):
    return json.loads(subprocess.check_output(["zstd", "-qdc", path]))


def prepare(work, tag):
    work.mkdir(parents=True, exist_ok=False)
    crc = work / "CRC"
    artccs = crc / "ARTCCs"
    artccs.mkdir(parents=True)
    assets = work / "assets"
    assets.mkdir()
    configs = work / "config"
    configs.mkdir()
    manifest = json.loads(Path("resources/videomaps.json").read_text())
    current = {p.name.split(".")[0]: unpack(p)
               for p in Path("resources/config").glob("*.json.zst")}
    if not current or set(current) != set(manifest):
        raise ValueError("Facility configurations and map manifest disagree")
    settings = work / "services.json"
    download("https://configuration.vnas.vatsim.net/", settings)
    urls = json.loads(settings.read_text())
    for center in sorted({cfg["artcc"] for cfg in current.values()}):
        if not re.fullmatch(r"[A-Z0-9]+", center):
            raise ValueError(f"Invalid ARTCC: {center}")
        download(urls["dataApiBaseUrl"] + "/artccs/" + center,
                 artccs / (center + ".json"))

    converter = work.resolve() / "crc2stars"
    subprocess.run(["go", "build", "-o", converter, "./cmd/crc2stars"], check=True)
    fresh = work / "adaptation"
    subprocess.run([converter, "-in", crc, "-product", "config", "-out", fresh,
                    *sorted(current)], check=True)
    pending = {}
    changed = []
    for facility, old in sorted(current.items()):
        name = facility + ".json.zst"
        new = unpack(fresh / name)
        maps = new["videoMaps"]
        need_geometry = old["videoMaps"] != maps or any(
            not m.get("lastUpdatedAt") for m in maps)
        before = json.dumps(old, sort_keys=True)
        old["videoMaps"] = maps
        for key in ("mapGroups", "videoMapIds"):
            if key in new["starsConfiguration"]:
                old["starsConfiguration"][key] = new["starsConfiguration"][key]
            else:
                old["starsConfiguration"].pop(key, None)
        if json.dumps(old, sort_keys=True) != before:
            raw = json.dumps(old, separators=(",", ":")).encode()
            # The runtime validates the decompressed size before allocating.
            subprocess.run(["zstd", "-q", f"--stream-size={len(raw)}", "-o", configs / name],
                           input=raw, check=True)
        if need_geometry:
            changed.append(facility)
            center = new["artcc"]
            for m in maps:
                key = m["id"]
                if not re.fullmatch(r"[A-Za-z0-9_-]+", key):
                    raise ValueError("Invalid CRC video map ID")
                dest = crc / "VideoMaps" / center / (key + ".geojson")
                dest.parent.mkdir(parents=True, exist_ok=True)
                pending[dest] = f'{urls["videoMapBaseUrl"]}/{center}/{key}.geojson'

    with ThreadPoolExecutor(max_workers=4) as pool:
        list(pool.map(lambda item: download(item[1], item[0]), pending.items()))
    if changed:
        subprocess.run([converter, "-in", crc, "-out", assets, *changed], check=True)
    for facility in changed:
        asset = assets / (facility + ".json.zst")
        sha = digest(asset)
        if manifest[facility]["sha256"] == sha:
            asset.unlink()
        else:
            manifest[facility] = {"release": tag, "sha256": sha}
    (work / "videomaps.json").write_text(json.dumps(manifest, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("work", type=Path)
    parser.add_argument("release")
    args = parser.parse_args()
    prepare(args.work, args.release)

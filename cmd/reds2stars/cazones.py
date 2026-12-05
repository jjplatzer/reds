"""Import CA zones from a legacy REDS checkout into the playback resource."""
import argparse
import csv
import json
from pathlib import Path
import subprocess


def angle(value):
    if value[0] not in "NSEW":
        return float(value)
    degrees, minutes, seconds = value[1:].split(".", 2)
    magnitude = int(degrees) + int(minutes) / 60 + float(seconds) / 3600
    return -magnitude if value[0] in "SW" else magnitude


def coordinate(value):
    lat, lon = value.split(",")
    return [angle(lon), angle(lat)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path)
    args = parser.parse_args()
    source = args.checkout / "resources"
    destination = Path(__file__).resolve().parents[2] / "resources/geo"
    with (source / "nav/us-airports.csv").open() as airports:
        codes = {row["iata_code"]: row["icao_code"] for row in csv.DictReader(airports)
                 if row["iata_code"] and row["icao_code"]}
    result = {}
    files = sorted((source / "configs/stars").glob("*/*.json"))
    if not files:
        parser.error("No legacy STARS facility configurations found")
    for path in files:
        config = json.loads(path.read_text())
        zones = config.get("inhibitZones", {}).get("ca")
        if zones is None:
            continue
        converted = []
        for zone in zones:
            shape = {key: zone[key] for key in ("id", "floor", "ceiling")}
            if zone["type"] == "circle":
                center = zone["center"]
                shape.update(center=coordinate(center) if "," in center else codes.get(center, center),
                             radius=zone["radius"])
            elif zone["type"] == "polygon" and not zone.get("holes"):
                shape["vertices"] = [coordinate(vertex) for vertex in zone["vertices"]]
            else:
                raise ValueError(f"{path}: unsupported geometry for {zone['id']}")
            converted.append(shape)
        result[config["facility"]] = converted
    raw = json.dumps(result, separators=(",", ":")).encode()
    packed = subprocess.check_output(
        ["zstd", "-q", "-c", f"--stream-size={len(raw)}"], input=raw
    )
    (destination / "ca.json.zst").write_bytes(packed)


if __name__ == "__main__":
    main()

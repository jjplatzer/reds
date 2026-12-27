"""Shortlist native stt_check candidates using only time-matched evidence."""

import json
import math
import re
import subprocess


def operators(binary, airport, phrases):
    request = dict(icao=airport, times=[100000], phrases=sorted(set(phrases)))
    result = subprocess.check_output([str(binary)], input=json.dumps(request).encode())
    return json.loads(result)["operators"]


def airports():
    raw = subprocess.check_output(["zstd", "-dc", "resources/geo/apt.json.zst"])
    return {
        a["icao_id"]: (a["latitude_deg"], a["longitude_deg"])
        for a in json.loads(raw)["airports"]
        if a["icao_id"]
    }


def calls(phrases):
    return [p for p in phrases if re.fullmatch(r"[A-Z].* \d+", p)]


def rank(phrases, traffic, names, center):
    lat, lon = center
    ranges = {}
    for plane in traffic:
        distance = math.hypot(
            plane["lat"] - lat, (plane["lon"] - lon) * math.cos(math.radians(lat))
        )
        flight = plane["flight"]
        ranges[flight] = min(ranges.get(flight, math.inf), distance)

    def proximity(call):
        name, number = call.upper().rsplit(" ", 1)
        return min(
            (ranges.get(code + number, math.inf) for code in names.get(name, [])),
            default=math.inf,
        )

    # Keep unmatched telephony last. Break equal distances deterministically.
    return sorted(set(calls(phrases)), key=lambda p: (proximity(p), p))


def decoys(ranked, limit):
    """Shift the number while excluding every observed callsign in this frame."""
    used = {p.upper() for p in ranked}
    result = []
    for call in ranked[:limit]:
        name, number = call.rsplit(" ", 1)
        for offset in range(1, 10 ** len(number)):
            value = (int(number) + offset) % 10 ** len(number)
            fake = f"{name} {value:0{len(number)}d}"
            if value and fake.upper() not in used:
                result.append(fake)
                used.add(fake.upper())
                break
    return result


def hints(phrases, ranked, limit, fake=False):
    selected = decoys(ranked, limit) if fake else ranked[:limit]
    groups = [
        ("Callsigns", selected),
        ("Runways", []),
        ("Frequencies", []),
        ("Fixes", []),
    ]
    for phrase in phrases:
        tag, _, value = phrase.partition(" ")
        if tag in ("runway", "tower", "direct") and " " not in value:
            group = {"runway": 1, "tower": 2, "direct": 3}[tag]
            groups[group][1].append(value)
    return (
        "\n".join(
            f"{key}: {', '.join(values[:cap])}"
            for (key, values), cap in zip(groups, [limit, 8, 8, 10])
            if values
        ),
        selected,
    )

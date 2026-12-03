"""Offline comparison using the original N90 experiment's TAIS reader."""
import argparse
import collections
import math
import random
import statistics
import subprocess
import sys

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("experiment", help="Directory containing compare.py and holdout.py")
parser.add_argument("scorer", help="Built stars_holdout executable")
args = parser.parse_args()
sys.path.insert(0, args.experiment)
import compare as c
import holdout as h

rows, state = c.load_reports()
cases = []
for reports in c.reconstruct(rows, state).values():
    for i, (a, m, b) in enumerate(zip(reports, reports[1:], reports[2:]), 1):
        if not all(c.eligible(r) for r in (a, m, b)):
            continue
        if not a.timestamp < m.timestamp < b.timestamp or b.timestamp - a.timestamp > 30:
            continue
        address = c.normalize_address(a.address, 16) if a.address == b.address else None
        def anchor(r):
            return (round(r.timestamp * 1000), r.lon, r.lat,
                    int(r.vx is not None and r.vy is not None), r.vx or 0, r.vy or 0)
        cases.append((address or "invalid", h.turn_category(reports, i), *anchor(a),
                      round(m.timestamp * 1000), m.lon, m.lat, *anchor(b)))

directory = h.cache_directory(c.load_index())
stream = "".join(" ".join(map(str, row)) + "\n" for row in sorted(cases))
result = subprocess.run([args.scorer, str(directory)], input=stream, text=True,
                        capture_output=True, check=True)
print(result.stderr.strip(),file=sys.stderr)
groups = collections.defaultdict(list)
clusters = collections.defaultdict(list)
for line in result.stdout.splitlines():
    addr, turn, gap, density, source, method, accepted, *values = line.split()
    errors = list(map(float, values))
    groups["overall"].append(errors)
    clusters[addr].append(errors[1] - errors[3])
    if accepted == "1":
        for key in ("common", turn, method, source,
                    "gap " + h.gap_category(float(gap) / 1000),
                    "interiors " + ("3+" if int(density) >= 3 else density)):
            groups[key].append(errors)

print("support,method,n,MAE,RMSE,median,P95,P99,max")
for name, errors in groups.items():
    for method, column in zip(("linear","baseline","25%","50%","75%","100%"), zip(*errors)):
        ordered = sorted(column)
        n = len(ordered)
        print(name,method,n,*(round(v,3) for v in
              (statistics.mean(ordered),math.sqrt(statistics.mean(x*x for x in ordered)),
               statistics.median(ordered),ordered[math.ceil(.95*n)-1],
               ordered[math.ceil(.99*n)-1],ordered[-1])),sep=",")
rng = random.Random(23)
pairs = [(sum(values), len(values)) for values in clusters.values()]
bootstrap = []
for _ in range(2000):
    sample = rng.choices(pairs, k=len(pairs))
    bootstrap.append(sum(x for x,_ in sample) / sum(n for _,n in sample))
bootstrap.sort()
print("50% paired MAE improvement, aircraft bootstrap 95% interval (m)",
      bootstrap[49], bootstrap[1949])

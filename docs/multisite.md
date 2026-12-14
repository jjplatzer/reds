# Phase one · Multi-facility surveillance pilot

**Keep the 60 s production policy.** Take time-aligned CA with ground velocity
forward for validation. It improved both position and velocity against withheld
TAIS. No observed long outages in this small sample could validate extending
recovery. This is exploratory, with two days and no independent ground truth.
See [the original experiment](smoothing.md) for gates, noise parameters,
scoring conventions and the historical N90 results.

## Sampling and coverage

As of Dec 14 2026 the newest indexed ADSB.lol day was Dec 12 (released
Dec 13 21:51 UTC). Require an actual published index. D01 and S46 started
Dec 14 at 14:36 UTC. Both have TAIS in the 14:40 window but no paired day.
Do not score these as failures. D10 and HNL have no TAIS subscription.

Probe Wednesday Dec 9 20:20 and Saturday Dec 12 16:00 UTC, five minutes
each, covering different US daytime traffic periods. A80 and CVG lacked
the first prefix. No adjacent parts were fetched, so receipt-window boundaries
censor some tracks. Within each window take up to 24 addresses with at least
three reports in a strict generation, excluding the original tuning partition
(ICAO divisible by three), in increasing SHA-256 order of lowercase six-digit
addresses. Sample before checking ADS-B coverage. This favors continuing
tracks. 426 indexed traces for 432 aircraft-window selections totaled
24,266,645 compressed bytes. Only the matching TAR byte ranges were fetched.

TAIS counts include parsed track events. Clean counts are non-stale direct
or rebroadcast rows, AC distinct addresses with clean rows. Observed counts
are extended gate passes / candidate adjacent 10–120 s intervals. Synthetic
counts are extended passes / eligible 60–120 s blocks. Last columns are
fitted equivalent lag (ms), common withheld points and unshifted polyline /
shifted CA+velocity MAE (m). This descriptive table includes training windows.

| Site | Dec | TAIS | Clean | AC | Observed | Synthetic | Lag | Points | MAE |
|---|---|---:|---:|---:|---:|---:|---:|---:|---|
| A80 |12|14507|1172|24|36/49|165/214|−184|2568|9.94 / 9.24|
| A90 |9,12|18029|2620|43|132/186|241/339|−134|3282|10.32 / 10.15|
| C90 |9,12|21224|1939|44|140/172|320/366|−174|4499|9.45 / 8.29|
| CVG |12|4418|923|22|35/44|158/187|−221|2499|7.97 / 7.04|
| D01 |14|5065|—|—|—|—|—|—|—|
| I90 |9,12|18531|2111|42|91/121|300/367|−178|4217|10.67 / 8.94|
| MIA |9,12|36164|1626|38|84/134|231/339|−223|3484|18.87 / 17.15|
| N90 |9,12|34449|3001|45|107/119|311/342|−151|4210|10.86 / 9.61|
| NCT |9,12|16245|2541|45|94/109|328/359|−199|5029|10.39 / 8.77|
| PCT |9,12|40700|2156|39|136/173|291/350|−209|4035|10.72 / 8.86|
| S46 |14|1181|—|—|—|—|—|—|—|
| SCT |9,12|24701|3183|47|117/120|428/435|−190|6788|10.25 / 8.79|

Across paired windows 2,504 drops and 2,745 acquisitions were lifecycle
markers. 2,680 rows arrived >15 s after measurement. No facility-wide
receipt silence over 10 s inside sampled parts. Missing prefixes alone
cannot identify archive outages. Adjacent gaps can reflect normal cadence,
omissions or processing. Apply the same strict identity and lifecycle checks
before splitting long generations. 972/1,227 adjacent candidates passed
including 103/125 over 20 s and none observed ≥60 s. No accuracy inference
or justification for >120 s trials. Synthetic rejections across bands included
139 empty slices, 1,586 failed assistance and 1,627 failed recovery gates.
These are grouped reasons, not attribution to specific sensors.

## Availability

19,673 ADS-B, 1,757 ADS-R, 56 MLAT and 49 TIS-B rows. Exclude the last two
sources and 158 stale rows. Median/P95 positive clean reporting intervals
3.12/16.39 s. Offsets resolve to centiseconds. Per-field ages unavailable.
Counts indicate presence only. AC and overlapping candidate blocks count
at least one present field, strictly interior for blocks, before path gates.

| Population | N | Position | Speed | Track | Track rate | Roll | NACp | NACv | Vertical |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Rows |21272|21272|21268|21203|32|42|5111|5306|20946|
| AC |374|374|374|374|4|7|364|372|374|
| Blocks |18086|15851|15845|15844|145|183|11574|11970|15845|
| Climb |5533|5533|5533|5525|13|13|1354|1398|5533|
| Level |7774|7774|7774|7773|3|3|1829|1937|7774|
| Descent |7639|7639|7639|7630|16|26|1851|1896|7639|
| Unknown phase |326|326|322|275|0|0|77|75|0|
| A1 |2882|2882|2881|2866|0|1|2711|2881|2865|
| A2 |446|446|446|446|16|24|421|445|445|
| A3 |1426|1426|1426|1426|8|8|1423|1423|1369|

Phase proxies use ±300 ft/min. Sparse emitter category unknown on 15,960
rows. Diagnostics also report A0/A4/A5/A7. No forward fill. Enhanced fields
are too concentrated to fit or validate a constraint. Wind also separates
ground track rate from the turn rate inferred from bank and airspeed.

## Registration and geometry

At TAIS measurement times interpolate raw consecutive same-source clean
positions separated by ≤5 s without a break. Use speeds ≥30 m/s and residuals
≤100 m. Fit displacement ADS-B minus TAIS = b + τv with a constant horizontal
translation b and scalar τ. Divide the sum of centered displacement/velocity
dot products by centered velocity sum of squares. The equivalent time is
ill-conditioned for nearly constant velocity. Shared surveillance sources,
track processing, velocity errors and speed-dependent spatial bias confound
clock attribution. Receipt delay is measured separately.

4,239 pairs give τ = −181 ms, b = (−1.33, 1.49) m east/north, mean receipt
delay 10.197 s. Minute fits range −188 to −176 ms. Climb, descent and level
give −147, −197 and −216 ms. ADS-B gives −175 ms versus ADS-R −463 ms
(342 matches on 24 addresses). Per-address interquartile range −327 to
−157 ms with ≥10 matches. These descriptive fits are **never** applied.

Freeze −156 ms from the equally weighted A90/C90 Dec 9 fits (−154.8 and
−156.6 ms). Move ADS-B knot times earlier and revalidate the entire chain,
including receipt. Keep the original chain gate too. No spatial correction.
Evaluate Dec 12 on eight other sites excluding every calibration contributor.
Original smoother q settings were frozen in November. The prior exploratory
analysis saw aggregate discrepancies across sites. This is a retrospective
split, not a prospective test.

For raw polyline P and TAIS endpoints a,b use corrections A=a−P(t0),
B=b−P(t1). Cubic knots use P(t)+(1−u)A+uB for normalized time u.
Add (B−A)/duration to measured ground velocity. If unavailable, NACv zero,
over 800 kt or ≥30 m/s from the corrected centered secant, use that secant.
Endpoint tangents are one-sided secants. Shared derivatives give C1 interior
continuity. Mean endpoint velocity mismatch to TAIS was 3.03 m/s over
28,630 endpoints. No guarantee of C1 across TAIS boundaries. Require all
three quadratic derivative controls to advance along each edge and stay
within 800 kt, plus the original latitude and short-leg hull checks. Convexity
extends the bounds to every time between knots. No extrapolation.

## Independent comparison

Common 60–120 s support, 1,227 blocks, 19,993 withheld points on 139 aircraft.
Position in metres, V mean velocity error in m/s, R RMS second difference
in m/s². Gain intervals use 1,000 paired whole-aircraft bootstrap draws
versus the polyline. Shared data and small day counts limit generalization.

| Model | MAE | RMSE | P95 | P99 | Along | Cross | V | R | 95% gain |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| Polyline |10.56|14.45|25.56|45.12|7.80|5.32|2.62|2.42|ref|
| CV |15.88|20.25|37.76|59.98|13.93|4.88|2.37|1.09|−6.33…−4.36|
| CV+V |13.03|17.10|31.26|51.57|10.88|4.97|2.25|1.13|−3.01…−1.93|
| CA |16.97|21.60|40.63|64.04|15.45|4.31|2.44|1.13|−7.64…−5.18|
| CA+V |12.76|16.84|30.99|51.47|10.54|5.04|2.24|1.13|−2.73…−1.68|
| Residual |13.72|17.92|33.21|54.57|11.54|5.08|2.24|1.14|−3.80…−2.55|
| Cubic |10.44|14.32|25.65|44.31|7.84|5.10|2.68|2.60|0.05…0.18|
| Shifted cubic |10.31|14.22|25.30|43.77|7.78|4.96|2.70|2.68|0.15…0.36|
| Shifted polyline |10.43|14.35|25.32|45.12|7.73|5.20|2.64|2.56|0.05…0.22|
| Shifted CA+V |9.29|13.13|22.74|41.16|6.74|4.81|2.25|1.13|0.93…1.58|

The linear endpoint correction already cancels constant along-track lag at
constant velocity. The smoother instead trades correlated endpoint offsets
against trajectory dynamics. Shifting mainly changes along error (10.54 to
6.74 m) while velocity changes little. This supports a registration effect,
without identifying the physical cause.

| Seconds | All | Extended gate | Common | Common existing / shifted CA | All existing / shifted CA |
|---|---:|---:|---:|---:|---:|
|5–10|1272|856|799|4.83 / 4.68|5.20 / 5.09|
|10–20|1876|1502|1281|5.65 / 5.40|7.75 / 7.60|
|20–30|1816|1559|1542|7.73 / 7.37|11.70 / 11.37|
|30–60|1764|1502|1478|9.20 / 8.48|19.46 / 18.85|
|60–120|1482|1251|1227|10.56 / 9.29|44.36 / 43.27|

Existing here means 50% assistance or extended corrected polyline. Failed
fits revert to that policy, then TAIS Hermite or a scoring-only chord if
unavailable. The CSV separates base and production (60 s) proxies. Both use
the chord for long blocks and score 195.15 m on common support. All-block
shifted CA P95/P99 reach 156/939 m due to unsupported gaps. Never treat
chord proxies as production displays. Coverage dominates the tails.

Cached macOS arm64 Release, 18 sequential studies including diagnostics,
30.65 s elapsed, 31.80 CPU s, maximum process RSS 39.3 MiB (not simultaneous
sum). Raw cubic fits used 0.017 CPU s and shifted CA fits 0.092 s excluding
shared validation. Pooling is separate and retains distances for exact
quantiles. Pool only bounded batches.

## Phase two

First repeat on independent days including the two new sites and target
the high MIA tails. Compare source-aware registration against this fixed
control. Then test learned blend weights and adaptive process/measurement
covariances against simple model selection by duration, maneuver and trace
quality. Retain hard lifecycle gates. Calibrate confidence for exceeding
explicit error thresholds on held-out aircraft, dates and sites, reporting
risk versus abstention and reliability separately for real coverage and
synthetic accuracy. No ML or production change in this pilot.

## Reproduce

Use the existing read-only archive access and set TAIS_BUCKET, AWS_PROFILE
and AWS_REGION. Start in the repository root with a fresh private workspace.
Use Bash. The preparation step accepts only HTTP 206 with exact byte ranges,
checks gzip integrity and atomically caches individual traces. Keep logs,
scores and traces private. Data credit [ADSB.lol contributors](https://www.adsb.lol/)
under [ODbL](https://opendatacommons.org/licenses/odbl/1-0/).

```bash
set -euo pipefail
umask 077
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target stars_gaps stars_adsbfusion_tests
ctest --test-dir build -R stars_adsbfusion
go test -race ./net/tests/holdout
export SCORER=$PWD/build/net/stars_gaps
work=$(mktemp -d)
go build -o "$work/hold" ./net/tests/holdout
cd "$work"
for d in 09 12 14; do
  case $d in
    09) hm=2020 ;;
    12) hm=1600 ;;
    14) hm=1440 ;;
  esac
  day=2026-12-$d
  if [[ $d != 14 && ! -s $day.zst ]]; then
    gh release download adsb-index-$day -R jjplatzer/reds -p index.json.zst -O "$day.zst"
  fi
  sites="A80 A90 C90 CVG I90 MIA N90 NCT PCT SCT"
  if [[ $d = 14 ]]; then sites="D01 S46"; fi
  for f in $sites; do
    w=$f$d
    stamp=${day}T${hm:0:2}:${hm:2}:00Z
    prefix=tais/v1/$f/2026/12/$d/${hm:0:2}/$hm-
    keys=$(aws s3api list-objects-v2 --bucket "$TAIS_BUCKET" --prefix "$prefix" --query 'Contents[].Key' --output text)
    if [[ -z $keys || $keys = None ]]; then echo "Missing $prefix"; continue; fi
    mkdir -p "$w/tais"
    for key in $keys; do
      [[ $key = *.jsonl.zst ]] || continue
      [[ -s $w/tais/${key##*/} ]] || aws s3 cp "s3://$TAIS_BUCKET/$key" "$w/tais/"
    done
    if [[ $d = 14 ]]; then ./hold "$w" inventory "$f" "$stamp"; continue; fi
    ./hold "$w" prepare "$f" "$stamp"
    ./hold "$w" study "$f" "$stamp" >"$w/study.csv" 2>"$w/study.log"
  done
done
cat */study.log | ./hold diagnostics
cat */scores | ./hold pool >pool.csv
awk '$1=="align"{print $2}' A9009/study.log C9009/study.log | sort -u >train
awk 'NR==FNR{x[$1]=1;next} !($1 in x)' train {A80,CVG,I90,MIA,N90,NCT,PCT,SCT}12/scores | ./hold pool >held.csv
```

Restrict either glob to a facility (e.g. MIA*/scores) for its own bootstrap
and diagnostics. The log gives observed duration in ms, gate result and
receipt span, plus drop/acquisition/latency/silence counts. Scores contain
ICAO, band, motion, common and first-point flags then six values per model
in Go model order. Use the same input order for identical bootstrap draws.
The original N90 tables describe PR #228. Running the expanded scorer adds
arms to common support and uses extended fallback for rejected fits.

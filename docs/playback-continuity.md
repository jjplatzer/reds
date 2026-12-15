# Playback continuity

## Protocol frozen before scoring

Retain the promotion criteria in [the first continuity study](trajectory-continuity.md).
December 11 and 12 are development, December 13 replication. Use N90,
MIA and C90. Keep D01, S46 and SDF untouched. Evaluate 90 seconds only
against 60 seconds unless longer natural gaps justify more. Do not tune CA.
Compare identical observations at recorded receipt, with preloading,
with an order-preserving shift toward MRT and with controlled delays.
Use fixed interior scoring minutes to reduce window-edge censoring.

## Decision

Keep receipt-based lifecycle, the 60 s cap including receipt, 180 s TAIS
lookahead, minute-aligned +180 s trace requests, 30 s expiration, 20 s
internal spacing, 128 edges, 256 interests and [the #231 model](trajectory.md).
Do not promote any challenger. Preserving validated brackets across
minute changes is the most promising intervention. It cut potential
stationary time by 11.9% but increased the number of resumes and failed
to establish the required independently verified moving-time gain or GUI
noninferiority. The strongest effect came from C90. This intervention
was designed after observing the clock comparisons and is exploratory
even on Dec 13. Only the test target enables it.

The [previous criteria](trajectory-continuity.md) require 30 new aircraft,
10% less verified moving clamp time, no new lifecycle/association errors,
P99 below 144.69 m, velocity error below 5 m/s and less than 5% P99 GUI
overhead. The new natural recovery sample yielded seven aircraft.
Independent lifecycle truth and full GPU timings are unavailable.

## Data

TAIS receipt windows in UTC, December 2026. Each cell gives addressed
aircraft with traces / requested, before the runtime identity and
subscription gates. The hash filter and 24-aircraft cap are disabled
in population mode. Inputs include terminal traffic and low approaches.
Primary scoring keeps the prior high-speed altitude screen.

| Day | N90 | MIA | C90 |
|---|---|---|---|
|11|22:40 185/186|22:00 343/347|22:00 303/308|
|12|22:40 159/159|16:00 445/448|16:00 168/171|
|13|20:10 362/362|20:10 191/192|20:10 217/220|

The N90 listing included Dec 7–15 at capture. Each selected site had
the adjoining five-minute parts. The latest published trace index was
Dec 13. Raw retention moves and names alone do not prove complete coverage.
The natural replication uses **all six parts 20:00–20:30** per site,
with 633, 345 and 377 distinct cached daily traces respectively. Across
dates there were 2,958 site-day trace files, 177,706,697 compressed bytes.
Each cache miss uses exact validated HTTP 206 ranges, potentially split
across parts. No daily tar downloads. No missing transfer was counted as
absence. Counts describe payload, excluding headers, redirect requests,
index and TAIS downloads. The local fixture's index contains the acquired
population only. An absent key for a peripheral track from the warm-up
window does not establish absence from the public index.

## Paired playback

The same immutable source windows drive Traffic, the published Fusion
index, the offline trace service and recovery feedback. Feed all fusion
candidates including temporarily hidden tracks as the pane does. Score
visible tracks only. Batch times on experimental copies change together
for Traffic and Fusion. No archive edits. For comparability load three
parts up front, advance in 500 ms steps for five minutes and score the
middle 240 s. This isolates delivery timing from TAIS download latency.
These are accelerated replays. Three worker/event-loop passes per step
approximate settled playback. Eight passes test better readiness and
consume extra CPU. A pass cannot guarantee a completed trace.

A potential hold is an unchanged displayed position at 1e-7 degree
precision on adjacent steps of one track, generation and address with
reported speed above 60 kt, altitude at least 1,000 ft, excluding explicit
coast, freeze and pseudo reports. No assertion that every hold is artificial.
Raw position substitutes only when the pane would have no fused display.
A resume requires motion in that same generation. Duration and jump
quantiles are conditional on completed episodes. Lifetime changes can
alter both denominators. Display seconds count eligible aircraft time.

| Dec 13 policy | Display s | Hold s | Resumes | Hold median/P95 s | Jump median/P95/P99 m | Hold fraction reduction pp (95% interval) |
|---|---:|---:|---:|---|---|---|
|A recorded|154314|13222.5|404|4.5 / 18|731 / 2393 / 3237|reference|
|B ready|154376|13035.5|412|4.5 / 16.5|731 / 2481 / 3237|0.125 [0.029, 0.221]|
|B reuse|154803|11652.5|435|5 / 11.5|698 / 2317 / 3237|1.045 [0.807, 1.272]|
|B prepared (reuse + ready)|154983.5|11393|435|5 / 11|689 / 2157 / 3133|1.221 [0.963, 1.456]|
|Delivery −5 s|156142.5|11957.5|283|5.5 / 27.5|1027 / 5001 / 5997|0.707 [0.468, 0.933]|
|Delivery +5 s|151368|21186.5|885|5 / 17|730 / 2986 / 4280|−4.799 [−5.486, −4.197]|
|C MRT|157294.5|10160|279|21.5 / 26.5|1901 / 5931 / 6749|1.050 [0.568, 1.509]|
|C combined (MRT + ready)|157287.5|9961.5|281|21 / 26|1930 / 5909 / 6749|1.181 [0.692, 1.644]|

The interval is the 2.5/97.5 percentiles of 1,000 paired bootstrap
draws with the median estimate shown. Resample whole shared aircraft-day
clusters (number/generation surrogate if unaddressed), aggregating across
facilities. Dec 13 had 1,090 shared clusters for readiness/reuse, 887 for
MRT. Totals include all displayed observations. These conditional intervals
do not capture date-to-date uncertainty or uncertainty from changing
membership. On Dec 11 and 12 the recorded holds were 32,422 and 15,685 s.
Five extra seconds added 18,570 and 8,577.5 s respectively. The MRT
comparison reduced the paired hold fraction by 2.134 and 1.373 pp but
Dec 12 P95 jump rose from 2,214 to 5,387 m. No tuning on these outcomes.
The N90 Dec 12 paired sparse/full runs gave 1,683.5/1,713 s and 70/77
resumes. Neither is directly comparable to #232's full 300 s with
different candidate feedback. Filling the disk cache alone is insufficient.

D, shifting the entire playback clock, merely reindexes identical states
at matching simulation times with preloaded archives. It cannot change
receipt minus MRT. No separate live latency benefit was measured.
Changing availability by ±5 s instead isolates that discrepancy. C uses
the latest MRT in each batch capped by actual receipt, preserving stale
batches and a nondecreasing watermark in recording order. Plan-only
batches use a nominal 10 s advance behind the same ordering guard.
This is a retrospective approximation. It changes lifecycle as well as
motion, including eligibility and generation resets. Do not mix an
advanced symbol clock with receipt-clock history, datablocks or alerts.

At 512 px radius, divide metres by 72.34, 144.69 or 289.38 at 20, 40 or
80 NM respectively. A's median/P95/P99 at 40 NM were 5.1/16.5/22.4 px.
Prepared yielded 4.8/14.9/21.7 px. The MRT P95 was 41.0 px.

## Attribution and remaining risk

On Dec 13, 8,943.5 s were clamped, 4,049 raw and 230 held after recovery.
The diagnostic rejection dimension overlaps these display methods.
Across 26,445 held half-second steps the first reason was no successor
5,110, no usable trace 11,561, validation 5,099, duration 588 and
barrier 4,087. A validation label on raw fallback can also mean a
recovery candidate had no available proof by the discontinuity.
The independent trace status dimension gives 12,761 unrequested,
87 absent, 9,385 pending, 998 invalid and 3,214 available steps.
Unrequested includes unusable or ambiguous identities and subscription
pressure. The active population peaked above 340 against a 256 cap.

Reuse holds the previous immutable slice only for a pending replacement
on the same indexed trace key and UTC day, with history and the entire
recovery horizon still covered. Both validation chains remain mandatory.
No additional request, single-sided extrapolation or new subscription.
Pending steps fell to 3,252, but no-successor and barrier counts were
unchanged. Hold seconds at N90/MIA/C90 fell from 3015/2712.5/7495 to
2778/2595/6279.5. More worker passes also cost more and can change timing.

As a separate cross-check, require two adjacent unrequested raw/clamped
epochs, a direct airborne ADS-B bracket within 100 m of the anchor,
ordered spacing ≤10 s, speed 30–410 m/s and a bracketing report over
150 m from the held location. The decoder reads these traces outside
Fusion. A repeated control, reuse and prepared each produced 86 s of
such corroboration at N90 and none elsewhere. The check cannot certify
ground truth, unique association or motion at every instant. It does
not score ADS-B-assisted positions against their own observations.

## Terminal timing

The three-part Dec 13 inputs had 89 matched type-A terminal sequences.
Median/P95 final active MRT to drop receipt was 12.21/29.32 s, with
12.33/28.89 at N90 (43), 13.61/24.80 at MIA (23) and 11.71/30.32 at
C90 (23). Airport field medians included ORD 11.68 s (19), JFK 11.59
(13), MIA 13.60 (9) and EWR 12.46 (7). These are plan fields, which
can differ from the actual landing airport as in the LDJ example.

Holding everything else fixed, ending at drop MRT instead of receipt
would advance the boundary by 1,038.6 s total (median 11.44, P95 13.12).
Ending at the last active MRT would advance it another 300.2 s (median
0.944, P95 16.177). In 39 sequences the two MRTs coincided. Nine showed
coast after the last active measurement, median onset 7.47 s. No explicit
freeze in this subset. The plan-deletion join by local plan number found
53 later deletions across all categories, median 174.27 s after drop.
Reuse and window censoring limit this association. All are event-time
differences, not guaranteed displayed lifetimes.

The symbol clamps before explicit coast or frozen conditions reach Traffic.
An absent CST or ZZ is not evidence that the aircraft is still moving.
Coast and freeze stop interpolation but now permit a subsequent explicit
drop to be recorded against that run. Reacquisition, address change or
missing archive interrupts this link. Keep removal at receipt. Never infer
a drop from a runway, low altitude or archive horizon. Special-condition
retention remains in the pane. Headless Traffic trials omit that controller
callback. Premature removal, false continuation and misassociation rates
against independent truth are unknown. No lifecycle change ships.

## Duration and accuracy

Across the six development five-minute windows 876 of 1,099 trace-backed
interruptions through 60 s passed. Another 8/8 passed in (60,90].
For replication use the three full half-hours. Excluding development gap
aircraft leaves 1,065/1,218 through 60 s (27,103 recovered MRT seconds).
The 90 s challenger added 7/11 (408 s, at most 135.8 visible clamp seconds).
One of three N90 and six of eight C90 cases passed. MIA had no case.
With the same 128-edge cap, one further case passed through 120 s, two
through 180 s and none more through 300 s. No rationale to extend global
lookahead or expiration. These checks use the #232 run and endpoint gates,
not a new ADS-B lifetime. Results are upper bounds on displayed gains.

The #232 masks suppress reports before constructing trial runs and
retain explicit barriers. Compare with withheld TAIS in the half-hours
including all sample aircraft. CA remains frozen. Longer bridges use the
bounded corrected polyline. Position MAE/RMSE/P95/P99 in metres and
mean velocity error in m/s follow.

| Receipt band | Valid / cases | Points | MAE | RMSE | P95 | P99 | Velocity |
|---|---:|---:|---:|---:|---:|---:|---:|
| through 60 s |514/581|3423|11.47|18.32|32.52|58.44|2.56|
| 60–90 s |1061/1211|9716|12.79|16.91|34.18|55.01|3.32|

Accepted endpoints passed 10 micrometre checks. These are position
constraints, not guarantees of velocity continuity. The longer band
had 1.32° mean heading error and 4.00 m/s² RMS second difference.
Correlated reference observations and overlapping masks limit inference.

## Cost and regression coverage

Context lives in Trail even for unmatched reports. `display()` still
returns null on raw fallback. Read `context()` before the next update.
The absolute timestamps and state flags use 96 bytes inline. On arm64
Trail is 200 bytes, FusionTrack 64, Run 64. There is one extra pointer
per run and no new per-frame diagnostic map or observation copy.
Existing cursors validate their bracket after replacement, scan up to
eight steps and binary search large jumps. The first lookup can allocate
a normalized address. Pre-existing generation searches and QMap lookups
remain logarithmic. A pending index retains the previous publication.
A null TAIS window cannot distinguish a failed fetch from one still in
flight. No end-of-coverage assumption is used for removal.

Serial N90 replication, macOS arm64 Release. Times are mean/P95/P99
milliseconds per 500 ms epoch, including queue waits and instrumentation.
Process peak RSS includes fixture setup. CPU can exceed wall time.

| Policy | CPU ms | Wall ms | Peak RSS MiB |
|---|---|---|---:|
|recorded|27.18 / 35.93 / 39.16|12.14 / 12.00 / 13.77|246.7|
|reuse|27.56 / 37.43 / 42.21|12.63 / 13.09 / 14.84|252.7|
|prepared|34.03 / 75.80 / 89.46|15.63 / 28.26 / 35.15|254.3|

The separate 600-frame N90 TAIS-only pane benchmark exercised traffic,
alerts, history, fonts and actual STARS draw-command generation at
1440 × 1000. Mean/P95/P99 7.51/4.83/11.96 ms including initialization,
6.04 process CPU seconds. End/peak RSS 413 MiB, live/allocated malloc
zones 223/432 MiB. No GPU submission, presentation or assisted GUI A/B.
Peak and allocator measures are whole-process. Offline requests were
zero. Disk hits/misses and local index size are logged per run. Eviction
rates and server request counts were not instrumented.

Dec 13 single-part index builds took 316/311/624 ms C90/MIA/N90.
199 cold recovery successes averaged 4.90 µs with P95/P99 17.58/24.75 µs.
Cached probes averaged 45 ns with P95/P99 62/96 ns. Three sequential
256-track P99 runs gave 0.310, 0.286 and 0.457 ms. The previous 6.177 ms
did not repeat. In run two 50/100/200/512 tracks gave 0.088/0.087/0.259/
0.613 ms. At 256, stride 8, large jumps and reverse gave 0.272/0.395/
0.408 ms. Archive replacement, UTC midnight, delayed drops, repeated MRT,
identity, seeks and raw fallback also have deterministic regression tests.

## Reproduction

Build Release with tests as in [the prior study](trajectory-continuity.md).
Set WORK and TAIS_BUCKET. Keep recordings private. Retain the original
TAIS directory structure under WORK, including one part on each side of
each listed window and all six Dec 13 parts per facility. See the
[archive download recipe](calibration.md). Place the released daily
index in WORK/YYYY-MM-DD.zst. Run population once for each five-minute
input using a directory under WORK with only that part in tais/. For
Dec 13, symlink each adjacent input's traces directory to the central
site-day traces directory before preparing it. The downloader is serial
per process and caches validated compressed traces. Run at most three
site jobs at once. Stop on missing transfers. Reproduction requires
retained copies after expiry.

```bash
set -eo pipefail
cmake --build build --target stars_fusion_tests stars_continuity stars_radar_tests
go build -o "$WORK/hold" ./net/tests/holdout
go build -o "$WORK/reduce" ./net/tests/playback
go build -o "$WORK/stats" ./net/tests/continuity
bin=$PWD/build/stars
cd "$WORK"
export STARS_CONTINUITY_DIR=$WORK
for day in 11 12 13; do
 for site in C90 MIA N90; do
  w=$site$day
  if [[ $day = 13 ]]; then hm=20:10
  elif [[ $site = N90 ]]; then hm=22:40
  elif [[ $day = 11 ]]; then hm=22:00
  else hm=16:00
  fi
  export STARS_FUSION_TEST_AT=2026-12-${day}T${hm}:00Z STARS_SITE=$site
  export STARS_CONTINUITY_TRACES=$WORK/$w/traces
  ./hold "$w" population "$site" "$STARS_FUSION_TEST_AT"
  modes="recorded ready minus5 plus5 mrt combined"
  if [[ $day = 13 ]]; then modes="$modes reuse prepared"; fi
  for policy in $modes; do
    STARS_POLICY=$policy "$bin/stars_fusion_tests" continuityReplay -maxwarnings 100000 |
      ./reduce | gzip -1 >"$w/$policy.summary.gz"
  done
  if [[ $day = 13 ]]; then
    "$bin/stars_continuity" . "$site" 2026-12-13T20:00:00Z 6 "$w/traces" |
      awk -v w="$w" '$1=="gap" && !$2 {print > (w "/gaps")} ($1=="gap" || $1=="point") && $2 && $4<=90000' >"$w/ref"
  else
    "$bin/stars_continuity" . "$site" "$STARS_FUSION_TEST_AT" 1 "$w/traces" >"$w/natural"
  fi
 done
 ./reduce "C90$day" "MIA$day" "N90$day"
done
cat ???1[12]/natural >dev
cat ???13/gaps >rep
./stats -disjoint dev rep
./stats ???13/ref
STARS_CONTINUITY_LOAD=1 "$bin/stars_fusion_tests" continuityLoads
"$bin/stars_radar_tests" playbackFrames
```

Start with fresh result files. The reducer emits timing, lifecycle,
hold, corroborated moving steps and hashed cluster counts. It discards
raw positions. Summaries give count, mean, median, P95 and P99. Use
macOS time -l or GNU time -v for RSS. Worker contention affects timing
and sample availability. Repeat serially for resource comparisons.

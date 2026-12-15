# Continuity study

## Decision rule frozen before scoring

Use Dec 11 for development and Dec 12 for replication (N90 22:30–23:00
UTC, December 2026). Other cached windows are descriptive. Group by ICAO.
Reserve D01, S46 and SDF. Permit promotion only with at least 30 independent
aircraft with additional natural recoveries on replication, at least 10%
less verified moving clamp time, no new lifecycle or association violations,
synthetic P99 below one pixel at 40 NM radius on a 1024 px diameter scope,
velocity error below 5 m/s and less than 5% P99 GUI overhead. Missing
evidence fails closed. No parameter tuning.

## Recommendation

Keep the 60 s receipt cap, 30 s coast expiration, 180 s lookahead,
20 s ADS-B edge limit and #231 CA parameters. Test a 90 s two-sided
bridge next on a larger sample. Do not retain terminal tracks on the
strength of ADS-B alone. A larger global archive horizon produced no
additional eligible natural bridges here. The playback evidence points
first to investigating clamp and raw fallback, especially observation
availability. The sample cannot rank all causes in a fully populated cache.

## Implementation and scope

`FusionTrack::context` accompanies reconstructed displays only. Original,
explicit coast/freeze and unmatched raw fallbacks still use their existing
lifecycle. No context initiates a request. Times are absolute Unix ms,
zero when unavailable. Subtract the playback epoch on demand. The next
candidate across a long interruption must still pass recovery validation.
A known drop has its own measurement and receipt fields. A discontinuity
can precede a later drop, as in the LDJ example below. A missing successor
alone never establishes termination.

The horizon is the exclusive end of consecutive indexed five-minute
windows with parts from the current window. This verifies file presence,
not uninterrupted FAA delivery or finality of a listing. During asynchronous
replacement the last published index remains authoritative. Loading denotes
index build, missing includes unavailable windows. TaisCache exposes both
failed and still-fetching windows as null. The trace state distinguishes
unassociated, pending, invalid and available brackets. Only immediate
position-bearing airborne ADS-B/ADS-R neighbours are exposed. A bracket
alone gives no permission to bridge a break. Existing chain validation
remains mandatory.

Each cursor validates the upper-bound invariant on every use. Advancing
k entries costs O(k), amortized constant for sequential sampling. After
eight increments or a failed lower bracket, binary search costs O(log n).
Direction changes and replacements require no pointer invalidation because
only an integer survives and both sides are rechecked. The current radar
sample reuses this bracket. The pre-existing run identity search, interest
map lookup and history searches remain separate. No per-query vectors or
new maps. On arm64, context adds 72 bytes inline, two indices and a cached
QString add 40 to Trail (104 total), 112 bytes per displayed track before
address payload and allocator rounding. Existing map node links are unchanged.
A run adds one pointer (56 bytes total). Interest has a pending flag.
Address normalization can allocate at initialization. This is a layout
measurement, not allocator-inclusive retained heap.

## Naturally occurring interruptions

Ten five-minute TAIS windows starting Dec 11 22:00 UTC paired with cached
ADSB.lol ranges from the earlier calibration and outage audit. Use local
copies because the live seven-day retention window moves. Dec 12 was the
latest published index at audit. No external facilities were used.

The production run builder identifies interruptions with a successor
before testing the duration gate. Exclude ambiguous track-number/address
mappings across the whole input, missing addresses and intervals over
600 s. This deliberately loses some valid recoveries. Of 2,507 candidate
interruptions, 806 had a cached trace file. Missing files reflect sampling,
not necessarily unavailable source data. The following counts compare
successful paths with those files. Duplicate MRT and repeated position
counts describe consecutive usable rows and can include plan updates.

| Site | Rows | Equal MRT | Same position at later MRT | Delay >30 s | Drops | Paired | 60 s | 90 s |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| A80 |10212|156|6|1|175|75|57|57|
| A90 |3217|59|10|0|24|97|65|68|
| C90 |10588|114|4|0|89|113|94|100|
| CVG |3417|9|0|0|50|83|65|66|
| I90 |8602|96|20|0|89|77|53|57|
| MIA |12814|108|36|3|84|83|65|66|
| N90 |8162|163|4|1|83|79|78|79|
| NCT |9517|209|8|1|181|60|46|46|
| PCT |7654|215|14|0|153|67|59|60|
| SCT |13777|321|31|1|116|72|66|67|

Within 60 s, 648/786 passed, spanning 18,345 measurement seconds.
In (60,90] s 18/20 passed, another 1,064 s across 18 aircraft.
The longest accepted receipt span was 88.896 s. No longer paired cases.
Acceptance across the 806 rose from 80.4% to 82.6%. Bounds on potential
visible clamp use the interval from max(first receipt, first MRT) to
min(next receipt, first MRT + 30 s). The 60 s limit alone explains
339.8 of 3,015.0 potential clamp seconds (11.3%). These are upper bounds.
An expired target contributes no additional visible freeze. Remaining
rejections include chain and endpoint validation. Displacement between
anchors is not necessarily a visible jump.

## Playback and landing audit

Five minutes of 2 Hz offline N90 Traffic and Fusion replay from 22:40,
using the 24-aircraft hash sample per date with the rest of the facility
still displayed. Count equal positions on consecutive half-second epochs
of the same generation above 60 kt and at least 1,000 ft reported altitude,
excluding coast/freeze/pseudo. This screens for possible artificial stops,
not confirmed physical motion. Raw fallback uses the TAIS location.
A resume requires motion in that same generation, so disappearance and
new generations do not manufacture jumps.

| Day | Track epochs | Hold seconds | Clamp seconds | Raw fallback seconds | Resumes | Median / P95 hold s | Median / P95 jump m |
|---|---:|---:|---:|---:|---:|---:|---:|
|11|87082|4747|3528.5|1197.5|89|4 / 10.5|946 / 2619|
|12|76278|2054|1336|718|92|4 / 8.5|696 / 2308|

Day 12 clamp seconds split into no successor 778, missing usable trace
520.5, validation 20 and duration 17.5. Day 11 gave 767.5, 2577, 80
and 104 respectively. Classifications reflect the first failing gate.
A duration failure does not prove that a longer bridge would validate.
The narrow trace sample inflates missing trace counts. Worker publication
timing can vary slightly. At 512 px radius, one pixel spans 72.34, 144.69
or 289.38 m at 20, 40 or 80 NM. A 696 m jump is 9.6, 4.8 or 2.4 px.

For N5379Q at LDJ, Dec 12, track 1244 had its final active MRT at
22:45:54.576, coast at 22:46:02.003, drop MRT 22:46:25.311 and drop
receipt 22:46:37.592. Flight plan deletion arrived at 22:51:38.547.
The index stops interpolation at a coast barrier. Until a new report
arrives the symbol can clamp to the last location without a coast label.
The raw fallback can also hold that location. A 30 s expiration is not
a fixed landing timer. Applying drop at MRT would advance disappearance
by 12.281 s relative to receipt. Removing at last active MRT would erase
the recorded coast. Keep receipt semantics. Likewise the MIA CSG2569
regression has 11.064 s between drop MRT and receipt. No new removals,
post-drop continuations or associations are enabled. Independent truth
for counting lifecycle or association errors is unavailable.

## Masked replay and coverage

Suppress usable reports for 40, 65, 95, 140, 230 or 460 s starting 30 s
into each ten-minute interval. Build new runs on the masked measurements
before requesting any path. Retain lifecycle barriers and screen out
track-number reuse across the entire window. The unmasked run set is
used for natural diagnostics only. A conservative offline eligibility
screen uses the full address inventory, so these results are retrospective.
Gaps must contain withheld observations. Measure against withheld TAIS,
which may share surveillance errors with ADS-B. Overlapping masks are
dependent. Count ICAOs rather than treating points as independent aircraft.
Do not score missing paths as chords.

Control calls the production factory and checks agreement with the 128-edge
path validator. Longer paths use the endpoint-corrected polyline with a
fixed maximum of 1,024 edges offline only. No CA horizon or covariance
change. Both enforce the existing 20 s spacing, speed, source, UTC day,
endpoint and break rules. Every accepted endpoint agreed within 10 µm.
No inferred cross-midnight bridge. Bands are upper-inclusive spans from
first MRT through successor receipt. Dec 12 after excluding Dec 11 sample
aircraft, using the full retrospective input, before lookahead truncation:

| Upper s | Cases | Pass 128 / 1024 | ICAOs accepted | Recovered MRT s | Points | MAE / RMSE m | P95 / P99 m | Velocity m/s | Heading ° | Roughness m/s² |
|---|---:|---:|---:|---:|---:|---|---|---:|---:|---:|
|60|25|25 / 25|10|1099|177|10.23 / 14.07|36.71 / 49.03|2.01|1.07|1.54|
|90|24|24 / 24|9|1662|304|8.72 / 10.60|20.00 / 28.47|2.35|1.13|2.70|
|120|24|24 / 24|9|2393|467|9.03 / 11.11|20.47 / 37.32|2.30|1.06|2.90|
|180|25|25 / 25|9|3599|704|9.32 / 11.14|19.26 / 28.24|2.32|1.08|2.70|
|300|23|22 / 22|9|5182|1087|11.45 / 13.22|24.01 / 30.66|2.51|1.23|2.71|
|600|21|19 / 20|9|9310|1983|12.16 / 14.30|26.92 / 34.35|2.45|1.17|2.60|

Velocity and heading are mean errors at reference points with available
velocity, using ±100 ms tangents. Roughness is RMS 1 s second difference.
These do not measure boundary derivative discontinuities. The 90 s P99
is 0.20 px at 40 NM. The larger capacity saved just one exploratory case
on each date. There is no case here for increasing production capacity.
The natural half-hour N90 windows yielded only 14 and 2 paired eligible
interruptions after strict screening, all within 60 s. No replication
support for promotion.

## Lookahead and costs

At the left receipt round TAIS requests out to whole 300 s parts.
For playback offset x within a window, forward windows including current
equal ceil((x + horizon)/300). At 180, 300 and 600 s this yields 1–2,
1–2 and 2–3 respectively. History is additional. Current ADS-B end is
floor(epoch/60000) × 60000 + 180000 ms. Simulate extending only when
the successor receipt reaches that end and the TAIS window is loaded.
The experiment uses already cached daily traces. Extra payload counts
observations beyond the aligned end including bracket margin. A longer
decode cannot create a missing trace.

Across 225 accepted synthetic bridges on both dates before cohort
deduplication, 180 s exposed 193 successors and 74 needed extension
(55,272 additional observation bytes summed over requests). Both 300 and
600 s exposed all 225 with 106 extensions (161,056 bytes). This equality
depends on mask alignment. All accepted natural bridges fit the minimum
aligned ADS-B horizon. The simulation assumes instantaneous delivery.

Measured cold local N90 Dec 12 22:30 prefixes on macOS arm64 Release,
one part per window. Payload is compressed file bytes. Metadata and
container overhead are excluded from the measurement array. Process RSS
includes the benchmark and raw windows. CPU includes the natural audit.

| Windows | Payload bytes | Load ms | Index ms | Measurement bytes | CPU s | Peak RSS MiB |
|---|---:|---:|---:|---:|---:|---:|
|1|667149|116|383|1131312|0.53|65.8|
|2|1356814|269|905|2306976|1.19|106.7|
|3|1947440|359|1344|3313296|1.72|141.0|

The playback harness exercised local TaisCache, Traffic, Fusion, offline
ADS-B service and workers across 600 epochs. Dec 11 / 12 cost 13.2 /
13.5 ms CPU per playback second with peak RSS 154.8 / 173.9 MiB,
94 / 98 disk hits, zero disk misses and zero network requests or bytes.
The sampled local indexes were 602 / 625 bytes. Missing entries in those
indexes are not disk misses. This is accelerated offline playback.
Live transport latency, retained RSS, cache evictions and whole GUI frame
cost were not measured. No rendering performance acceptance is claimed.

Across the ten-site control successes cold reconstruction mean/P95/P99
was 10.83/27.08/51.67 µs. Cached sampling was 57/96/151 ns over 128 probes
per path. At 256 tracks cursor microbenchmarks took 2.2 ns sequential,
5.2 ns at stride 8 and 19.8/20.2 ns for large forward/reverse jumps.
Synthetic TAIS-only Fusion updates include five history dots and no
rendering. Sequential median/P99 µs at 50, 100, 200, 256, 512 tracks
were 30/60, 71/158, 153/280, 323/6177 and 506/672 respectively.
The 256 outlier merits an isolated rerun. Accelerated, jumping and reverse
256-track P99s were 573, 620 and 543 µs. These synthetic tests exercise
the sampler, not a five-hundred-aircraft subscription.

## Reproduction

Build Release with tests enabled. Keep private recordings outside Git.
Use [the phase two preparation recipe](calibration.md) including the
outage sample for the ten Dec 11 sites, preserving the trace cache.
Use the same prepare command for N90 on both dates at 22:40 with only
the matching five-minute file in each W11/tais and W12/tais directory.
Under WORK retain original filenames in tais/v1/SITE/2026/12/DD/22 for
22:00 on Dec 11 and 22:30 through 22:55 on both days for N90.
Raw parts may expire. Without the same retained cache, counts will vary.

```bash
cmake --build build --target stars_continuity stars_fusion_tests
go build -o "$WORK/stats" ./net/tests/continuity
exe=$PWD/build/stars/stars_continuity
testbin=$PWD/build/stars/stars_fusion_tests
cd "$WORK"
"$exe"
STARS_CONTINUITY_LOAD=1 "$testbin" continuityLoads
for site in A80 A90 C90 CVG I90 MIA N90 NCT PCT SCT; do
  "$exe" . "$site" 2026-12-11T22:00:00Z 1 "$SITES/${site}11/traces" >"$site.out"
done
./stats ???.out
for d in 11 12; do
  for n in 1 2 3 6; do
    /usr/bin/time -l "$exe" . N90 "2026-12-${d}T22:30:00Z" "$n" "W$d/traces" >"$d-$n.log"
  done
  awk '$2!=0' "$d-6.log" >"syn$d"
  STARS_CONTINUITY_DIR="$WORK" STARS_CONTINUITY_TRACES="$WORK/W$d/traces" \
    STARS_FUSION_TEST_AT="2026-12-${d}T22:40:00Z" \
    /usr/bin/time -l "$testbin" continuityReplay -maxwarnings 100000
done
./stats -disjoint syn11 syn12
```

Use GNU time -v on Linux. Keep day samples separate. The Go summary
expects the natural and masked cohorts in separate files. The look rows
give mask, ICAO, horizon, successor visibility, extension and extra bytes.

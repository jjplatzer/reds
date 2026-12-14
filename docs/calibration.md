# Phase two · Offline trajectory calibration

## Frozen design

Before model fitting, fix the following five-minute receipt windows in UTC
(December 2026). Use the [phase one](multisite.md) hash sample of up to
24 aircraft per site before checking ADS-B availability. Deduplicate ICAOs
between partitions in order of assignment. Never move a failed sample
between sets. Include all synthetic blocks within the retained sample.

| Split | Day and time | Facilities |
|---|---|---|
| Fit | 9 20:20 | A90 C90 I90 MIA N90 NCT PCT SCT |
| Validate | 10 15:00 | A90 C90 N90 SCT |
| Test | 11 22:00 | A80 CVG MIA I90 NCT PCT N90 A90 SCT C90 |
| MIA replication | 8 19:00 | MIA |

A80 and CVG are unseen sites for the fit. Use −156 ms CA+V as reference.
Reserve D01 and S46 for external evaluation when an index is available
after Dec 14 14:36 UTC. The latest published index at design time is Dec 12.
No test-fitted parameters. Previous PRs already explored Dec 9.

The sets contain respectively 188, 87, 213 and 19 distinct sampled ICAOs
(verified zero overlap), with 10,224 / 5,557 / 11,295 / 1,004 clean direct or
rebroadcast rows. 6,309 fixed-supported training blocks and 2,286 validation
blocks. Each split has just one date. Weekday daytime traffic, short windows
and selection for reporting tracks limit generalization. The test trace
inventory also includes other sources. Across all its non-stale rows the
vertical-rate proxies give 3,225 climbs, 4,147 level, 3,682 descents and
409 unknowns. Category A1/A2/A3/A5/A7/B4 counts were 1,569/403/747/56/69/17,
with 8,602 unknown. Do not infer class from missing category. Model features
use only direct and rebroadcast rows. Class is a coarse A-series code,
with unhandled categories mapped to zero.

## Models

Use the [original local frame, exact constraints and correlated RTS model](smoothing.md).
All arms require the original unshifted validation. A time correction
translates **every** auxiliary time within the segment by one integer number
of milliseconds, then reruns the same bracket, source, speed, endpoint and
receipt checks. This preserves order and avoids within-segment time warping.
Adjacent pieces meet at the same measured position. Derivative continuity
is measured, not enforced. Training uses no hidden labels in inference.
The C++ feature function only receives endpoints, auxiliary slice and metadata.

### Equivalent temporal discrepancy

Use the centered displacement-on-velocity fit from phase one. Limit each
address to 12 matches per group. With centered velocity energy E, shrink the
coefficient toward its parent by taking E/(E+10⁶) of the difference.
Fall back entirely below 30 pairs or 900 m²/s² mean centered energy.
The prior is −156 ms. The global fit was −192.6 ms and its direct and ADS-R
children −188.8 and −260.2 ms. For partial pooling average global, facility,
source (any ADS-R), phase and speed (120 m/s split) fits, with the
NAC-present versus global difference scaled by normalized NAC deficits
inside this average. Missing site uses global. Unknown phase shares level.
Clamp to [−500,100] ms. These are exploratory marginal corrections.
Velocity-related spatial error and surveillance processing are confounded
with timing. Matches and adjacent blocks share sensor information.

### Dynamics and turn observations

For the stratified models choose CA jerk density 3 if endpoint velocity
change exceeds 20 kt, else 0.25. Multiply by 1 + 0.5 for nonlevel motion
+ 0.3 times category/7 + 0.5 times maximum spacing/20 s (normalized
spacing capped at two). CV uses ten times this numerical setting in its
own units. Inflate the position variance by 1 + rebroadcast indicator +
worst observed NACp deficit + (speed/200 m/s)², a timing uncertainty proxy.
Velocity variance uses 1 + rebroadcast + worst NACv deficit. Deficits use
(11−p)/11 and (5−v)/5, zero when absent. Retain the original dense-sampling
discount. The learned alternative uses four ridge regressions of point MAE
gain averaged per block. Choose the largest positive predicted gain among
stratified CA, q=4, q=0.125 and increased correlated bias variance
625 m² with correlation 0.8 (default 225 and 0.5). Otherwise keep fixed CA.
These are positive candidate covariance tables, not independently estimated
sensor variances. They are compared before any deployment.

For direct track rate ω in clockwise degrees/s use normal acceleration
π ω (vNorth,−vEast)/180. Require speed 30–350 m/s, |ω| ≤6 and magnitude ≤7
m/s². For right-positive bank φ, air-relative turn rate is g tan(φ)/TAS.
With locally steady wind this gives ground acceleration g tan(φ) along the
right normal of true heading. Require simultaneous TAS 60–700 kt, heading,
wind-from direction, wind speed 0–200 kt and |bank| ≤35°. Reject if the
TAS vector minus the wind-from vector misses ground velocity by ≥10 m/s.
Changing wind and tangential acceleration remain unmodeled. The two
experiments are separate. Do not combine these correlated channels.
Use only the original row at its shifted time. No forward fill. Inflate
velocity variance by 1.25 when adding the soft acceleration update with
variance 20 (m/s²)², before density inflation. This heuristic discounts
reuse but cannot identify the full error covariance. The 32-byte supplemental
value plus timestamp and map overhead lives in the scorer for one aircraft.
The Go preparer stores metadata for one bounded window. Production
Observation and decoder memory are unchanged.

### Convex fusion

For conditional vector errors eᵢ and simplex weights w, expected squared
error is wᵀGw with Gᵢⱼ = E[eᵢ·eⱼ | x]. This includes bias and cross terms.
For two models, the optimal share of model 1 is
clip((G₂₂−G₁₂)/(G₁₁+G₂₂−2G₁₂),0,1), arbitrary for identical errors.
For five candidates fit softmax linear scores. Differentiate the empirical
half squared norm of e = Σwᵢeᵢ with respect to score i as wᵢ e·(eᵢ−e).
For the MAE alternative divide by max(0.01, ‖e‖). Each training address
gets one vote divided over its blocks, then points. Run 80 batch steps
with 0.01 non-intercept ridge and component clipping. No independence
assumption between candidate paths. Compare with an intercept-only fit,
a depth-one MAE tree, a 50/50 CA/polyline blend and a spacing rule using
CA above 10 s maximum spacing and polyline otherwise.

Features are intercept, duration, density, largest edge, chord speed,
endpoint vector change (includes turns), source indicator, NAC deficits,
altitude, category, vertical phase and maximum interpolated endpoint
disagreement. Candidates are fixed CA, time-aligned velocity cubic,
corrected polyline, TAIS Hermite when available and stratified CA.
Segment-constant nonnegative weights summing to one preserve exact
endpoints, convex speed and latitude bounds, and applicable short-segment
progress and residual constraints throughout every interval. Mixtures with
a polyline can retain derivative jumps. Use fixed CA for unavailable
components, then phase-one assistance or extended polyline, then TAIS
or scoring-only chord. The classic arm uses 50% TAIS assistance or recovery.
No learned output admits a failed raw chain. A model requiring a shifted
chain must also pass its own revalidation. Common support requires all
primary fits, with Hermite only where available and separate masks for
supplementary observations. All-population comparisons include fallback.

## Results

All distances in metres against withheld TAIS, velocity V in m/s, roughness
R in m/s². J is mean magnitude of one-sided 10 ms endpoint derivative
mismatch to available TAIS velocities (m/s). Gain intervals resample paired
whole aircraft 1,000 times as in phase one. Overlapping blocks are kept
together. Intervals do not account for date effects or multiple comparisons.

Test common support, 4,646 blocks, 22,367 points, 187 aircraft

| Model | MAE | RMSE | Median | P95 | P99 | Along | Cross | V | R | J | 95% MAE gain |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| Fixed CA+V |8.718|12.92|6.58|21.92|42.03|6.25|4.60|2.32|1.30|1.35|ref|
| Global lag |8.914|13.02|6.70|22.59|41.20|6.49|4.56|2.34|1.30|1.37|−.34 to −.06|
| Source lag |8.856|12.96|6.66|22.37|41.28|6.42|4.56|2.33|1.30|1.36|−.27 to −.01|
| Pooled lag |8.833|12.93|6.66|22.27|41.22|6.40|4.56|2.34|1.30|1.36|−.25 to .02|
| CV |8.799|12.76|6.66|22.13|41.98|6.28|4.65|2.33|1.30|1.38|−.13 to −.03|
| Stratified CV |8.443|12.20|6.43|21.24|38.15|6.11|4.38|2.33|1.42|1.12|.12 to .44|
| Stratified CA |8.553|12.57|6.50|21.66|39.71|6.15|4.49|2.32|1.34|1.20|.07 to .26|
| Larger bias |9.148|14.49|6.68|23.37|47.58|6.38|5.02|2.31|1.30|1.27|−.65 to −.23|
| Ridge selector |8.492|12.55|6.44|21.35|40.12|6.07|4.51|2.30|1.33|1.33|.14 to .32|
| Spacing rule |9.026|12.90|6.84|22.19|39.28|6.65|4.54|2.78|2.75|2.51|−.58 to .03|
| Stump |8.288|11.06|6.50|20.41|37.05|6.03|4.29|2.56|2.49|1.83|.15 to .76|
| 50/50 |8.449|11.50|6.53|20.68|39.68|6.07|4.46|2.50|1.91|2.08|.03 to .55|
| Constant fit |8.247|11.27|6.39|20.36|38.39|5.96|4.32|2.49|1.89|1.95|.23 to .74|
| MAE fit |8.166|11.19|6.33|20.13|37.89|5.87|4.31|2.43|1.67|1.65|.35 to .78|
| Squared fit |8.055|10.77|6.30|19.70|36.47|5.81|4.23|2.48|1.95|1.76|.41 to .97|

Squared fit gained 0.193 m over the constant fit (0.114–0.273), a secondary
control added after the initial comparison without refitting on test.
At 60–120 s it improved 9.627 to 9.047 (gain 0.276–0.919) on 763 common
blocks. R worsened from 1.274 to 1.966. Selector MAE 9.445 (gain
0.059–0.322), R 1.293. At 5–10 s the squared-fit gain was inconclusive
(−0.084 to 0.222). At 10–20, 20–30 and 30–60 s gains were respectively
0.222, 0.795 and 0.881.

Of 5,800 eligible blocks, 940 failed the original chain and five further
blocks lacked fixed shifted support. Fixed support was 4,855/5,800 and
820/954 for long gaps. Across all blocks, MAE was 33.173 versus 32.615
(gain 0.343–0.810), long gaps 52.759 versus 52.278. All-block P99 was
751.92 for both due to the chord proxy. The pilot demonstrates no new
hard-gated coverage. The separate targeted audit ranked same-generation
intervals over 20 s by longest per address, up to 24 addresses per window.
806/964 passed the experimental polyline gate, including 10/10 at 60–120 s
(60.4–82.5 s). This selected set has no hidden reference, and the intervals
do not establish the cause of the omission. Drops and new tracks split
runs. Never interpret this as the accuracy or unconditional prevalence of
real recoveries.

| Site | Common blocks | Fixed | Squared | 95% gain |
|---|---:|---:|---:|---|
| A80 |589|9.32|7.97|.41 to 2.68|
| A90 |302|9.63|7.53|.04 to 5.70|
| C90 |338|7.55|7.25|−.05 to .82|
| CVG |430|9.64|8.47|.34 to 1.88|
| I90 |453|6.95|6.74|−.02 to .44|
| MIA |498|13.76|13.43|.08 to .65|
| N90 |502|7.50|7.03|.16 to .88|
| NCT |471|7.15|6.77|.15 to .66|
| PCT |451|8.71|7.78|.37 to 1.79|
| SCT |612|6.51|6.51|−.22 to .26|

Unseen A80/CVG pooled gain 1.276 (0.563–2.173). At MIA, fixed MAE for
endpoint velocity changes over 20 kt versus the rest was 19.35 / 8.80,
replicating at 23.88 / 11.02 on Dec 8. Larger maximum trace gaps (>8 s)
did not separate the high errors (13.28 / 14.97). All 230 Dec 11 MIA
registration matches were direct with an equivalent −214 ms lag. The
association with maneuver intensity merits further study. These overlapping,
small strata do not identify a cause. Replication MAE fell from 17.01 to
15.97 on 323 common blocks. The selector gain crossed zero there.

### Enhanced observations

| Support | Position only | + velocity | + rate | + bank |
|---|---:|---:|---:|---:|
| All |34.557|33.173|33.174|33.174|
| Common |10.371|8.718|8.720|8.719|
| Rate present |15.609|12.380|12.453|—|
| Bank usable |15.680|12.435|—|12.495|

Rate support was only 60 overlapping blocks on four test aircraft and
bank 49 on three. No reliable evidence for fitting or deploying either.
Rate and bank arms revert to velocity when their channel is absent.

## Confidence in fixed CA agreement

Use the fixed reference as the candidate, conditional on its gates.
Logistic targets are (i) fraction of hidden reports above threshold,
equivalent to a uniform point within the segment, and (ii) an indicator
that any hidden report exceeded it. Do not equate discrete maxima to a
continuous supremum. Fit the same features with address-balanced logistic
loss and adjust intercepts to match validation prevalence by bisection.
Compute point Brier as p² + y(1−2p) for fraction y, giving equal segment
weight. No inference-time access to the number or timing of withheld points.

| Threshold | Point predicted / actual | Brier | Maximum predicted / actual | Brier |
|---|---|---:|---|---:|
|10 m|.1740 / .2147|.14993|.4105 / .4418|.17287|
|25 m|.0137 / .0285|.02733|.0479 / .0760|.06293|
|50 m|.00107 / .00510|.00509|.00511 / .02039|.02007|
|100 m|.00003 / .00048|.00048|.00004 / .00165|.00165|

Reliability curve for the 10 m maximum, equal-width probability bins
(mean prediction → empirical frequency, blocks)

- .173 → .038 (546)
- .298 → .258 (2,233)
- .486 → .633 (1,249)
- .682 → .893 (513)
- .880 → .949 (314)

The scorer logs all occupied bins. For a conditional 90th percentile fit
pinball loss on log maximum error, then add the validation 90th percentile
of log residuals (rank ceil(.9(n+1))). Empirical coverage 4,148/4,855
(85.4%). Using the maximum residual per validation aircraft instead gives
a 1.879× wider bound and simultaneous coverage on 162/189 test aircraft.
On the MIA replication the respective counts were 209/347 blocks and
4/15 aircraft. Split-conformal guarantees would require exchangeable
clusters including comparable observation opportunities. Date, geography
and overlapping tracks make those assumptions questionable here.

| Max 25 m risk cutoff | Retain / 4855 | Exceedances | Retain / 820 long | Long exceedances |
|---|---:|---:|---:|---:|
|5%|3714|81|441|33|
|10%|4484|206|654|82|
|20%|4764|316|755|118|
|All|4855|369|820|157|

The 5% cutoff retains 53.8% of supported long gaps with 7.5% empirical
exceedance, versus 19.1% without selection. At MIA on Dec 8, 8/18 retained
long blocks still exceeded 25 m. This score measures agreement with a
correlated reference, never physical truth. Do not extend the recovery
limit based on these probabilities.

## Reproduction

Use a private working directory outside the checkout. Follow the
[phase-one download recipe](multisite.md) for the frozen table above,
using the existing authorized bucket, four small index assets and the free
[ADSB.lol archives](https://www.adsb.lol/) under
[ODbL](https://opendatacommons.org/licenses/odbl/1-0/). The sequence below
is the complete Bash driver. Only the download stage needs network access.
Use the same archive snapshot for a replay. Never publish raw files or logs.

```bash
set -euo pipefail
umask 077
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target stars_gaps stars_adsbfusion_tests
ctest --test-dir build -R stars_adsbfusion
go test -race ./net/tests/holdout
go vet ./net/tests/holdout
export SCORER=$PWD/build/net/stars_gaps
work=$(mktemp -d)
go build -o "$work/hold" ./net/tests/holdout
cd "$work"
for d in 09 10 11 08; do
  case $d in
    09) hm=2020; sites="A90 C90 I90 MIA N90 NCT PCT SCT" ;;
    10) hm=1500; sites="A90 C90 N90 SCT" ;;
    11) hm=2200; sites="A80 CVG MIA I90 NCT PCT N90 A90 SCT C90" ;;
    08) hm=1900; sites=MIA ;;
  esac
  day=2026-12-$d
  [[ -s $day.zst ]] || gh release download adsb-index-$day -R jjplatzer/reds -p index.json.zst -O "$day.zst"
  for f in $sites; do
    w=$f$d
    mkdir -p "$w/tais"
    prefix=tais/v1/$f/2026/12/$d/${hm:0:2}/$hm-
    keys=$(aws s3api list-objects-v2 --bucket "$TAIS_BUCKET" --prefix "$prefix" --query 'Contents[].Key' --output text)
    [[ -n $keys && $keys != None ]]
    for key in $keys; do
      [[ $key = *.jsonl.zst ]] || continue
      [[ -s $w/tais/${key##*/} ]] || aws s3 cp "s3://$TAIS_BUCKET/$key" "$w/tais/"
    done
    ./hold "$w" prepare "$f" "${day}T${hm:0:2}:${hm:2}:00Z"
  done
done
./hold freeze .
/usr/bin/time -l ./hold calibrate . >results.csv 2>diagnostics.log
./hold outages . >observed.txt
```

Use GNU time -v on Linux. Freeze writes private per-window audit and
block inputs and excludes earlier cohorts before fitting. Outages can
fetch additional byte ranges in the same cache, without adding cases to
the accuracy cohorts. Windows run serially. Raw data is processed one
window at a time, retaining residuals for one split for gradient passes
and exact quantiles. The scorer processes one aircraft at a time.
The output includes every arm and support, common groups by facility,
duration and MIA strata, and all eligible blocks with fallback. The
versus-constant group changes the paired reference to the intercept-only
blend. Diagnostics bin indices 0–3 denote point thresholds and 4–7 maxima.
Column after index is zero for pooled results or 1–5 for probability bins.

Two cached arm64 Release evaluations reproduced identical CSVs. The second
took 17.50 s elapsed, 18.06 CPU s including children and 166.3 MiB peak
process RSS on macOS (high-water mark, not summed RSS). The 28×13 doubles,
ten lags and stump occupy about 3 KiB plus container overhead, approximately
6.5 KB per text file. C++ decision and probability inference for 5,800 blocks
used 5.34 ms CPU in aggregate (~0.92 µs/block at clock resolution), excluding
feature extraction, fitting paths and sampling. No runtime model dependency.

## Recommendation

Keep the deployed algorithm and 60 s cap. For the next independent trial
retain −156 ms and use the small ridge covariance selector as the simplest
balanced candidate. Its gains are modest and not established separately
at the unseen sites or MIA replication. The squared blend is the strongest
position candidate, including on the two unseen sites, but sacrifices
velocity, smoothness and boundary agreement. Replicate on independent
days before choosing a tradeoff. Prioritize high-maneuver MIA cases, longer
real omissions and prospective D01/S46 windows. No evidence here requires
nonlinear filtering, an interacting model or a larger ML runtime.

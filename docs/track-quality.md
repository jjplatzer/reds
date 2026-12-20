# Single-return track quality experiment

Reconstructed positions at 1 and 2 Hz automatically filter single returns.
Original mode preserves the unfiltered replay. The internal switch remains
available for tests. The menu no longer exposes it and REDS ignores any
previously saved `trackQuality` value without deleting it.

## Primary-only indication

STARS 6191.409 rev. 30, pp. 2-63 and 2-70 (Figure 2-23), places
`RDR` in field 3 of a primary-only limited datablock. A bare left-click
adds ground speed in field 5 for five seconds (§6.13.2, Figure 6-9).
Field 1 stays empty when there is no reported beacon code.
The TAIS reports used here lack a definitive primary-only
flag. REDS infers it for an active, unassociated, non-pseudo return with
explicit ADS-B false, address `000000`, no beacon, reported altitude
exactly zero and a positive [terrain](terrain.md) cell mean in feet at
the reported position. This is a playback heuristic. Terrain alone
cannot establish the surveillance source.

The single-return filter still runs first. For surviving tracks, the
placeholder zero does not hide the row under the numeric altitude filter.
Coast and freeze indications retain precedence. Missing evidence, unknown
terrain and terrain at or below zero preserve normal formatting and filters.
No altitude, alert input, track lifetime or saved preference changes.

To check the rendered glyphs with the retained N90 archive, run from
the checkout with `ROOT` pointing to the directory containing `tais/v1`.

```sh
STARS_RESOURCES="$PWD/resources" STARS_TEST_RDR="$ROOT" \
  build/stars/stars_radar_tests primaryOnlyRecording
```

## Single-return filter

The operator manual (6191.409, rev. 30, pp. 2-57 and 6-200) describes tentative
targets and radar eligibility. The sampled TAIS track records do not expose
an equivalent quality category. A genuine primary return can be brief and
anonymous. Keep the unfiltered replay available for comparison.

## Decision

The fusion index checks the receipt-ordered reports before trajectory
deduplication. Every condition below is required.

* An explicit new active track has one detection, then one or more coasting
  reports and an explicit drop. Positions agree throughout. Even a repeated
  active report disqualifies the sequence.
* Every report has coordinates, address `000000`, explicitly false ADS-B,
  reported altitude zero, no beacon and no inline plan. Zero alone cannot
  distinguish a primary return from a sea-level target. Frozen and pseudo
  reports do not qualify.
* Measurement and receipt times are ordered. Each report arrives within
  30 seconds of measurement. Both lifetimes are positive and at most 30 seconds.
  Missing archive windows and unreadable tagged track deliveries break the
  sequence. A loaded archive cannot prove that the upstream feed lost nothing.
* A usable non-drop return with a nonzero address within 0.25 NM and two
  seconds of the detection vetoes suppression. This exploratory guard only
  preserves visibility. It never joins track numbers.

The worker uses two temporary pointers per existing track state and time
buckets for nearby checks. The published hash stores the number, first MRT
and receipt interval only for candidates. Display and slew use the same
predicate. A missing decision, withdrawn source, current plan, special coast,
low-altitude or conflict event, or ATPA ring or cone keeps the target visible.
The index can arrive after the initial paint, so a return can briefly appear.
The feature adds no network requests and leaves TAIS traffic, lists, alert
processing, ADS-B reconstruction and expiry unchanged.

## Reproduction

Build the optional audit with testing enabled. Supply a local recorder archive
root containing `tais/v1/FAC/YYYY/MM/DD/HH/` and two consecutive five-minute
parts for each invocation. Raw data is subject to retention and is excluded
from Git.

```sh
cmake --build build --target stars_quality
for facility in N90 PCT MIA SCT A80; do
  for start in 2026-12-17T15:00:00Z 2026-12-18T21:00:00Z; do
    build/stars/stars_quality "$ROOT" "$facility" "$start"
  done
done
```

Each summary reports initially unassociated active acquisitions, explicit
drops among those acquisitions, single active reports with coast and drop
and no inline plan, index candidates, possible number changes, the subset
with an earlier arrival plan, and nearby vetoes. Plan rows give the first
inline plan type and receipt delay in ms. Candidate rows give receipt lifetime
in ms. The audit fails on a candidate with positive identity evidence,
a beacon, ADS-B, freeze, plan, multiple active reports or no coast.

## Development sample

Two ten-minute intervals per facility, starting at the UTC times above.
Only explicit acquisitions within each interval enter the denominator.
Right-censored sequences remain visible.

| Facility | Acquired | Closed | Single with coast | Candidates | Possible number changes |
|---|---:|---:|---:|---:|---:|
| N90 | 448 | 166 | 8 | 6 | 15 |
| PCT | 795 | 381 | 53 | 44 | 5 |
| MIA | 319 | 106 | 3 | 1 | 19 |
| SCT | 378 | 193 | 12 | 7 | 11 |
| A80 | 745 | 381 | 78 | 73 | 5 |
| Total | 2,685 | 1,227 | 154 | 131 | 55 |

Of 205 acquisitions later carrying an inline plan, 141 had type P
(departure, median 6.09 s to first plan), 63 type A (arrival, 13.16 s)
and one type E. All remained eligible for display. Delaying every new
unassociated return would hide the initial motion of real departures.

In 55 cases a different track number appeared within 30 seconds after a
drop with the same nonzero address. Four preceding tracks had an observed
type A plan at that address. These are possible reacquisitions. The sample
cannot establish that a landing caused the number change.

The initial predicate flagged 134 sequences. The proximity guard retained
three (one each at N90, MIA and SCT). For the remaining 131, acquisition to
drop took 11.42–27.53 seconds, median 17.98 and P95 19.34. The sum of
2,362.94 track-seconds is an upper bound before viewport, alert, expiry
and asynchronous publication effects. No candidate had an observed inline
plan, beacon, nonzero address, positive ADS-B flag or frozen state.

The proximity rule was added after inspecting this sample. Its thresholds
need independent validation. Neither the TAIS flags nor a lack of nearby
identified reports proves a false return. There is no independent primary
radar truth or external ADS-B matching in this study. Review genuine
primary-only traffic before broadening the filter criteria.

## Possible surface traffic

The audit also emits `surface` rows for completed acquisitions with a valid
velocity at exactly zero reported altitude followed by a coast. REDS rounds
altitude to hundreds of feet, so displayed `000` alone is a broader criterion.
Missing altitude is distinct. The columns after the row tag are minimum
qualifying speed, active report count, inline plan flag, identity or freeze
flag, any nonzero altitude, incomplete evidence, peak active speed, peak
speed inferred from consecutive active positions, and receipt lifetime in ms.
Speeds are in knots. Predicted coast positions never count as detections.

Restricting to at least two active reports isolates the population outside
the single-return filter. The loose rule checks the minimum qualifying speed.
The strict screen requires both peak speeds within the limit, complete
evidence, zero altitude throughout and no plan, identity, beacon, ADS-B
support or freeze. The following counts are exploratory and overlap across
speed limits.

| Limit (kt) | Loose | Above limit elsewhere in track | Strict | Strict with 3+ active reports |
|---:|---:|---:|---:|---:|
| 30 | 138 | 134 | 0 | 0 |
| 60 | 175 | 151 | 13 | 4 |
| 90 | 212 | 125 | 42 | 20 |

To reproduce, redirect the ten audit runs above into one file and run

```sh
for limit in 30 60 90; do
  awk -v k="$limit" '
    $3 == "surface" && $4 <= k && $5 >= 2 {
      loose++
      fast += ($10 > k)
      if (!$6 && !$7 && !$8 && !$9 && $10 <= k && $11 <= k) {
        strict++
        longer += ($5 >= 3)
      }
    }
    END { print k, loose, fast, strict+0, longer+0 }
  ' audit.txt
done
```

At 60 kt, 134 of 175 had a qualifying zero speed. Even among the other
41, 26 exceeded 60 kt elsewhere. The strict screen retained six sequences
at PCT and seven at A80 for review. Nine had only two detections and one
of those had no displacement. None has a verified vehicle label.

Keep these diagnostics offline. For future review, prioritize repeated
motion along the same road or service route across different dates,
check independent imagery or known vehicle identities where available,
and explicitly sample helicopters, arrivals and departures as controls.
An initial classifier could rank cases by persistence, displacement,
speed agreement, recurring paths and coast fraction. Compare logistic
regression and shallow trees with the strict screen on held-out facilities,
dates and routes. Measure confirmed aircraft hidden per hour and precision
at each review budget. Preserve an unknown class and all lifecycle and
alert protections. Training on the screen's own decisions would provide
no independent evidence of vehicle identity.

See the [terrain compiler and coverage study](terrain.md) for offline elevation queries.

## Offline association and clustering study

Use the ten cached windows above, the local CONUS terrain installation,
the bundled NASR airport data and the LightGBM 4.5.0 CLI on PATH. Only this
developer study needs LightGBM. Run from the repository root in the order
shown to reproduce the seeded sampling. The reports and review page contain
private locations and identifiers. Keep them under the ignored build directory.

```sh
set -eu
umask 077
mkdir -p build/study
cmake --build build --target stars_quality
for facility in N90 PCT MIA SCT A80; do
  for start in 2026-12-17T15:00:00Z 2026-12-18T21:00:00Z; do
    build/stars/stars_quality "$ROOT" "$facility" "$start" --reports
  done
done > build/study/input.jsonl
go test -race ./cmd/tq
go run ./cmd/tq 2026-12-18 build/study < build/study/input.jsonl
```

Open `build/study/review.html` locally. Review cases in order, use keys 1–4
and the arrows, and export JSON before closing. Satellite links send the
selected coordinates to Google only when opened. **Google Earth ↓ KML**
downloads the visible tracks in separate folders with ground projections
and UTC detection times. Use Toggle context to export just the selected
track. KML excludes labels and notes. No hypotheses join radar tracks.

### Segment review

The parser skips stale reports and splits on acquisition, address change
and a receipt more than 30 s after the preceding measurement when MRT
advances. It has no playback recovery proof. This removed 19 of the original
166 review cases, including a reused number with a 207.596 s gap. Preserve
the old labels separately. To display previous annotations, supply a private
JSON array as the optional third argument after the output directory.
Each object needs id, label, optional note and points copied from the original
review data as ordered [latitude, longitude, MRT milliseconds] triples.
The id is facility/MRT/number. Only exact matches carry over. Prior labels
are excluded from model fitting, clustering and ranking.

Open segments.html for the 51 cases with candidate paths. The longest
proposals appear first. Several focal tracks can share a path (34 distinct
first choices). Select alternatives in the dropdown and mark adjacent
pairs Same, Different or Uncertain for a common physical source. Decisions
are shared by ordered generation pair. Choose a revised class separately
for the green segment. Export review saves reds-segment-review.json with
original judgments, optional revisions, viewed paths and pair decisions.
Selecting a path does not endorse any link.

The time-ordered graph considers only anonymous, nonconflicting segments
from the same site and sample, with distinct numbers and a positive gap
up to 120 seconds. It permits single detections with velocity. Reject
overlapping measurement lifetimes and reversed receipt or drop order.
Keep explicit drops visible. Edges propose a possible common physical
source across separate lifetimes and never extend display persistence.

Require displacement ≤ 250 m/s × gap + 150 m and mean bidirectional
projection error ≤ min(1500 m, 300 m + 20 m/s × gap). Rank paths using
a per-edge reward minus normalized projection error, gap duration,
acceleration and turn-rate penalties, with a logarithmic penalty for
whole-path constant-velocity RMS residual. Expand both ways from the
selected track with a beam of 12, at most eight segments and three
suggestions. These are exploratory search settings, not probabilities.
Terrain and nearest runway end are context for manual review only.
A four-number path at A80 fit 13 detections over 171 s with 34 m RMS
residual. A seven-number path at N90 fit 11 over 328 s with 141 m RMS.
Neither fit proves identity. The review cases helped motivate this search
and cannot serve as independent validation.

### Association

December 17 trains the model. December 18 excludes any address seen in
training, including decoys. Require consistent address and callsign, ADS-B
evidence and distinct active measurement times. Exclude conflicting identities.
Mask the middle of continuous tracks with no coast, choosing a random cut
and a 5–50 second target gap. Require a gap at most 60 seconds and original
intervals at most 15 seconds. Each side exposes two positions. Test other
aircraft within five seconds of the successor and a 5 NM mean projection
error gate. This is a conditional matching task with approximate successor
time known. Empty synthetic pools are omitted.

The motion rule accepts the lowest mean bidirectional projection error
up to 500 m. LightGBM uses 40 trees with up to seven leaves and a score
threshold of 0.95. Inputs are elapsed time, displacement, speeds, projection
errors and vector differences using measured and finite-difference velocities.
Neither identity nor coordinates enter the model. Ties abstain. Thresholds
are exploratory and the score is uncalibrated. Each cut is reused with
reported velocity, position differences alone and Gaussian noise added
to the earlier velocity (15 m/s per component). Training has 2,901 pairs
across 1,803 queries. Temporary models and matrices are removed after the run.

| Held-out condition | Motion correct | LightGBM correct | Motion false links without successor | LightGBM false links without successor |
|---|---:|---:|---:|---:|
| Clean | 781/856 | 828/856 | 0/350 | 0/350 |
| Velocity masked | 770/856 | 825/856 | 0/350 | 0/350 |
| Noisy | 675/856 | 827/856 | 0/349 | 0/349 |
| Clean, ≤90 kt | 48/53 | 51/53 | 0/32 | 0/32 |
| Clean, competing heading within 15° | 92/97 | 95/97 | 0/97 | 0/97 |
| Observed number changes | — | — | 0/8 | 2/8 |

Synthetic negative trials remove the matching candidate and require at
least one decoy. The last two clean subsets overlap the first row.
Heading agreement requires both speeds above 10 m/s and does not establish
a parallel approach. Neither method chose a wrong candidate with the true
successor present. Repeated variants and track generations are dependent.

For observed drops, require a new number acquired after drop receipt,
positive measurement gap up to 60 seconds, and two usable positions on
each side. Matching address and callsign are a proxy. Of 64 drops, 56
had no eligible candidate and eight had only other identities. No eligible
positive remained after the generation correction. Missing coverage, genuine termination and missed
association cannot be separated from absence alone. The transfer sample
is too small to justify automatic association, especially for slow traffic.

### Anonymous track review

Require explicit acquisition and drop, two distinct active detections,
zero address, explicitly false ADS-B, no beacon or plan and no frozen or
pseudo reports. Use the complete active sequence. HDBSCAN* uses standardized
features clipped at three standard deviations, Euclidean mutual reachability,
five samples including self, minimum cluster size eight and excess-of-mass
selection excluding the root. The implementation uses linear storage for the
spanning tree and scans pair distances offline. Limit each study to 5,000
anonymous cases. Input generations remain in memory for the study.

Features cover log duration and detection count, coast fraction, path speed,
reported speed disagreement, straightness, initial nonzero altitude relative
to terrain, nearest runway end distance, other-date anonymous starts within
500 m and the original pairwise motion feature (best projection within
60 s and 1 km, two detections on each side). Missing clearance and absent link
evidence use zero. Terrain was available for 144/147, but every initial
altitude was zero, so clearance contributed no variation. One case
had a nearby start on another date.

| Group | Count | Two detections | Median path speed, kt | Median duration, s | Motion candidates |
|---|---:|---:|---:|---:|---:|
| Ungrouped | 85 | 49 | 67 | 12.0 | 22 |
| 1 | 17 | 0 | 45 | 13.8 | 6 |
| 2 | 11 | 11 | 46 | 12.0 | 4 |
| 3 | 14 | 13 | 66 | 12.0 | 6 |
| 4 | 12 | 0 | 58 | 24.7 | 5 |
| 5 | 8 | 1 | 54 | 13.9 | 8 |

Motion candidates count cases with graph suggestions. The full viewer
interleaves groups including ungrouped examples, starting near each
feature centroid. Site-specific reporting patterns may dominate.
None of these groups establishes a vehicle or clutter class. Prioritize a wider natural number-change sample,
additional dates and reviewed slow-aircraft negatives before considering
a runtime model. Production visibility and lifecycle rules are unchanged.

## Aircraft and clutter classification

The classification, PU and encoder tables below describe commit
`896e810`. See [Feature audit](#feature-audit) for the current inputs
and reruns on the same groups. The commands still apply. For `classify`,
build `stars_quality` first and supply the terrain and airport resources
used by the review tool.

Run the offline comparison with the same ten review windows followed by
earlier unlabeled reports. Supply the original point-verified annotation
array and the separate segment review export. Keep these private. Each
ten-minute export must be contiguous in the input stream. The reader
rejects overlapping windows, processes one window at a time and retains
compact examples. No classifier, labels or report files ship with REDS.

```sh
go build -o build/study/tq ./cmd/tq
cat build/study/input.jsonl earlier.jsonl |
  build/study/tq classify prior.json reds-segment-review.json
```

Generate earlier.jsonl with the same stars_quality --reports invocation
as above. Use the following non-overlapping UTC starts in December 2026
(all combinations within each row).

| Facilities | Days | Start times |
|---|---|---|
| A80 PCT SCT MIA N90 | 13–16 | 0300 1300 1900 |
| A90 | 14 | 2105 |
| CVG | 15 | 1605 |
| C90 MIA | 11 | 2200 |
| C90 MIA | 12 | 1600 |
| N90 | 11–12 | 2230 2240 2250 |
| N90 C90 MIA | 13 | 2000 2010 2020 |

Reproduction requires retained local archives. The 81 earlier windows
yielded 4,931 anonymous fragments with at least two active positions,
including partial tracks. The counts were A80 1,884, A90 24, C90 396,
CVG 11, MIA 89, N90 815, PCT 1,531 and SCT 181.

Of 147 reviewed fragments, 52 were labeled Aircraft, 46 Clutter,
44 Uncertain and five Vehicle after revisions. Exclude the last two
classes. Take the earliest reviewed binary fragment per connected
component of Same decisions, including indirect links through unreviewed
segments. This leaves 36 aircraft and 46 clutter examples. Reject
conflicting judgments. Neither notes, manual associations, reviewer path
choices nor identifiers enter the feature vector.

1. Fragment features measure detection count, duration, coast fraction,
   speed, straightness, velocity disagreement, velocity change, constant
   velocity residual and distance. Missing velocity falls back to the
   corresponding observed displacement rate.
2. Path features add the automatic graph's first hypothesis, using extra
   segment count, duration ratio, path fit residual, speed difference and
   number of candidate edges. Unconfirmed paths remain hypotheses.
3. Context adds four label-free features from dates before both labeled
   samples. Use nearest starting position (capped at 10 km), starts within
   2 km, velocity disagreement percentile among similarly sized and paced
   fragments, and tenth-neighbor distance in fragment feature space.
   No pseudo-labels are assigned.

Fit logistic regression with training-fold normalization and L2 penalty
0.1, or LightGBM with 35 trees, four leaves, minimum leaf size five and
L2 penalty 2. Compare leave-one-date-out and leave-one-facility-out
separately. Exclude the held-out facility from the reference pool in the
latter. Only A80, PCT, N90 and SCT have binary review examples.
AUC weights within-fold aircraft/clutter pairs equally. Brier score and
misses at 0.5 pool held-out predictions. Smaller Brier scores are better.

| Inputs | Model | Date AUC | Brier | Aircraft missed / 36 | Site AUC | Brier | Aircraft missed / 36 |
|---|---|---:|---:|---:|---:|---:|---:|
| Fragment | Logistic | .630 | .247 | 19 | .691 | .218 | 16 |
| Fragment | LightGBM | .683 | .238 | 13 | .738 | .208 | 16 |
| + Path | Logistic | .921 | .132 | 11 | .931 | .112 | 7 |
| + Path | LightGBM | .740 | .213 | 14 | .934 | .124 | 7 |
| + Path and context | Logistic | .904 | .163 | 19 | .941 | .115 | 11 |
| + Path and context | LightGBM | .733 | .258 | 28 | .954 | .117 | 8 |

The two date folds include a reverse-time comparison. Training on
December 17 and testing on December 18 alone gave path logistic AUC .812
and Brier .145. Adding context gave .828 and .147. Both missed three of
eight aircraft at 0.5 and scored one aircraft and five clutter examples
below 0.1. These small samples cannot establish a safe suppression rule.

Reviewers saw graph suggestions. Of 24 binary groups with suggestions,
23 were labeled Aircraft. Among the other 58, only 13 were labeled
Aircraft. On this latter subset the same date-fold path logistic model
scored .809 AUC and missed eight of 13 aircraft. Selection and review
bias may explain much of the apparent path advantage. Agreement with
these labels cannot establish physical identity or vehicle accuracy.

The local macOS run over 1,565,192 reports took 16.6 s with 70.7 MiB
maximum RSS reported by time -l, excluding archive extraction. Keep
path logistic as a review-ranking baseline. Earlier unlabeled context
improved site ranking but did not consistently improve date transfer.
No threshold or learned decision is enabled in playback.

## Positive-unlabeled experiment

Use the classification inputs above in the same order. For the earlier
exports use A90, CVG, C90/MIA December 11 then December 12, N90 December
11 then December 12, and N90/C90/MIA December 13 before the four-day
sample (A80/PCT/SCT/MIA/N90, then ascending day and hour per site).
The first eligible fragment per address wins, so ordering matters.

```sh
cat build/study/input.jsonl earlier.jsonl |
  build/study/tq pu prior.json reds-segment-review.json
```

Training uses only dates before the first reviewed day. The 4,626
distinct addresses supply proxy positives. Require a consistent address
and callsign, no coast, and two to five contiguous detections with ADS-B,
velocity and the same address at intervals up to 15 seconds. A deterministic
hash of the generation ID chooses length and offset. The 4,931 anonymous
fragments remain unlabeled. For anonymous and test cases take the first
up to five detections. Use only count, duration, path speed, straightness,
velocity discrepancy, velocity change, constant-motion residual and distance.
Synthetic cuts lack the actual endpoint lifecycle and surrounding evidence.
The model sees no IDs, coordinates, coast flags, altitude or graph features.

For aircraft prevalence π in the unlabeled population and logistic losses
L+ and L−, minimize the empirical nonnegative risk

    π mean_P(L+) + max(0, mean_U(L−) − π mean_P(L−)) + 0.05 ||w||²

The intercept is unpenalized. Standardize on U, clip at four standard
deviations and average the last 200 of 400 subgradient steps of size 0.15.
The loss assumes the positives represent the aircraft hidden in U.
Addressed aircraft can have different surveillance quality and flight
profiles. Neither representativeness nor π is known. Scores should be
treated as rankings. The matching sensitivity check reweights P to the
joint frequencies in U of 2/3/4–5 points and <90/90–179/≥180 kt path speed.
This assumes a similar positive share across cells and drops the effective
positive sample size to 304 despite support in all populated cells.

All PU fits exclude the reviewed dates. The site comparison also excludes
the test facility from both populations. The 82 reviewed groups supply
evaluation labels only for PU. Misses and false aircraft calls use a 0.5
score cutoff on the site folds.

| Positive weights | π | Pooled AUC | Site AUC | Site Brier | Aircraft missed / 36 | Clutter called aircraft / 46 |
|---|---:|---:|---:|---:|---:|---:|
| Uniform | .1 | .636 | .639 | .366 | 35 | 2 |
| Uniform | .3 | .629 | .635 | .242 | 16 | 17 |
| Uniform | .5 | .629 | .635 | .324 | 1 | 41 |
| Matched | .1 | .568 | .540 | .361 | 35 | 1 |
| Matched | .3 | .563 | .528 | .295 | 21 | 14 |
| Matched | .5 | .554 | .520 | .351 | 2 | 40 |

A separate supervised comparison fits logistic regression on reviewed
groups outside each held-out facility. Short motion alone gave .693
site AUC. Full trajectory inputs gave .931 and missed seven aircraft.
Appending the frozen π = .3 PU score gave .934 with uniform weights or
.929 with matched weights. Both variants missed eight aircraft, with
two clutter cases called aircraft and Brier .112, the same false-aircraft
count and rounded Brier as the trajectory baseline. This exploratory
comparison reuses the same review set and inherits the graph-review
bias described above. Keep PU offline. The observed change does not
justify a new ranking or suppression policy.

## Self-supervised temporal encoder

Run from the repository root with the PU study's inputs and ordering.
Only this optional experiment needs Python and PyTorch. The local run
used Python 3.11, PyTorch 2.12.0, two CPU threads and deterministic
algorithms. Go retains responsibility for sampling, grouping, evaluation
and the downstream classifiers. No checkpoints or embeddings are saved.

```sh
python3 -B cmd/tq/test_tcn.py
go test -race ./cmd/tq
go build -o build/study/tq ./cmd/tq
cat build/study/input.jsonl earlier.jsonl |
  build/study/tq tcn prior.json reds-segment-review.json
```

Pretrain on the 4,931 earlier anonymous fragments only. Refit without
the test facility for each site fold. The date folds share a frozen
encoder because both dates follow pretraining. The 82 reviewed groups
supply downstream labels only. The encoder sees at most the first 16
active detections of each fragment. Inputs are finite-difference and
reported east/north velocities (asinh of m/s divided by 30), log elapsed
time, availability and a mask flag. Absolute position, identifiers,
human annotations and graph links stay out of pretraining.

A 16-channel temporal convolutional network uses three residual blocks
with kernel width three and dilations 1, 2 and 4. Mask padding after
each block. Average eight projected channels over valid observations
and append them to the trajectory features. The encoder and temporary
reconstruction head have 2,652 parameters together. Train eight epochs
with AdamW, learning rate .003 and batches of 256.

- Mask one randomly chosen observation's velocity channels. Use smooth
  L1 loss only for available components at that observation.
- For joint training, add a symmetric contrastive loss between two
  views with independent Gaussian noise (standard deviation .04 in
  transformed units). Use normalized embeddings, temperature .2 and
  weight .1 on the mean of both directions.
- Compare untrained and jointly trained encoders at seeds 17, 29 and
  43. Masking alone uses seed 17 as an exploratory control. Report
  means of the printed per-seed metrics, without selecting a best run.

Of the pretraining fragments, 2,335 had only two detections and 906 had
three. The model often has just one measured displacement to work with.
Two distinct fragments from the same physical source may also appear
as negatives within a contrastive batch. These limitations and the small,
graph-informed review sample constrain interpretation.

| Classifier | Added features | Date AUC | Date Brier | Site AUC | Site Brier | Site misses / 36 | Site false aircraft / 46 |
|---|---|---:|---:|---:|---:|---:|---:|
| Logistic | None | .921 | .132 | .931 | .112 | 7 | 2 |
| Logistic | Random | .833 | .156 | .942 | .125 | 7.3 | 5.3 |
| Logistic | Masked | .813 | .167 | .934 | .129 | 8 | 7 |
| Logistic | Joint | .804 | .176 | .940 | .128 | 7.7 | 6 |
| LightGBM | None | .740 | .213 | .934 | .124 | 7 | 5 |
| LightGBM | Random | .789 | .195 | .941 | .124 | 7.3 | 3.3 |
| LightGBM | Masked | .756 | .203 | .941 | .123 | 8 | 5 |
| LightGBM | Joint | .692 | .228 | .929 | .131 | 8.7 | 5 |

On the forward December 17 to 18 split alone, joint training changed
logistic AUC from .812 to .797 and LightGBM from .793 to .825. Both
still missed three of eight aircraft. Random features reached .832
with LightGBM on that split. The joint encoder did not consistently
outperform its random control or improve the trajectory baseline.
Retain the simpler trajectory features for review. No embedding or
decision threshold is enabled in the application.

## Feature audit

Repeat the three commands above with the same folds, inputs and seeds.
All 147 reviewed and 4,931 earlier anonymous fragments had complete
reported velocity vectors and an explicit initial altitude of zero.
The sample cannot establish a benefit from handling missing velocities,
terrain clearance or climb rates. Graph suggestions, terrain and maps
were visible during review. Even with manual links restricted to grouping
and no label-derived predictors, these results may reflect review selection.

- Fragment includes fractions of complete velocity vectors and complete
  adjacent pairs. Compare displacement velocity with the mean of available
  endpoint reports. Velocity change requires both reports. Set two-point
  fit errors to zero exactly to avoid splits on roundoff.
- Path adds a presence flag. Without a path, duration ratio, residual
  and speed difference are undefined. Impute missing features for both
  classifiers using observed training-fold means, or zero for an entirely
  missing training column. Keep zero counts as actual counts.
- Shape adds speed standard deviation, peak vector acceleration,
  mean and peak absolute turn rates, turn availability and reversals,
  interval variance, fraction of intervals over 15 s and peak linear
  residual. Compare velocities at interval midpoints. Speeds below
  1 m/s break heading continuity. Ignore turns up to 1° for reversals.
- Domain adds initial altitude, terrain, clearance in feet, endpoint
  climb rate in ft/min, missing and zero indicators, nearest runway
  end distance and absolute cosine of chord versus runway axis. Exclude
  zero altitudes from clearance and rate calculations.
- Context adds historical counts within 200 and 500 m alongside 2 km.
  Standardize fragment dimensions on each training fold before measuring
  tenth-neighbor distance. Exclude missing velocity errors from percentiles.

Each addition below starts from path. Combined uses all three additions.
Misses count aircraft below the 0.5 threshold out of 36.

| Inputs | Model | Date AUC | Brier | Misses | Site AUC | Brier | Misses |
|---|---|---:|---:|---:|---:|---:|---:|
| Fragment | Logistic | .630 | .247 | 19 | .691 | .218 | 16 |
| Path | Logistic | .790 | .179 | 16 | .947 | .114 | 7 |
| Shape | Logistic | .709 | .212 | 18 | .936 | .125 | 7 |
| Domain | Logistic | .810 | .177 | 17 | .962 | .109 | 7 |
| Context | Logistic | .800 | .204 | 21 | .960 | .112 | 10 |
| Combined | Logistic | .787 | .194 | 16 | .964 | .118 | 10 |
| Fragment | LightGBM | .643 | .248 | 17 | .724 | .220 | 17 |
| Path | LightGBM | .773 | .201 | 17 | .919 | .124 | 7 |
| Shape | LightGBM | .747 | .213 | 16 | .918 | .125 | 7 |
| Domain | LightGBM | .855 | .183 | 23 | .936 | .129 | 8 |
| Context | LightGBM | .833 | .232 | 26 | .946 | .118 | 8 |
| Combined | LightGBM | .852 | .229 | 27 | .935 | .112 | 8 |

The forward December 17 to 18 split favored combined logistic over
path (.922 vs .820 AUC, two vs three misses among eight aircraft).
Both called one of 16 clutter groups aircraft. Across both date folds,
combined improved misses among aircraft without paths from 7/13 to
4/13 but missed three more linked aircraft. The corrected path model
itself dropped from .921 to .790 date AUC despite improving site AUC
from .931 to .947. Treat this as a sensitivity check on the same small
development sample. Higher ranking scores alone cannot justify hiding
tracks.

Adding PU scores at prior .3 to the logistic path model yielded site
AUC .944 without matching and .946 with matching, compared with .947
for the supervised path alone.

The revised TCN uses reported and derived speed, signed tangential
acceleration, signed turn rate, and reported minus derived speed and
heading errors. Each has an availability flag. Keep elapsed time and
the mask token. Pool the mean and maximum of two projected channels
over valid steps only, giving four features. This changes inputs,
pooling and width together. The same seed controls as above assess
their joint effect.

| Encoder | Classifier | Date AUC | Brier | Site AUC | Brier |
|---|---|---:|---:|---:|---:|
| Random | Logistic | .737 | .195 | .951 | .113 |
| Masked | Logistic | .762 | .182 | .952 | .115 |
| Joint | Logistic | .778 | .183 | .942 | .116 |
| Random | LightGBM | .653 | .241 | .926 | .123 |
| Masked | LightGBM | .602 | .255 | .922 | .138 |
| Joint | LightGBM | .677 | .243 | .922 | .131 |

Joint training fell short of the random encoder on site AUC and the
plain path baseline on date AUC for both classifiers. Keep the path
model as a review baseline and test geographic features next on
independently reviewed dates, especially unlinked aircraft. No runtime
classifier or suppression policy follows from these results.

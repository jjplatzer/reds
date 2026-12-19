# Single-return track quality experiment

In the REDS menu, select reconstructed positions at 1 or 2 Hz and enable
**Filter Single Returns (1 or 2 Hz)**. The setting is off by default, saved per
profile and ignored in Original mode. It is a historical playback option,
outside STARS PREF and site adaptation.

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
radar truth or external ADS-B matching in this study. Keep filtering opt-in
and review genuine primary-only traffic before considering broader use.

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
go test -race ./cmd/trackstudy
go run ./cmd/trackstudy 2026-12-18 build/study < build/study/input.jsonl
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

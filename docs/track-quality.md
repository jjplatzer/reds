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

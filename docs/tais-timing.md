# Does the STARS clock change playback?

PR #258 preserves source timing for diagnostics. Production still applies
deliveries in recorder order and uses MRT for measurement geometry. This
experiment changes the availability clock only on private replay copies.

## Where the clocks diverge

In 60 cached ten-minute windows (A80, MIA, N90, PCT and SCT, December
13–16, 2026, 03:00, 13:00 and 19:00 UTC), subtract the archive envelope's
`jmsTimestamp` (sender epoch milliseconds) from `receivedAt` per delivery.
All 25,570 deliveries sampled at 19:00 differed by over 5 s. Daily means
pooled over sites ranged from 9.64 to 9.94 s. None of the 66,477 at
03:00 or 13:00 exceeded 5 s (window means 0.13–0.36 s). The discrepancy
is already present in the archive. These samples cannot distinguish
buffering, publication policy, transport, recorder delay or clock skew,
or establish when the regime changes.

In contrast, across 928,519 XML records, SAFA receipt minus STARS time
had median 26 ms and P95 48 ms. Both sync flags were set and all raw
times exceeded the valid range for hundredths of a second since midnight.
The test uses milliseconds for these captures. Do not infer the unit
for arbitrary early-day captures from this sample.

## Paired replay

We chose one window per site on each of Dec 14 (03 UTC), 15 (13 UTC)
and 16 (19 UTC). Compare identical TAIS inputs at 2 Hz without ADS-B
assistance. Each arm uses Traffic and Fusion, including receipt-based
eligibility and lifetime checks. The recorded arm uses original receipt.
SAFA and STARS move each intact delivery to the latest corresponding
record time or MRT, whichever is later. Require synchronized SAFA, and
for STARS also synchronized STARS within 1 s of SAFA across UTC midnight.
Missing, future or over-30-second-old source times keep the delivery at
receipt. Preserve delivery order with a nondecreasing watermark, seeded
at the start of the loaded archive to retain the first generation.

Warm up from the first five-minute part. Score seconds [30,90) in the
second, leaving 180 s lookahead plus 30 s for advanced deliveries.
Use the [continuity study](playback-continuity.md) moving-track screen,
potential holds and completed resumes. The clock diagnostics separately
cover records received in the first 240 s of the second part.

| UTC sample | Clock | Median advance ms | Eligible aircraft s | Potential hold s | Resumes | Median / P95 jump m |
|---|---|---:|---:|---:|---:|---:|
| 03 + 13 | Recorded | 0 | 41,359.5 | 760 | 6 | 863 / 1,909 |
| 03 + 13 | SAFA | 334 | 41,363.5 | 742 | 5 | 863 / 1,909 |
| 03 + 13 | STARS | 359 | 41,364 | 739.5 | 5 | 863 / 1,869 |
| 19 | Recorded | 0 | 66,242 | 10,908 | 99 | 509 / 1,786 |
| 19 | SAFA | 10,060 | 69,445.5 | 8,623.5 | 222 | 1,871 / 5,271 |
| 19 | STARS | 10,088 | 69,448.5 | 8,621 | 222 | 1,871 / 5,271 |

The STARS paired hold-rate reduction was 0.050 percentage points
(95% interval 0.035–0.067, 763 shared aircraft-day clusters) in the
first group and 2.875 (2.231–3.437, 1,194 clusters) at 19 UTC. The
1,000-draw bootstrap conditions on shared identities and these dates.
Traffic, dates and sampled hours vary together. Early jump counts are
too small for reliable tail estimates.

At 19 UTC the 682 new-track records, 5,244 pending-plan updates and
640 drops advanced by medians of 10.074, 10.103 and 10.072 s respectively.
Median drop availability minus drop MRT fell from 15.326 to 5.176 s.
These are record timings. Pending updates can repeat. Comparing actual
Traffic state across all visible tracks at matching half-second ticks,
pending differed on 688 and owner on 461 of 69,436 shared track-generation
ticks. At 03 + 13 the counts were 66 and 45 of 96,525. The recorded
control reproduced itself exactly.

Only 69,436 of 159,897 recorded track ticks at 19 UTC matched on both
track number and first MRT. A changed generation can affect every later
tick. This is **not** a count of premature removals. In particular,
`startsGeneration` compares receipt with the preceding MRT. With 10 s
delay, a 25 s gap can trigger the 30 s reset. Advancing receipt can
keep the same generation through that gap, making a long hold and
resumption visible to the metric. Median completed hold duration at
19 UTC rose from 4 to 21.5 s. Changing membership also limits direct
comparison of jumps.

**Keep recorder-time playback.** The two upstream clocks gave nearly
identical results and both made the observed jump tail worse in the
delayed sample. Neither establishes improved motion or correct lifecycle
timing. The next useful control would keep recorded generation boundaries
fixed while testing earlier observation availability with complete ADS-B
coverage. This replay has no independent motion or handoff truth.

## Reproduction

From the repository root with a configured build and a local archive
root containing `tais/v1`, run in Bash. No downloads or recorder changes.

```bash
set -euo pipefail
export STARS_CONTINUITY_DIR="$PWD/build/study/classify" STARS_CLOCK_PAIR=1
unset STARS_CONTINUITY_TRACES
cmake --build build --target stars_fusion_tests
go build -o build/clock-reduce ./net/tests/playback
for spec in 14-03 15-13 16-19; do
  day=${spec%-*}
  hour=${spec#*-}
  export STARS_FUSION_TEST_AT="2026-12-${day}T${hour}:05:00Z"
  for site in A80 MIA N90 PCT SCT; do
    export STARS_SITE=$site
    dir=build/clocks/$site$day
    mkdir -p "$dir"
    for policy in recorded safa stars; do
      STARS_POLICY=$policy build/stars/stars_fusion_tests continuityReplay -maxwarnings 100000 |
        build/clock-reduce | gzip -1 >"$dir/$policy.summary.gz"
    done
  done
done
export STARS_COMPARE="recorded safa stars"
build/clock-reduce build/clocks/???1[45]
build/clock-reduce build/clocks/???16
```

The first two counts are eligible and held half-second ticks. Each
distribution reports count followed by mean, median, P95 and P99.

# Does the STARS clock change playback?

Production applies deliveries in recorder order and uses MRT for measurement
geometry. In ADS-B-assisted reconstruction, the last point of a continuous
run can now start a validated recovery at its STARS time. The recorded
track must already exist and match that run and address. The first point
of a run always waits for receipt. The original 60 s successor receipt
limit and ordinary segment checks still apply.

The index stores a bounded motion lead per observation and a readiness time
per run. A delivery waits for its newest measurement and all preceding
deliveries in source order. The preceding archive window's watermark is
reapplied when cached rows are reused. Unknown or unsynchronized clocks,
ambiguous time units, source times over 30 s old or in the future, and
disagreement with SAFA over 1 s fall back to recorder time.

Early recovery changes the displayed motion only. Traffic receives recovery
evidence only after it has the actual anchor. Track generation, receipt
timestamps, handoffs, ownership and expiration remain on the recorded
timeline. Original mode and TAIS-only reconstruction are unchanged.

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

## Split clock with ADS-B

Does earlier access to motion data help if receipt time still controls
the displayed population? Repeat the four arms below on the same UTC
intervals as above, this time with ADS-B enabled. Each replay uses an
isolated offline fixture. Let outstanding decode jobs settle before
scoring each half-second tick. The production 256-interest cap, identity
checks and 60 s recovery limit still apply. The test measures settled
positions rather than real-time download latency or GPU rendering.

- **Recorded** uses receipt time throughout.
- **STARS** advances complete deliveries as in the first experiment.
- **Split** builds the runs once from recorded deliveries. A second
  Fusion instance can use a newer motion anchor on its private copy of
  the same run at the validated STARS time. Never advance the first
  observation of a run, cross a barrier or change an interruption's
  successor receipt. Only the recorded instance supplies recovery
  decisions to Traffic. The trial never feeds a projected position,
  timestamp or velocity back into the report, flight plan or archive.
- **Production** activates the existing recovery path directly when the
  run's last anchor becomes available for motion. No substituted track
  reports, duplicate runs or second Fusion instance ship in the app.

The test compares visible track numbers, first MRT, pending handoff and
owner against a simultaneous recorded replay at every scored tick.
Split and production fail on any lifecycle mismatch. Count potential stationary seconds and
completed resumes using the original screen. Also count every move
over 205 m in 500 ms (410 m/s) on the same eligible track, including
jumps without a preceding hold. This is a diagnostic threshold only.

| UTC window | Clock | Eligible s | Hold s | Resumes | P95 resume m | Steps >205 m |
|---|---|---:|---:|---:|---:|---:|
| N90 Dec 15 13 | Recorded | 5,693 | 159 | 0 | — | 0 |
| N90 Dec 15 13 | STARS | 5,692 | 154.5 | 0 | — | 0 |
| N90 Dec 15 13 | Split | 5,693 | 159 | 0 | — | 0 |
| N90 Dec 15 13 | Production | 5,693 | 159 | 0 | — | 0 |
| N90 Dec 16 19 | Recorded | 7,389.5 | 364.5 | 14 | 2,401 | 14 |
| N90 Dec 16 19 | STARS | 7,505 | 252 | 4 | 2,592 | 6 |
| N90 Dec 16 19 | Split | 7,389.5 | 304 | 5 | 913 | 5 |
| N90 Dec 16 19 | Production | 7,389.5 | 304 | 5 | 913 | 5 |
| MIA Dec 16 19 | Recorded | 15,653.5 | 2,074 | 87 | 2,023 | 90 |
| MIA Dec 16 19 | STARS | 15,974.5 | 1,261.5 | 27 | 1,728 | 19 |
| MIA Dec 16 19 | Split | 15,653.5 | 1,681 | 52 | 1,786 | 45 |
| MIA Dec 16 19 | Production | 15,653.5 | 1,680 | 51 | 1,786 | 45 |

N90 had 61 of 130 eligible addresses indexed on Dec 15 and 182 of 182
on Dec 16. MIA had 391 of 395 on Dec 16. Every indexed trace downloaded
successfully after retry. The index covers UTC days, so a file alone
does not guarantee a usable position at a particular epoch. ADS-B from
[ADSB.lol contributors](https://www.adsb.lol/) under ODbL.

At N90, a median source advance of 343 ms on Dec 15 produced 1,152
earlier candidate anchors and zero visible position changes. On Dec 16
the median advance was 10.06 s. Among 17,400 matched visible track ticks
only 167 positions changed. Of these, 128 switched from a clamp or held
position to ADS-B recovery and 39 changed the position carried forward
after recovery. Ordinary interpolation already reads future points in
the same run. Earlier access to the last anchor lets Fusion test recovery
sooner. Recorded playback waits until the delivered MRT equals that
anchor. The split held fraction fell by 0.802 percentage points
(bootstrap median, 95% interval 0.329–1.436, 141 aircraft-day clusters).
A repeat produced identical state and position rows.

MIA replicated the effect with a median 10.109 s advance and a 2.471
percentage point reduction (1.769–3.235, 307 clusters). Of 869 changed
positions, 845 switched into recovery or smoothing and 24 were held
positions. Peak eligible demand reached 297 addresses against 256
subscriptions. Full-day trace availability cannot eliminate that limit.

Across the three samples, all 66,624 visible half-second track ticks
matched on the lifecycle checks under split and production. Moving the entire clock at
MIA changed pending state on 110 ticks and owner on 70, even among the
16,333 ticks with matching generations. Lower holds under that policy
come with a different displayed population.

Production and split chose the same reconstruction method on every row.
Coordinates at 1e-7 degree precision differed only on 39 held ticks at N90
and 24 at MIA (maximum separation 22.9 and 39.4 m, rounded up). The app
maintains its existing last-displayed position through receipt latency.
Split samples its separate motion engine only after Traffic settles for
the tick. One MIA resume counted in split did not occur in production.

**Scope of the evidence.** Both delayed samples
share one minute on one date. The intervals condition on that traffic.
A smaller count of stationary ticks or large steps cannot establish
physical accuracy. The positions depend on the same ADS-B evidence
used to recover them. No independent motion truth, alert rendering or
interactive latency was evaluated. The second Fusion instance and
copied anchors are offline instrumentation only.

### Reproduce the assisted comparison

Use the same build and TAIS root as above. Put the matching REDS ADSB.lol
daily indexes at `build/split/YYYY-MM-DD.zst`. Use a fresh directory per
facility-day. The population tool only requests indexed ranges for the
addresses in the two local parts. Retry a failed download before scoring.
No private reports or trace payloads belong in Git.

```bash
set -euo pipefail
go build -o build/hold ./net/tests/holdout
go build -o build/clock-reduce ./net/tests/playback
export STARS_CONTINUITY_DIR="$PWD/build/study/classify" STARS_CLOCK_PAIR=1
export STARS_COMPARE="recorded stars split production"
for spec in N90-15-13 N90-16-19 MIA-16-19; do
  IFS=- read -r site day hour <<< "$spec"
  export STARS_SITE=$site STARS_FUSION_TEST_AT="2026-12-${day}T${hour}:05:00Z"
  dir="$PWD/build/split/$site$day"
  mkdir -p "$dir/tais"
  for part in "$STARS_CONTINUITY_DIR/tais/v1/$site/2026/12/$day/$hour/"*.jsonl.zst; do
    ln -sf "$part" "$dir/tais/"
  done
  build/hold "$dir" population "$site" "$STARS_FUSION_TEST_AT"
  export STARS_CONTINUITY_TRACES="$dir/traces"
  for policy in $STARS_COMPARE; do
    STARS_POLICY=$policy build/stars/stars_fusion_tests continuityReplay -maxwarnings 100000 |
      build/clock-reduce | gzip -1 >"$dir/$policy.summary.gz"
  done
  build/clock-reduce "$dir"
done
```

For split, the clock series describes candidate source times. Only
`advanced` counts actual anchor advances across fusion candidates,
including hidden ones. `positionDiff` compares displayed coordinates on
shared visible generations. Timing counters include both replay engines.

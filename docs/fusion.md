# Historical position reconstruction

In the radar pane, open the burger menu and select **Historical Positions: Original**,
**Reconstructed Positions: 1 Hz**, or **Reconstructed Positions: 2 Hz**. Each pane
starts in Original. Changing this selection preserves playback time and controller
state. It is a playback display setting, independent of facility adaptation and
operational PREF sets.

Original shows the last delivered TAIS position and the original trail. Enhanced
modes estimate position at the selected UTC playback time using past and future
recorded positions. Altitude, flight plan, ownership, beacon, and alerts still
change when their reports arrive. A moving symbol can therefore have metadata
from an earlier observation. There is no fixed latency correction.

## Sampling

For interval Δ of 500 or 1,000 ms the display epoch is
`floor(playbackMs / Δ) × Δ`. History dot *i* samples that same trajectory at
fixed 4.5-second intervals anchored to the track’s first report, starting one completed interval behind the latest interval boundary. Each dot retains its sampled
position through a temporary interpolation gap. New samples replace the oldest
dots at the configured count. The pane uses its existing playback
timer. Pausing fixes the epoch; completion of a background load can resolve it
once. Seeking discards the previous display job and samples the destination
directly.

Let *T* be seconds between MRT observations and *u* the elapsed fraction of
that interval. In local east/north metres the cubic is

    (2u³ − 3u² + 1)p₀ + (u³ − 2u² + u)Tv₀
       + (−2u³ + 3u²)p₁ + (u³ − u²)Tv₁.

Velocities are multiplied by 1852/3600 to convert knots to m/s. One latitude
degree is 60 nautical miles; longitude uses the shortest signed delta and the
cosine of mean endpoint latitude. Exact anchors retain their recorded coordinates.

The following limits are engineering choices for historical visualization.

- Reject invalid coordinates, degenerate projection, nonpositive intervals,
  gaps over 20 seconds, and chord speeds over 800 knots.
- Use linear interpolation if either velocity is missing, nonfinite, or above
  800 knots. Use linear for displacements under one metre.
- For a chord vector *d*, both Bézier residual control vectors
  `(Tv₀ − d)/3` and `(d − Tv₁)/3` must fit inside
  `max(50 m, |d|/2)`. The convex-hull property bounds the entire interval.
  The inner controls must be ordered along the chord and stay within geographic
  latitude limits. A failed cubic check selects linear for the whole segment.
- Outside a valid bracket, the symbol falls back to its current TAIS report.
  Missing trail samples end the trail. Neither path extrapolates.

## Archive and lifecycle

The archive cache supplies immutable snapshots of its existing receipt windows.
One cancellable Qt worker per pane parses changed windows in receipt order,
retaining kinematics and lifecycle flags. Unchanged snapshots reuse their
parsed measurements. Future flight plans and altitudes never enter the display
index. Window publication and display changes occur on the pane thread.

An active track binds to a continuous run through the MRT, coordinates, address
and receipt time of its authoritative report within the track's generation.
Only tracks present in authoritative Traffic are considered. New acquisitions,
drops, address changes, stale positions, frozen/coast reports, unavailable windows
and unsafe brackets break continuity. A redelivery of the same radar time,
position, address, and velocity keeps the original interpolation bracket.
Ambiguous duplicate timestamps fall back
to the delivered position. The value 000000 is permitted; each track number
still has its own runs.

Storage is proportional to anchors in the retained windows plus one position
and at most the configured history count per active track. A background rebuild
can temporarily retain the previous and replacement index. Each run refers to
its window's immutable measurements. No synthetic path is accumulated during
playback. After locating the track and run, each dot uses binary search for a
bracket and constant-time interpolation.

Slew, dwell, range-bearing endpoints, leaders, PTL, minimum separation graphics,
ATPA attachments, and CRDA ghosts follow displayed positions. PTL and minimum
separation use reported velocity. ATPA pairing and MSAW continue to receive
raw observations and original history.

## Local verification

From the repository root:

```sh
cmake -S . -B build
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

The trajectory, Fusion, and radar tests use synthetic data. An optional local
N90 check reads an existing archive, measures cached display sampling, and
verifies replay after reset:

```sh
STARS_FUSION_TEST_DIR=/path/to/local/archive \
STARS_FUSION_TEST_AT=2026-11-21T16:44:20Z \
build/stars/stars_fusion_tests localRecording
```

Set `STARS_FUSION_TEST_SECONDS=600` with ten minutes of local coverage to
exercise 1,200 successive 2 Hz epochs, including archive-window turnover.

For a native SDL check, choose a recorded UTC minute within playback retention
and run the following with the same archive. This check routes unrelated Qt
weather requests to loopback and verifies history pixels in all three modes.

```sh
STARS_TAIS_DIR=/path/to/local/archive STARS_TEST_FUSION=1 \
STARS_TEST_N90_TARGETS=2026-11-21T16:44:00Z \
build/ui/stars_ui_tests targetRecording
```

## Optional historical ADS-B enhancement

Select **Use ADS-B Enhancement** in the radar pane's burger menu. The option
starts off, applies independently to each pane, and takes effect in either
reconstructed frequency. Original releases the pane's subscriptions. To use
only previously cached public traces, start STARS with `STARS_ADSB_OFFLINE=1`.
Archive byte ranges can indirectly reveal which aircraft interest the client.
[Archive source, licensing, privacy, and cache details](adsb.md)

A TAIS segment must pass the existing generation and trajectory checks first.
Both endpoints and the delivered track must share a valid aircraft address.
Simultaneous duplicate addresses suppress assistance. Each pane requests at
most 256 active aircraft through the process-shared service. A minute-aligned
interest covers the history trail plus bracketing margin and three minutes
ahead. At most two immutable daily slices and 32 segment decisions per address
are retained. Seek, disable, pane destruction and archive replacement invalidate
the associated state. Service revisions prompt a readiness check; a changed
slice can refine a paused display. The same sampler positions the target,
graphical tools and trail. Operational alerts continue to consume original TAIS.

In the TAIS baseline's local east/north metre coordinates, let B be guarded
Hermite (or its linear fallback), a the piecewise-linear supplementary path,
and u the fractional observation time. The anchored path is
`A(t) = a(t) + (1-u)(p0-a(t0)) + u(p1-a(t1))`.
The display returns `B(t) + 0.5(A(t)-B(t))`, with the original TAIS points
returned exactly at the endpoints.

Both endpoints need coverage on the same UTC day and must agree within 100 m.
At least one genuine interior ADS-B ICAO or ADS-R ICAO measurement is required.
Stale, invalid, ambiguous or unsupported observations, internal leg breaks,
gaps over 20 s, and chains with over 128 edges reject the whole segment.
The implementation also rejects chords below 1 m, speed above 800 kt,
backtracking, and an unweighted deviation envelope over 50 m. On each linear
subinterval the cubic residual and quadratic baseline velocity are bounded
using their Bézier control points. Bracket lookup is logarithmic, initial
validation is linear in chain length, and a cached evaluation uses binary
search. Every rejected sample falls back to the existing TAIS sampler.

### Offline evaluation

```sh
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
cmake --build build --target stars_holdout
python3 net/tests/holdout.py "$HOME/Downloads/adsb-n90-test" build/net/stars_holdout
```

The optional scorer uses the earlier experiment's local reader and cache.
Withheld positions are used only for scoring. The report includes median, tail
and maximum errors, turn, gap, density, baseline and source strata, and an
aircraft-cluster bootstrap. On November 23 at N90, 18,860 of 26,044 valid
holdouts passed the supplementary gates. Overall mean error fell from 7.065 m
to 6.882 m at the provisional 50% weight. On common support the corresponding
means were 5.914 m and 5.662 m. Significant turns improved from 9.155 m to
7.960 m, while straight-flight error increased from 4.782 m to 4.855 m.
The 95% bootstrap interval for overall paired mean improvement was
0.119–0.259 m. These are discrepancies from withheld TAIS reports in the same
ten-minute window previously used for threshold selection.

Set `STARS_FUSION_STATS=1` for aggregate pane diagnostics. Current and history
counts refer to samples using accepted descriptors at the current epoch.
Accepted/rejected counts count descriptor validations since reset, including
revalidation after cache turnover. These counts do not count independent radar
observations. The optional `localAssistance` Fusion test uses
`STARS_FUSION_TEST_DIR`, `STARS_FUSION_TEST_AT`, `STARS_FUSION_TEST_SECONDS`
and `STARS_FUSION_ADSB_CACHE` to compare both frequencies against baseline
using an existing matched offline cache. Its coverage counts depend on cache
warmth and asynchronous readiness.

In that holdout run, 19,648 segments contained an interior supplementary
observation before quality gating. Accepted chains used 26,711 distinct
address/timestamp pairs. At the withheld timestamps the median age of the
preceding observation was 2.248 seconds and the median ADS-B bracket was
5.710 seconds. A ten-minute accelerated display run using only local files
measured corrections above 1 mm at 11,853 of 142,441 active track-epochs
at 1 Hz and 61,887 of 284,865 at 2 Hz. Median corrections among changed
samples were 0.84 m and 0.82 m, respectively. The second pass reused the
shared decoded cache. These percentages depend on asynchronous readiness and
do not establish that the 2 Hz algorithm has better coverage.

For native replay validation, set `STARS_ADSB_OFFLINE=1` and optionally point
`STARS_ADSB_OFFLINE_CACHE` at a validated Patch 2 cache. Run the existing
`targetRecording` test with `STARS_TEST_FUSION=1` and a matching local TAIS
recording. It compares frozen target pixels with assistance enabled and
disabled at each frequency.

[Full holdout results by support, motion, gap, density, baseline and source](fusion-holdout.csv). All error columns are in metres.

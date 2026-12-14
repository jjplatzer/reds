# Historical gap reconstruction experiment

Keep the existing 50% blend and the validated, endpoint-corrected polyline.
On the N90 sample the polyline had the lowest mean position error for long
gaps. CV with velocity is a useful candidate for a smoother velocity display
if that becomes a separate objective. Neither its position error nor the
coverage evidence here warrants a production change. The public recovery
limit remains 60 seconds including successor receipt.

## Reproduction

Use the original N90 inputs described in [data tools](data-tools.md). No
network or credentials are used by this experiment. Run in a Release build
from the repository root on a machine with the existing Qt and Go toolchains.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target stars_gaps stars_adsb_tests stars_adsbfusion_tests
ctest --test-dir build -R stars_adsb --output-on-failure
go test ./net/tests/holdout
go build -o /tmp/holdout ./net/tests/holdout
root="$HOME/Downloads/adsb-n90-test"
/tmp/holdout "$root" audit
for q in 0.1 1 10; do
  /tmp/holdout "$root" build/net/stars_gaps tune "$q" > "/tmp/tune-$q.csv"
done
/usr/bin/time -l /tmp/holdout "$root" build/net/stars_gaps eval 0 > /tmp/gaps.csv
```

Use GNU time -v on Linux. Zero selects the frozen settings. The scorer
keeps one trace slice at a time. Only the test and offline targets compile
the smoother. The experiment reuses the same private recovery validation
with an offline ceiling of 120 seconds. No scorer output is read by playback.

## Free archive measurements

On 23 November 2026 from 16:00 to 16:10 UTC the local cache held 293
ADSB.lol gzip traces. They contain readsb trace arrays with relative seconds,
latitude, longitude, altitude, ground speed, track, flags, vertical rate,
sparse state and source in slots 0 through 9. See the [readsb field
definitions](https://github.com/wiedehopf/readsb/blob/dev/README-json.md).
Of 32,897 direct ADS-B or ADS-R ICAO rows, 252 carried the stale flag.
Counts below use the remaining 32,645 rows. Intervals are positive
within-aircraft reporting spacings in seconds, including outages.

| Field | Present | Median | P95 |
|---|---:|---:|---:|
| Position row | 32,645 | 2.59 | 15.62 |
| Speed | 32,639 | 2.59 | 15.62 |
| Track | 32,532 | 2.60 | 15.65 |
| Track rate | 27 | 37.85 | 77.76 |
| Roll | 27 | 37.85 | 77.76 |
| NACp | 7,907 | 11.86 | 53.72 |
| NACv | 8,133 | 11.90 | 53.59 |

The timestamps resolve to hundredths of a second in the inspected rows.
No sparse state supplied seen_pos. Of 32,532 paired speed/track samples,
4,474 repeated the preceding pair. Repetition can also mean steady flight.
Individual measurement ages are unknowable here. Never forward-fill motion
or accuracy fields. Reject stale, duplicate, invalid-position and unsupported
source rows for kinematics. Store tenths of knots and degrees plus two
signed accuracy codes in six bytes, fitting the tail padding of the 56-byte
Observation on macOS arm64. Missing values use -1. Explicit NACv zero disables
velocity updates. Missing NACv uses the conservative default. NACp is retained
for analysis. Roll and track rate at 0.083% support cannot justify another arm.

## Model

Use a tangent plane at the first TAIS fix with 111,120 m per latitude degree,
scaled by cosine of mean endpoint latitude eastward. Wrap longitude differences.
Track is clockwise from north. Speed in knots times 1852/3600 projects onto
(sin track, cos track). Both axes share one fixed 5 by 5 covariance. For each
axis the state contains position, velocity, acceleration and two offsets.
CV keeps acceleration decoupled. For time step h, CV advances by hv and CA
adds h²a/2 to position and ha to velocity. Process covariance for indices
i,j from zero through d uses integrated white acceleration (d=1) or jerk (d=2).

    Qij = q h^(2d-i-j+1) / ((2d-i-j+1) (d-i)! (d-j)!)

The units of q are m²/s³ and m²/s⁵ respectively. The initial velocity mean
is chord velocity with 200 m/s standard deviation. Acceleration starts at
zero with 4 m/s² standard deviation. Velocity arms also update from available
TAIS endpoints (4 m/s) and ADS-B velocities (3 m/s). Position noise is 12 m.
Scale interior variances by max(1,3 s/h) to discount densely repeated state.
These are working assumptions, not calibrated sensor specifications.

Condition on both TAIS positions exactly. Avoid subtracting fitted endpoint
errors independently from every measurement. Instead observe raw local
positions with H = [1,0,0,1-u,u] at fractional time u. The nuisance offsets
are constant states with standard deviation 15 m each and correlation 0.5.
For weights w=(1-u,u) this induces cross-time covariance wᵢ Σ wⱼᵀ in addition
to local noise. It allows common TAIS/ADS-B bias and differential endpoint
drift. It cannot identify the full cross-sensor covariance or remove shared
surveillance errors. TAIS is a correlated evaluation reference.

Residual CV subtracts the Hermite prior and its derivative, estimates the
deviation with zero endpoint positions, then adds the prior back. It starts
with zero residual velocity and 5 m/s uncertainty, avoiding a second endpoint
velocity update. Up to 20 seconds use the production Hermite or linear segment.
Beyond that, the experimental cubic prior uses forward, speed-limited endpoint
derivatives with a chord derivative when missing or implausible.

Initialize position with zero variance. Apply scalar Joseph updates and a
zero-noise final position observation. Run the RTS mean recursion backward
with Cholesky solves on predicted covariance, never an explicit inverse.

    xᵢˢ = xᵢ + Pᵢ Fᵢᵀ solve(Pᵢ₊₁⁻, xᵢ₊₁ˢ − xᵢ₊₁⁻)

Solve once per model per segment, retaining the validated chain of at most
128 edges plus endpoints. Sample cubic Hermite knots with smoothed derivatives.
Reject failed solves or curves whose Bézier control hulls violate latitude or
800 kt bounds. Short segments also enforce forward progress and a 50 m
residual envelope. The input gate retains source, ambiguity, break, day,
20 s edge, endpoint agreement (100 m) and corrected-speed checks.

## Study design

Use only continuous same-address TAIS generations. Explicit drops terminate
a generation. Acquisition, address changes, invalid positions, pseudo,
frozen, coast, excessive latency or pre-existing gaps over 20 s break runs.
Use every fourth report as a start. Within each half-open duration band
(including 120 at the final upper edge), select the endpoint nearest the
midpoint of the band with at least one hidden observation. Withhold the
entire interior. Score observations at least one second from the ends.
Classify turns first by endpoint heading change ≥10 degrees, then acceleration
or deceleration by absolute speed change ≥8 kt, otherwise straight. This
misses maneuvers that reverse within a block.

Tune on ICAO integers divisible by three before 16:03:20 UTC. Evaluate on
other aircraft starting at or after 16:03:20. Choose q by long-gap common
MAE across the two long bands and both velocity settings within model family.
CV and residual use 10, CA uses 1. No evaluation aircraft or times enter tuning.
Overlapping blocks are intentional. CSV errors weight withheld reports, and
coverage counts blocks. Bootstrap 1,000 whole-aircraft resamples with seed 23
on paired absolute-error differences, preserving all repeated windows per
aircraft. Intervals describe this particular traffic sample.

The base column uses the production segment where available. For scoring
only, unavailable positions use the chord. The production-policy column uses
50% assistance or approved recovery through 60 s and otherwise the base.
The extended polyline uses the same policy with the experimental duration
ceiling. Rejected smoother fits use the production-policy column. In actual
playback an unsupported long gap can have no displayed position. The chord
penalty quantifies a hypothetical fallback and is never counted as recovery.
Common support requires the extended chain and all five fits. On this set,
gain compares against the extended policy. On all gaps, gain compares against
the production-policy proxy. Positive gain favors the candidate.

## Results

The inputs included N90 TAIS parts starting at 15:55, 16:00, 16:05 and
16:10 UTC. The compressed index SHA-256 was
`e5ff09247aec43527e1c54815a89da1ade56883d79fc2e9a9d3d0034824c23de`.
The original trace cache's source digest was
`80bfc73cb21aca71f90212f0b91e6e3259e94ba49597ef3b2cb5bf34a95c3e96`.
Different cache coverage will change the result. No TAIS data or traces
are distributed here.

Tuning mean of long-band MAEs in metres

| q | CV family | CA family | Residual |
|---:|---:|---:|---:|
| 0.1 | 48.44 | 14.25 | 29.63 |
| 1 | 19.03 | 13.85 | 15.75 |
| 10 | 13.99 | 14.48 | 13.54 |

Held-out position MAE in metres across eligible blocks, including the
fallback above. V denotes velocity updates. Residual also uses velocity.
Coverage is the number of blocks using production assistance or recovery
and those accepted with the extended ceiling, respectively.

| Seconds | Blocks | Covered prod / ext | Base | Prod | Extended | CV | CV+V | CA | CA+V | Residual |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 5–10 | 2239 | 1739 / 1739 | 6.00 | 5.93 | 5.93 | 9.03 | 6.20 | 11.79 | 5.90 | 6.11 |
| 10–20 | 2632 | 2265 / 2265 | 10.11 | 9.21 | 9.21 | 13.87 | 9.74 | 14.29 | 9.44 | 9.89 |
| 20–30 | 2567 | 2338 / 2338 | 45.52 | 10.94 | 10.94 | 15.91 | 12.43 | 15.97 | 12.19 | 12.60 |
| 30–60 | 2485 | 2210 / 2232 | 110.35 | 19.71 | 18.46 | 22.38 | 20.34 | 22.32 | 20.19 | 20.57 |
| 60–120 | 2186 | 0 / 1926 | 310.43 | 310.43 | 45.60 | 48.55 | 47.32 | 48.63 | 47.29 | 47.79 |

Common-support position MAE in metres

| Seconds | Blocks | Extended | CV | CV+V | CA | CA+V | Residual |
|---|---:|---:|---:|---:|---:|---:|---:|
| 5–10 | 1708 | 5.32 | 9.30 | 5.59 | 12.89 | 5.23 | 5.48 |
| 10–20 | 2103 | 6.50 | 11.80 | 7.11 | 12.78 | 6.73 | 7.22 |
| 20–30 | 2338 | 8.09 | 13.51 | 9.71 | 13.57 | 9.45 | 9.90 |
| 30–60 | 2232 | 9.15 | 13.49 | 11.23 | 13.42 | 11.07 | 11.48 |
| 60–120 | 1926 | 10.23 | 13.55 | 12.16 | 13.65 | 12.14 | 12.70 |

Common support at 60–120 seconds comprised 34,593 withheld observations
across 148 aircraft. Along and cross are mean absolute components relative
to TAIS velocity (chord direction if unavailable). Velocity is mean vector
error against available TAIS velocities using a centered ±100 ms derivative.
Roughness is RMS second difference at ±1 s, a proxy that includes real
maneuver acceleration. Units are m, m/s and m/s². CIs are 95% paired gains
in metres versus the extended polyline.

| Model | RMSE | Median | P95 | P99 | Along | Cross | Velocity | Roughness | Gain CI |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| Polyline | 12.62 | 8.66 | 23.18 | 34.08 | 7.47 | 5.34 | 2.88 | 3.33 | reference |
| CV | 16.60 | 11.33 | 31.65 | 45.75 | 11.08 | 5.45 | 2.38 | 1.58 | −3.91 to −2.75 |
| CV+V | 15.23 | 9.97 | 29.06 | 42.83 | 9.75 | 5.35 | 2.23 | 1.65 | −2.34 to −1.54 |
| CA | 16.66 | 11.47 | 31.61 | 45.81 | 11.95 | 4.40 | 2.41 | 1.62 | −4.09 to −2.75 |
| CA+V | 15.27 | 9.89 | 29.28 | 43.37 | 9.69 | 5.40 | 2.21 | 1.65 | −2.31 to −1.49 |
| Residual | 16.13 | 10.22 | 31.06 | 47.99 | 10.05 | 5.71 | 2.22 | 1.65 | −2.95 to −2.02 |

At 30–60 s the CA+V gain was −1.92 m (−2.30 to −1.55). On 60–120 s
straight, turning and speed-changing blocks the polyline versus CA+V MAEs
were 8.37 versus 9.73, 11.68 versus 14.46 and 9.75 versus 10.49 m.
Velocity and roughness improved despite the along-track penalty. At 60–120 s,
88.1% passed the extended gate. Including unsupported blocks raised polyline
P95 to 201.30 m and P99 to 970.96 m under chord fallback. The 264.83 m
paired gain (225.39 to 309.20) over that proxy largely reflects having
a usable trace. It does not measure an improvement over actual displayed
production tracks. The CSV contains the full support × band × motion ×
model breakdown.

A macOS arm64 Release run used 3.99 CPU seconds in the scorer including
decoding and output. Across 10,502 accepted blocks, fit CPU seconds were
0.059 CV, 0.063 CV+V, 0.064 CA, 0.072 CA+V and 0.064 residual. The full
driver and scorer took 7.85 s elapsed, 8.62 CPU seconds and 49.2 MiB peak
RSS as reported by macOS time (process high-water mark, not summed
simultaneous resident memory). Two runs reproduced the evaluation CSV.

This is one ten-minute terminal sample with synthetic omissions, biased
toward tracks that continued reporting. Real gaps can coincide with lost
ADS-B coverage or identity changes. Evaluate other facilities, days and
actual outages before considering a longer recovery policy.

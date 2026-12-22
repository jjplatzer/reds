# Production trajectory acceptance

## Predeclared rule

Freeze before scoring. Five-minute windows Dec 5 17:00 and Dec 7 21:00 UTC
2026 on A90 C90 I90 MIA N90 NCT PCT SCT where available. Substitute Dec 6
18:00 for missing windows. Supplement with Dec 12 23:00 A80/CVG, whose
only paired dates were already in research. Reserve D01/S46. Exclude prior
training and validation aircraft. Evaluate [5,10), [10,20), [20,30),
[30,60] seconds independently. Compare with current displayed policy.
Count unavailable intervals as missing, never add synthetic positions.

Enable only if independent dates have ≥40 aircraft, ≥200 fitted blocks,
positive paired aircraft-bootstrap 95% lower bound and ≥0.25 m and ≥3%
MAE reduction on common support, positive all-displayed gain, no coverage
loss, no >5% regression in RMSE, P95, P99, velocity error, boundary
mismatch or RMS roughness. Require nonnegative MAE gain on each independent
date. Cap mean cold fit at 100 µs, added cached lookup at 1 µs and retained
curve payload at 8 KiB per segment. Supplemental sites are reported separately.
A failed band keeps its previous algorithm. No retuning.

Before scoring we found no paired data on Dec 5 or at 18:00 on Dec 6
and substituted Dec 6 23:55 UTC. Dec 7 was available as planned.

## Production path

Only ADS-B-assisted reconstruction changes. The existing TAIS run index
still decides identity, acquisition, termination, continuity and lookahead.
A normal segment needs the original 50% assisted path. Recovery needs the
original corrected path through receipt, including the 60 s cap from first
measurement to receipt. The second report cannot be over 30 s old.
The new model cannot open a gap. On rejection use that original path,
then the existing TAIS-only interpolation where available. Leave unavailable
recoveries unavailable. Original playback is unchanged.

The [motion clock](tais-timing.md) can start drawing a validated recovery
before the final anchor in the current run reaches the recorder. It uses
the synchronized STARS time corroborated by SAFA, bounded below by the
latest measurement in the delivery. The receiver still controls run
boundaries and track lifetime. Only a delivered anchor can supply a
recovery decision to Traffic.

For [5,20) and [30,60] seconds of measurement separation, require receipt
at or after the second measurement, at least 1 m displacement and a usable
interior ground velocity. Revalidate the bracket with ADS-B times shifted
by −156 ms, including source, endpoint and discontinuity checks. This is
a fixed registration estimate. The archived clocks remain untouched.

Use the shared CA RTS implementation in `net/smoothing.cpp`. The white
jerk intensity is 1 m²/s⁵. Position, ground velocity and endpoint offset
variances are 144 m², 9 (m/s)² and 225 m² with offset correlation 0.5.
Inflate observation variances by max(1, 3/Δt) for Δt in seconds. Use
TAIS velocity variance 16 (m/s)² and exact position constraints. No learned
parameters, roll or track-rate observations enter playback. Reject a failed
solve or a cubic outside the control-point bounds for latitude, 800 kt
speed and, where a TAIS segment exists, forward progress and 50 m residual.
Use the original recovery from the second measurement through receipt.
Cache up to 32 regular descriptors and one recovery per interest, including
failed attempts. Replacing the index or slice invalidates the descriptors.

## Independent-date decision

Withhold consecutive reports and compare to their TAIS measurements.
This measures agreement with a correlated reference. It cannot establish
accuracy during actual surveillance outages. The scorer calls the same
segment factory as STARS and separately forces the candidate on every band.
Selected output matched candidate scores exactly except in [20,30), where
it matched the existing policy. Gains use paired aircraft clusters and
1,000 bootstrap draws. Positive values favour CA.

| Seconds | Common blocks / aircraft | MAE gain in m (95% CI) | Dec 6 / 7 gain | Decision |
|---|---:|---:|---:|---|
| 5–10 | 2008 / 293 | 0.360 [0.264, 0.455] | 0.335 / 0.408 | enable |
| 10–20 | 3002 / 298 | 0.281 [0.167, 0.396] | 0.298 / 0.250 | enable |
| 20–30 | 3096 / 292 | 0.525 [0.153, 0.837] | 0.401 / 0.755 | retain prior, RMSE +5.2% |
| 30–60 | 2865 / 284 | 0.734 [0.356, 1.072] | 0.600 / 0.980 | enable |

Common rows require successful fitting. Displayed rows include actual
fallbacks. No chord substitutes for an unavailable trajectory. Position
metrics and absolute along/cross components are metres. Velocity error
and mean endpoint velocity mismatch (jump) are m/s against available TAIS
velocities. Roughness is RMS centred second difference at 1 s in m/s².
Only reference points at least 1 s from both ends support this stencil.
The band column gives the lower edge in seconds.

| Band | Support | Arm | MAE | RMSE | P95 | P99 | Along | Cross | Velocity | Jump | Roughness |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 5 | common | existing | 5.159 | 6.238 | 11.893 | 17.733 | 3.599 | 2.927 | 3.464 | 1.960 | 2.271 |
| 5 | displayed | existing | 5.645 | 10.076 | 12.252 | 37.208 | 4.071 | 2.921 | 3.591 | 1.414 | 2.150 |
| 5 | common | candidate | 4.799 | 5.794 | 10.533 | 15.896 | 3.080 | 3.004 | 2.909 | 1.826 | 1.227 |
| 5 | displayed | candidate | 5.390 | 9.885 | 11.166 | 37.208 | 3.702 | 2.976 | 3.197 | 1.319 | 1.424 |
| 10 | common | existing | 6.137 | 7.596 | 14.322 | 23.166 | 4.173 | 3.541 | 2.999 | 1.805 | 2.190 |
| 10 | displayed | existing | 8.093 | 20.310 | 16.581 | 76.898 | 5.749 | 4.120 | 3.175 | 1.596 | 2.225 |
| 10 | common | candidate | 5.856 | 7.224 | 13.633 | 22.027 | 3.883 | 3.478 | 2.723 | 1.384 | 1.174 |
| 10 | displayed | candidate | 7.859 | 20.197 | 15.870 | 76.898 | 5.507 | 4.068 | 2.945 | 1.251 | 1.453 |
| 20 | common | existing | 8.713 | 11.333 | 22.217 | 37.682 | 6.834 | 3.879 | 3.486 | 3.775 | 4.156 |
| 20 | displayed | existing | 8.722 | 11.357 | 22.235 | 37.789 | 6.842 | 3.881 | 3.484 | 3.772 | 4.152 |
| 20 | common | candidate | 8.187 | 11.921 | 20.715 | 38.736 | 5.813 | 4.337 | 2.702 | 1.448 | 1.224 |
| 20 | displayed | candidate | 8.198 | 11.942 | 20.768 | 38.975 | 5.824 | 4.338 | 2.701 | 1.452 | 1.228 |
| 30 | common | existing | 10.218 | 13.268 | 26.620 | 43.325 | 7.972 | 4.567 | 3.416 | 3.762 | 3.892 |
| 30 | displayed | existing | 10.216 | 13.266 | 26.616 | 43.325 | 7.971 | 4.567 | 3.417 | 3.761 | 3.891 |
| 30 | common | candidate | 9.483 | 13.014 | 24.390 | 42.329 | 7.010 | 4.680 | 2.619 | 1.413 | 1.217 |
| 30 | displayed | candidate | 9.482 | 13.012 | 24.389 | 42.329 | 7.010 | 4.680 | 2.620 | 1.413 | 1.216 |

Coverage includes blocks without a centred reference. Both policies
displayed exactly the same blocks. Prior counts include deliberate band
rejection. Timing measures successful additional cold fits and 128 probes
per fitted segment in a Release build on macOS arm64. Bytes are additional
retained knot capacity per fitted curve, excluding fixed descriptor and
allocator overhead. The rejected row gives hypothetical cost.

| Band | Displayed / total | Prior / displayed | Fit µs | Prior / CA ns per probe | Mean / peak bytes |
|---|---:|---:|---:|---:|---:|
| 5 | 2843 / 2843 | 817 / 2843 | 3.71 | 41 / 24 | 171 / 840 |
| 10 | 3662 / 3666 | 659 / 3662 | 4.56 | 42 / 25 | 214 / 1440 |
| 20 | 3105 / 3536 | 3105 / 3105 | 6.29 | 28 / 26 | 294 / 2080 |
| 30 | 2867 / 3396 | 2 / 2867 | 9.30 | 30 / 27 | 449 / 3160 |

The complete offline comparison including challengers took 7.38 user
and 0.34 system CPU seconds, 8.36 s elapsed and 28.9 MiB peak RSS as
reported by macOS time. These measurements cover sampling and offline
processing. Full GUI frame times and application RSS depend on traffic.

In ascending band order the frozen experimental ridge selector gained
0.017, 0.202, 0.883 and 0.267 m on common support relative to the selected
policy (0.012, 0.167, 0.880 and 0.267 m across displayed points).
The shortest-band interval includes zero. The 20 s comparison includes
changing the underlying model. Keep the selector offline.

A80 and CVG had no new independent date. Their separate Dec 12 sample
(35–36 aircraft per band) showed common MAE reductions of 0.354, 0.219,
0.577 and 0.641 m. P99 rose from 18.434 to 19.443 m in [10,20) and from
23.326 to 26.347 m in the rejected band. The longest band's MAE interval
included zero. Recheck tails with more dates before broader conclusions.

## Reproduce

Run the [calibration recipe](calibration.md) through calibrate. Keep the
same working directory and SCORER. Repeat its index download, TAIS download
and prepare loop for days 06, 07 and 12 with the sites and times above
(2355, 2100 and 2300). Use the same 24-aircraft hash selection. Then run
in Bash, without refitting on the new windows.

```bash
awk '$1=="selected"{print $2}' ???{09,10}/audit | sort -u >exclude
for w in ???{06,07,12}; do
  d=${w:3:2}
  case $d in
    06) hm=23:55 ;;
    07) hm=21:00 ;;
    12) hm=23:00 ;;
  esac
  EXCLUDE="$PWD/exclude" ./hold "$w" phase "${w:0:3}" "2026-12-${d}T${hm}:00Z" >"$w/blocks" 2>"$w/audit"
done
/usr/bin/time -l ./hold accept . A8011/coeff >accept.csv 2>cost.log
```

Use GNU time -v on Linux. Only the phase-two challenger uses coefficients.
The command reports independent dates separately and pooled, plus the
supplemental group. Keep D01 and S46 reserved for prospective validation.

# Data tools and offline checks

Run these commands from the repository root with Go 1.25 or newer. Desktop
builds use Go to install maps. The renderer-only CMake configuration
(`STARS_UI=OFF`) does not need it. The desktop runtime has no interpreter
dependency. The only remaining project Python scripts are the five optional
BARCO calibration and reporting tools in `cmd/barco`. Their scientific stack
includes NumPy, SciPy with HiGHS, Matplotlib and scikit-image.

## Video maps

```sh
go run ./cmd/crc2stars install resources/videomaps.json /tmp/reds-maps
go run ./cmd/crc2stars update /tmp/new-map-stage videomaps-test
go test -race ./cmd/crc2stars ./cmd/reds2stars
```

Install owns the destination's `*.json.zst` files. It verifies existing files
and cached downloads by SHA-256, fetches missing pins over HTTPS, and replaces
files by rename. Stale bundles are pruned only after successful installation.
Use `install -cache DIR` or `STARS_VIDEOMAP_CACHE` to override
`~/.cache/reds/videomaps`. A populated cache and Go module cache allow offline
builds. Both map operations limit concurrent downloads to four.

Update needs network access and a new work directory. It stages a manifest,
changed configs and changed assets using the configured facilities. Only
videoMaps, mapGroups and videoMapIds are refreshed. Missing update stamps
force geometry checks. Identical asset hashes retain their existing releases.
The stage appears only after successful conversion. Publishing remains a
separate step in the video-map workflow. Existing local CRC extraction flags
and the config product still work.

## Legacy REDS imports and references

```sh
go run ./cmd/reds2stars cazones -in /path/to/legacy-reds -out /tmp/import
go run ./stars/tests/generate maps /path/to/legacy-reds /tmp/maps.json
go run ./stars/tests/generate dcb /path/to/legacy-reds /tmp/dcb --font-b
STARS_TEST_DCB=1 STARS_DCB_REFERENCE=/tmp/dcb build/stars/stars_dcb_tests
```

CA import reads the airport CSV and facility configurations. The output is
`geo/ca.json.zst` beneath the output root (default `resources`). The default
bitmap command still emits only fonts and cursors. Both reference generators
run Go tests through temporary overlays on a compatible historical checkout
with its own Go dependencies. DCB capture needs a macOS desktop and OpenGL.
Omit `--font-b` for set A. The geometry reference uses its own pinned manifest.

## TAIS source timing

For a three-minute report using an existing archive root containing `tais/v1`, run

```sh
cmake --build build --target taischeck
STARS_TAIS_DIR=/path/to/archive build/net/taischeck --timing N90 2026-12-16T19:00:00Z
```

The optional report counts decoded records with a STARS sequence and
synchronized clocks. It compares SAFA receipt minus STARS creation under
two interpretations of the date-free UTC `recSTARSTimestamp`. JMSDD Rev E
Table 10 specifies hundredths of a second. Archived AIG210 values can
exceed 8,639,999 and agree with milliseconds instead. REDS retains the
raw value. Each comparison requires both sync flags to be true and the
value to fit within one day in the proposed units. Early UTC values may
fit both. The nearest-day difference handles midnight and can be negative.
These differences cannot establish absolute clock accuracy or delays
longer than half a day.

The STARS sequence belongs to the individual XML record. It is separate
from the recorder sequence and the JMS stream ID. Multiple records may
share a sequence. The diagnostic makes no loss or ordering decision.
Playback still uses archive receipt order, MRT for measurements and
SAFA receipt with recorder receipt fallback for flight-plan revisions.

## Validation

```sh
go run ./cmd/cifp2stars/benchmark/run
cmake --build build --target taischeck stars_holdout
go run ./net/tests/s3 build/net/taischeck
go run ./net/tests/holdout "$HOME/Downloads/adsb-n90-test" build/net/stars_holdout
```

See the [CIFP instructions](../cmd/cifp2stars/README.md) for historical
comparison prerequisites. The S3 test uses an installed AWS CLI v2 and
disposable loopback credentials. The separate recorder workflow runs
`server/internal/recordertest` only on a disposable Ubuntu systemd runner.
It starts the fixture service and checks signed conditional uploads, checksums,
offline drain, TLS traffic and reconnection. Never run it on a deployment host.

The holdout driver reproduces the original N90 experiment for 2026-11-23
16:00–16:10 UTC. Supply the original experiment directory with
`tais/**/*.jsonl.zst`, `index.json.zst` and cached gzip traces under
`cache/adsb/2026-11-23/<SHA-256 of compact sorted source JSON>/`.
It reads these local inputs without importing the experiment's scripts.
Missing aircraft traces fall back to the baseline through the C++ scorer.
The bootstrap uses the original seed 23 and samples whole aircraft clusters.

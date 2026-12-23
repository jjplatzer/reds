# Data tools and offline checks

Run these commands from the repository root with Go 1.25 or newer. Desktop
builds use Go to install maps. The renderer-only CMake configuration
(`STARS_UI=OFF`) does not need it. The desktop runtime has no interpreter
dependency. The only remaining project Python scripts are the five optional
BARCO calibration and reporting tools in `cmd/barco`. Their scientific stack
includes NumPy, SciPy with HiGHS, Matplotlib and scikit-image.

## Communications search

The ATC Communications window reads an optional local `feeds.jsonl` next to
`profiles.json` each time the window opens. On macOS this is
`~/Library/Application Support/STARS/feeds.jsonl`. No catalogue is bundled.
Search by airport, feed name, mount, channel description or MHz. For example,
`KSFO 135.65` and `KSFO 135650` match a listed 135.650 MHz channel. Hover
over a result for the full channel list. A listed feed does not establish
recording availability for any playback date.

Use the [GitHub pyliveatc exporter](https://github.com/LeMetadatarr/pyliveatc/tree/1e362c377908e20fd3679132ccd151c470a34bcf)
to prepare this file offline. The unrelated PyPI package named `pyliveatc`
at version 0.1.0 lacks these APIs. From a checkout of the linked revision,
with Beautiful Soup and lxml available, this example converts a saved airport
search page to a local export. Supply the actual airport because a mount can
serve several airports and its prefix may be misleading.

```sh
python3 - KSFO ~/Downloads/ksfo.mhtml <<'PY'
import dataclasses, email, email.policy, pathlib, sys
from pyliveatc import parse_search_html, export_feeds_jsonl

airport, path = sys.argv[1:]
page = pathlib.Path(path).read_bytes()
if path.lower().endswith((".mhtml", ".mht")):
    msg = email.message_from_bytes(page, policy=email.policy.default)
    page = next(p.get_payload(decode=True) for p in msg.walk()
                if p.get_content_type() == "text/html")
feeds = parse_search_html(page.decode("utf-8", errors="replace"))
if not feeds:
    sys.exit("No feed tables found")
export_feeds_jsonl([dataclasses.replace(f, icao=airport.upper()) for f in feeds],
                   airport.upper() + ".jsonl")
PY
```

Combine the desired airport exports, one JSON object per line, into
`feeds.jsonl`. Preserve the previous file until the new export is verified.
REDS uses `mount_id`, `title`, `icao` and the optional `frequencies` array
of `title` and `frequency` strings. REDS combines channel tables for shared
mounts. When no table exists, it also searches explicit decimal VHF/UHF
channels in feed titles and marks them “from title”. Numbers embedded in
mount IDs are ignored for frequency searches. “Frequency unavailable in
catalogue” means the local metadata is incomplete.

### Playing a local LiveATC recording on macOS

1. Load a radar recording and open **ATC Communications → Play LiveATC
   Recording** (⌘⇧R). Click a feed or press Return for the first result.
   Selection pauses running playback. A shared receiver can carry more than
   one frequency.
2. **Open LiveATC Archive** opens the selected mount in the default browser.
   Complete any verification there and download the indicated UTC half-hour.
   Keep the original filename, for example `Feed-Dec-03-2026-1730Z.mp3`.
3. Use **Open MP3…** to select the file. Check the receiver yourself. The
   archive filename and search mount can differ, so REDS checks the UTC
   interval and decoded coverage only. Preparation never starts playback.
4. Tap Shift or click Play on the radar title bar. The waveform shows the
   current UTC position on the left and the following 60 seconds. Radar seeks
   reposition audio. **Mute ATC Communications** silences only that pane's
   radio stream. Closing the dialog leaves it attached. **Remove** detaches it.

AudioToolbox decodes one local slot in the background to 8 kHz mono PCM
(up to 28.8 MB plus 180 kB of peaks). The SDL stream follows radar time.
Device latency, encoder padding and receiver timestamp errors remain
uncalibrated. Audio stops at the end of the clip or its UTC half-hour,
whichever comes first. Open the next file manually. Changing the radar
recording clears the selection. REDS does not handle browser credentials,
monitor Downloads or store copies of recordings.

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

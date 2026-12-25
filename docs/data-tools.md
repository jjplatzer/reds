# Data tools and offline checks

Run these commands from the repository root with Go 1.25 or newer. Desktop
builds use Go to install maps. The renderer-only CMake configuration
(`STARS_UI=OFF`) does not need it. The desktop runtime has no interpreter
dependency. Optional Python research tools include BARCO calibration,
track-quality experiments and local transcription review.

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

### LiveATC recordings on macOS

1. Load a radar recording and open **ATC Communications → Play LiveATC
   Recording** (⌘⇧R). Click a feed or press Return for the first result.
   Selection pauses running playback. A receiver can carry several frequencies.
2. REDS checks Downloads for the receiver and UTC half-hour. On a miss it
   opens LiveATC in the default browser. Verify the receiver, date and time,
   complete the site's verification and submit. With the Chrome helper the
   MP3 saves automatically. Otherwise save it in Downloads. REDS watches for
   completed filenames and prepares audio in the background. Grant Downloads access if macOS asks.
3. For manual downloads, if the archive name differs from the mount,
   use **Open MP3…** once for the current slot. Check the receiver yourself. REDS remembers that filename
   prefix for the mount. Automatic matching otherwise treats underscores in
   the mount as hyphens and ignores case. For example, `kiah2_app_134000`
   matches `KIAH2-App-134000-Dec-20-2026-2300Z.mp3`.
4. Tap Shift or click Play on the radar title bar. The waveform spans the next
   60 seconds. **Mute ATC Communications** silences only that pane's radio.
   Closing the dialog leaves it attached. **Remove** detaches it.
5. **Get Next Recording** requests the following UTC slot without pausing.
   Download before the boundary. REDS prepares the next file automatically
   when available. Without it, radar continues and radio falls silent.

#### Optional Chrome helper

In `chrome://extensions`, enable Developer mode, select **Load unpacked**
and choose [tools/liveatc](../tools/liveatc). After updating, reload the
extension and allow the Downloads permission. Set Chrome as the default
browser and use the standard Downloads directory. Open a fresh archive
page from REDS.

The helper fills the date and time and waits for you to verify and click
Submit. It asks Chrome to save the matching MP3 as
`REDS-<mount>-<UTC stamp>.mp3` so archive aliases work without manual
mapping. It does not read tokens, cookies or download history. If the
form changes or the signed link is missing, use the manual workflow.
Run `node tools/liveatc/test.cjs` for an offline simulation of the form
and download service. Node is only needed for this optional check.

#### Timing and calibration

Radar time drives the SDL audio queue and waveform. **Audio advance** is
saved per receiver. If a known radio event sounds 500 ms late, enter 500.
Use a negative value to delay audio and zero to reset. This does not change
radar time. A controller instruction and the aircraft's response are distinct
events and cannot establish an absolute time offset.

AudioToolbox decodes up to 32 minutes per file at 8 kHz mono. Two decoded
slots use at most 61.44 MB of PCM plus 3.072 MB of waveform data per pane.
Dark blue shows signed peaks and light blue shows RMS amplitude. The extra
tail supports alignment. REDS looks for two distinct, unique, non-quiet
200 ms PCM matches at least one second apart within ±10 s of the nominal
boundary. A verified offset carries forward through consecutive recordings.
Without a match it uses the nominal UTC boundary. Opening a new session starts
from the selected file's nominal UTC time and saved manual adjustment.
Overlap establishes relative timing only. Device latency and the original
receiver's UTC accuracy remain unmeasured.

## Private transmission review

This optional research tool runs separately from the desktop app. Use local MP3s
you have permission to process. Keep recordings, drafts and labels private.
On Apple silicon with Python 3.11 and uv, run from the repository root.

```sh
uv venv --python 3.11 build/atcreview/env
py=build/atcreview/env/bin/python
uv pip install --python "$py" silero-vad==6.3 onnxruntime imageio-ffmpeg mlx-whisper==0.4.3
export HF_HOME="$PWD/build/atcreview/hf"
"$py" cmd/atcreview/review.py serve --model mlx-community/whisper-small.en-mlx
```

Open [Add recordings](http://127.0.0.1:8765/recordings) in Chrome. Use one
server per dataset. The planner uses the local feed catalogue and the zstd
CLI to associate airports with CRC configurations. Override with `serve --feeds
PATH`. Without a catalogue use the local MP3 picker. The small English model
downloads on first use unless you pass a local MLX directory to `--model`.

Select a suggested feed or search by facility, title, receiver or MHz.
Explicit initial and feeder titles are preferred. Phase is an editable hint.
The planner rotates UTC slots over four recent days and prefers facilities
with fewer imported sessions. Check the date, phase and split before opening
the archive. The Chrome helper above fills the request. Complete verification
and press Submit. The local server watches Downloads for ten minutes for the
exact REDS receiver and UTC filename (including Chrome duplicate suffixes).
It also accepts an existing matching file. Stop watching to choose another.
One import runs at a time, with a 32 MiB MP3 limit.

Choose 10, 20, 40 or all eligible clips. Sampling takes consecutive groups
of five spread across the session. Reimporting reuses the first selection.
The local review page offers optional speaker labels. Prior text appears
only for immediately adjacent, approved training clips less than a minute
apart. It can be unrelated traffic. Avoid inferring missing words.

The standalone commands `prepare --facility I90 --icao KIAH --split train
--phase Final --sample 20 FILE` and `draft` also work with the server stopped.
Run `python3 -m unittest discover -s cmd/atcreview` for offline HTTP tests.

- Assign entire sessions to `train`, `validation` or `test` before drafting.
  The tool groups each facility's UTC date and rejects conflicting assignments.
  Reserve independent dates and facilities and check for rebroadcast or overlapping
  feeds manually. Keep a representative blind test sample separate from hard cases.
- Input names must end with a LiveATC timestamp such as `-Dec-20-2026-2300Z.mp3`.
  FFmpeg decodes mono 16 kHz PCM. Silero ONNX uses 440 ms minimum silence
  and 200 ms padding. Retain 0.7–28 s clips entirely inside the nominal half
  hour. Offsets are exact sample indices [start, end) in that PCM. UTC assumes
  the filename clock and excludes REDS Audio Advance. Damaged frames, feed
  drift, missed speech and merged transmissions require separate checks.
- Drafting skips reviewed clips, existing drafts and all non-training sessions.
  Use `--limit 20` for a small batch. A local converted MLX model directory
  also works. A PEFT adapter alone cannot be loaded by this command.
- Follow the inline guide. Escape replays and Cmd+Enter approves. Edits save
  automatically. Uncertain, skipped and unfinished items stay out of exports.
  Export downloads approved speech and confirmed noise for the selected split
  across all sessions. The JSONL contains references to audio, not audio bytes.
- Back up the entire ignored `.atcreview/` directory, especially `reviews.jsonl`.
  PCM takes about 55 MiB per half hour. A session is identified by its MP3
  SHA-256. Its `<session>.pcm` contains signed little-endian 16-bit samples.
  Set `--data DIRECTORY` before each subcommand to use another private corpus.

### Private Whisper fine-tuning

See [local ATC captions](../stt/README.md) for native playback, adapter conversion and validation results.

The [LoRA notebook](../cmd/atcreview/whisper.ipynb) runs independently of
labeling. Use a private GPU runtime only for audio you have permission to
upload and train on. Nothing in REDS uploads a recording or starts a cloud job.

1. For a first pipeline check with training sessions only, run
   `python3 cmd/atcreview/snapshot.py --pilot C90`. This reserves Chicago in
   the ZIP only. Previously drafted clips are unsuitable for blind validation.
   The pilot reports metrics and saves resumable state without selecting an
   adapter. Keep labeling during the run.
2. Before the first measured run, label independent sessions as validation
   without drafts. Include initial and final approach, multiple facilities
   and pilot readbacks. Freeze these labels and keep independent test sessions
   untouched. Run `python3 cmd/atcreview/snapshot.py` without the pilot flag.
3. Upload the notebook to a private Colab or Kaggle GPU runtime. Use the
   printed ZIP as input and follow the instructions in the notebook. Use
   private persistent storage for OUTPUT or save the entire run directory
   before disconnecting. Rerunning the same configuration resumes after the
   last completed epoch. A changed snapshot starts a new run from the base.
4. Compare the downloaded private `predictions-*.json` files after each round, initially
   every 100 additional approved clips. Check that the validation fingerprint
   and recipe match. Compare word error, exact numeric sequences and empty
   decodes against epoch zero. A lower WER can still hide wrong callsigns and
   clearances. Review numeric errors before adopting any adapter.

The standard-library exporter uses Python 3.11+. It copies only approved
speech excerpts, transcripts, facility, date, validation clip UTC boundaries
and split into a content-addressed
ZIP under `.atcreview/`. Bracketed or ellipsis-marked speech, noise, incomplete
reviews, test audio, notes, drafts and contextual guesses stay out. Identical
audio and mixed facility-day assignments fail export. Check rebroadcasts
manually. Keep all snapshots and checkpoints private.

Version 2 normalizes common spoken digit sequences, grouped numbers, altitudes,
frequencies and runway sides in training copies. Original reviews and validation
references stay intact. Rebuild older ZIPs. The notebook keeps strict raw scores
and exports validation predictions for every completed epoch, including epoch
zero. The timestamps bound the whole clip. Keep the matching ZIP and local PCM.

### Local validation scoring

```sh
cmake --build build --target atc_context
python3 cmd/atcreview/score.py ~/Downloads/predictions-RUN.json
```

Replace RUN with the notebook run ID. Use the same local `--adsb` and `--tais`
directories across rounds. The scorer matches audio hashes and timestamps,
normalizes both sides and reports normalized WER and numeric sequence accuracy
per epoch and facility. Compare epoch zero to subsequent epochs on the same
validation set. Test audio stays out of this workflow.

For each recognized reference field, `total` counts clips, and `raw` and
`context` count exact ordered matches before and after the resolver. Both use
the same number parser and FAA dictionary. Only the assisted predictions use
nearby traffic and procedure ranking. `fixed` and `broken` count changes from
incorrect to correct and vice versa. Extra fields are reported separately
because the reference parser can miss them. These are parser-based diagnostic
scores, not human annotations of every command. Context supplies candidate
callsigns and fixes without rewriting prose. Check available surveillance
coverage and review errors before selecting a model.

### Offline draft suggestions

Run alongside review from the repository root with a testing-enabled CMake
build and Python 3.11+. This step uses existing drafts and training clip
metadata only. It never reads reviews, downloads data or changes exports.

```sh
cmake --build build --target atc_context
python3 cmd/atcreview/resolve.py
open .atcreview/suggestions.html
```

Use `--session HASH_PREFIX` to limit processing to one recording. Each run
replaces the private HTML report and `suggestions.jsonl` for the selected
input. Supply `--context PATH` for another build, `--adsb PATH` for the REDS
cache containing `indexes/` and `traces/`, or `--tais PATH` for a local
archive containing `tais/v1/`. The default ADS-B path is
`~/Library/Caches/STARS/adsb/v1`. TAIS is optional.

The native helper uses the same FAA dictionary, airport data, procedure
branches and archive decoders as REDS. It collects nearby ADS-B and ADS-R
identities and active TAIS reports with inline plans within 80 NM of the
airport and 30 seconds either side of the clip midpoint. Signed offsets in
the report use the recording clock. Missing or partial caches cannot rule
out a callsign. A nearby identity does not establish frequency or speaker.

- Exact telephony matches keep all FAA candidate codes until local evidence
  disambiguates them. Unique tail suffixes and number-only suggestions are
  marked separately. A leading three- or four-digit flight number can resolve
  to a single nearby ADS-B or ADS-R flight, even if the operator is missing.
  Another matching flight or aircraft address blocks the suggestion. The report
  shows the FAA spoken name when available. Number-only guesses cannot guide
  navigation or readbacks.
- Explicit phrase cues identify numeric fields. Bare ambiguous values stay
  untyped. A correction can supersede an earlier field of the same kind.
  Possible readbacks require adjacent clips within 35 seconds, the same
  identifier at opposite ends and agreement on shared typed fields.
- Spoken fix candidates come from the airport's compiled STARs and approaches.
  A spoken runway narrows the search to matching approaches. Spelling,
  approximate pronunciation, aircraft distance and track rank candidates.
  Close scores stay unresolved. The procedure cycle may differ from the
  recording date. No suggestion establishes a clearance.

## Spoken callsigns

The generator reads FAA JO 7340.2 Chapter 3
[operator assignments](https://www.faa.gov/air_traffic/publications/atpubs/cnt_html/chap3_section_1.html)
and [US special callsigns](https://www.faa.gov/air_traffic/publications/atpubs/cnt_html/chap3_section_4.html).
The HTML snapshot identifies itself as 7340.2P. It may lag the
[current order](https://www.faa.gov/regulations_policies/orders_notices/index.cfm/go/document.current/documentNumber/7340.2)
and subsequent notices. Assignments are not keyed by playback date.

```sh
go test ./cmd/callsigns
go run ./cmd/callsigns
zstd -dc resources/meta/callsigns.csv.zst > /tmp/callsigns.csv
```

Use `-input directory` with saved `chap3_section_1.html` and `chap3_section_4.html`.
Section 1 includes all 6,243 Section 3 identifiers. For the 540 blank phrases
REDS generates phonetic spellings (ALW → ALPHA LIMA WHISKY) as recognition
hints. Section 4 adds 22 special identifiers, including NASA and FEMA.
The remaining 98 phrases without IDs are available through `knownTelephony`
and have an empty CSV identifier. Special assignment expiration dates are
not evaluated during lookup.

REDS builds two in-memory indexes on first use. Pass the operator phrase alone
to `aviation::airlineDesignators` and handle multiple candidates. It ignores
case, spacing, periods, hyphens and apostrophes, preferring the exact spelling
when possible (RYAN AIR → RYA, RYANAIR → RYR). Identical phrases prefer the
longest identifier (NOAA → NOAA). Use `aviation::airlineTelephony`
for the reverse lookup. Flight-number parsing and speech recognition are separate.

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

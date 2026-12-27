# Local ATC captions

Build REDS normally with the Qt UI enabled. CMake initializes the
[whisper.cpp](https://github.com/ggml-org/whisper.cpp/tree/v1.9.6) Git submodule
in `stt/whisper.cpp` if missing and links the engine statically. After switching
branches or updating REDS, run `git submodule update --init -- stt/whisper.cpp`
to match the pinned commit. The macOS bundle includes the upstream license and embedded
Metal kernels. No model ships with REDS.

In ATC Communications load a recording and click **Transcribe**. Choose a
trusted local whisper.cpp GGML file or download stock multilingual Turbo
(1.62 GB). REDS checks the downloaded length and SHA-256 before installing
it in the application's data directory under `stt/ggml-large-v3-turbo.bin`.
Use `REDS_WHISPER_MODEL` to override the path, including after installing
stock weights. Use a new filename when switching models. Audio, radar data
and captions stay local. The desktop needs no Python environment.

The worker converts playback PCM from 8 to 16 kHz, decodes English greedily
and displays the segment containing the current audio sample time. This uses
Audio Advance and the recording splice correction. Whisper timestamps are
estimates. Each 24 s window gets up to 3 s of context on either side. Each
pane retains at most three windows and one outstanding job. A single worker
shares the model across panes and releases it after a minute idle. Switching
recordings or seeking discards stale work. Model loading can delay the first
caption, including after a file transition. Adjacent windows can disagree at
their edges. Closing the dialog stops transcription without pausing playback.

## Interpreting a transmission

The first caption line applies confidence masking and eligible radar callsign
corrections to Whisper's output. The “Possible” line shows
the active interpretation of that segment. A question mark flags an inferred
or questionable field. Hover over the caption to see evidence, review flags
and superseded values. These are experimental suggestions. No interpretation
acts on a track.

The shared C++ parser expands spoken digits, decimal points, thousands,
phonetic registration letters and common acronyms. It recognizes callsigns,
headings, altitudes, flight levels, speeds, handoff frequencies, squawks,
altimeters, runways, approaches and fixes. Directional cues constrain fix
matching against local procedure legs. Explicit aircraft matches can also
supply geometry. A leading number alone needs a unique broadcast match with
no conflicting plan. Incomplete traffic coverage can hide competing aircraft.
A full airline callsign can also appear at the end of a readback.

Corrections such as “heading 090, correction 180” keep both fields and mark
the earlier heading superseded. The parser cannot resolve corrections across
segments or reliably associate a reply with a previous transmission. It flags
some incomplete cues and unlikely values. Local frequency lists and approach
data can be incomplete. A matching catalogue entry or procedure establishes
only that a candidate exists.

A no-speech probability above 0.6 or a field overlapping a text token with
log probability below -2 prompts review. These thresholds are heuristics.
When token bytes do not reconstruct the raw segment the parser reports the
alignment problem and skips token-based flags. Never interpret a missing
flag as proof that the words or numbers are correct.

### Replay saved diagnostics

Keep the original PCM and JSON context files at their recorded paths. Run
from the repository root with the same airport catalogue and resources.
Use a separate output file to preserve the original run.

```sh
build/stt/stt_check --replay build/run-0.jsonl >build/interpreted.jsonl
python3 cmd/atcreview/benchmark.py "$SNAPSHOT" build/interpreted.jsonl --interpretations
```

Replay skips Whisper and appends `literal` and `interpretation` to each
diagnostics entry. Both use the same normalized words and original token
scores. Only the latter uses traffic, procedures and the frequency catalogue.
Word and field offsets are half-open UTF-16 indices in `raw`. Each field
includes a kind, value, action, unit, evidence, flags and supersession state.

The scorer compares ordered lists of active values by kind and clip with
the existing Python parser's reading of human labels. The `raw` column here
means literal parsing. Keep extra proposals separate because the reference
parser can miss entities. This measures extracted values, not transcription
WER, calibrated confidence or correctness of an entire clearance.

## Use a REDS LoRA

Keep the entire private notebook run. A non-pilot run beating the baseline
writes `best/adapter_config.json` and `best/adapter_model.safetensors`.
Copy these with their parent `settings.json` to the Mac preserving that
structure. The progress JSON alone contains no weights.

From the repository root with a configured build and an isolated training
environment (tested with torch 2.8.0, transformers 4.55.4, peft 0.17.1 and
accelerate 1.10.1), run

```sh
python cmd/atcreview/merge.py ~/Downloads/reds-lora build/ggml-reds.bin
REDS_WHISPER_MODEL="$PWD/build/ggml-reds.bin" build/ui/stars.app/Contents/MacOS/stars
```

The converter checks the notebook recipe and tensor inventory, obtains the
pinned OpenAI Turbo base, merges the query and value adapters in FP32, then
runs the pinned whisper.cpp converter. Allow space for the cached base,
temporary merged checkpoint and final FP16 file. Use HF_HUB_OFFLINE=1
with an already populated Hugging Face cache. Keep all weights private.

A synthetic rank-16, alpha-32 adapter with a nonzero B matrix entry in each
projection changed 1,280 FP16 entries in the first encoder query matrix.
The whole matrix matched the rounded reference W + 2 BA. Metal decoded the
resulting file. This tests the export path only. Compare a trained model
against stock weights on frozen validation audio before selecting it.

## Validation

Apple M3, private snapshot `5a97e9fefdcf`, 20 N90 and 15 SCT validation
clips, 299 reference words. Same 16 kHz excerpts and notebook raw scoring,
stock large-v3-turbo, English greedy decoding, no context hints. Runtime
defaults and precision differ. No test sessions were scored.

| Backend | Word errors | WER | N90 WER | SCT WER | Exact numeric clips |
| --- | ---: | ---: | ---: | ---: | ---: |
| whisper.cpp Metal | 195 | 65.2% | 58.7% | 82.7% | 2/31 |
| MLX | 193 | 64.5% | 57.8% | 82.7% | 3/31 |
| Transformers MPS FP32 | 204 | 68.2% | 58.7% | 93.8% | 3/31 |

Native median 4.22 s per isolated clip, 159 s wall time including startup,
1.79 GiB peak RSS. Short isolated clips incur repeated encoder padding.
These results cannot establish streaming latency or reliable numeric accuracy.

For private comparisons build the optional runner. Provide one signed
16-bit little-endian mono PCM file per clip (16 kHz, 0.7–30 s). The JSONL
rows contain a path, elapsed milliseconds and segment triples of start ms,
end ms and text. Join segment texts with spaces and score with the same
notebook tokenizer. The optional panel test expects a timestamped LiveATC
MP3 with speech between 05:36 and 06:00 in the file.

```sh
cmake --build build --target stt_check stars_ui_tests
build/stt/stt_check build/ggml-reds.bin private-clips/*.pcm >build/captions.jsonl
REDS_TEST_MP3="/path/to/recording-Dec-20-2026-1500Z.mp3" \
REDS_WHISPER_MODEL="$PWD/build/ggml-reds.bin" \
  build/ui/stars_ui_tests -platform offscreen atcTranscription
```

## Experimental decoding with context

Both the panel and `stt_check` use the same C++ context, phrase generation,
decoder and hint matcher. Boosting is off by default. For example, launch
a local build with the merged model and a continuation boost of 1.2.

```sh
REDS_WHISPER_MODEL="$PWD/build/ggml-reds.bin" REDS_WHISPER_BOOST=1.2 ./build.sh
```

- `REDS_WHISPER_BOOST` adds 0–2 to matching continuation logits. Cues such
  as “direct” and “runway” receive no boost themselves. Only the longest
  matching suffix contributes. A token receives at most one boost per step.
- `REDS_WHISPER_OPENER` optionally adds 0–0.3 to first tokens of active
  airline names at a segment boundary. Leave it at zero to require a cue.
- Each job captures the recording window in UTC, including splice and audio
  advance corrections. The panel copies available radar and ADS-B identities
  within 30 seconds of the window midpoint. Prefetch can have limited traffic
  coverage. Conflicting plan and broadcast identities are excluded from bias.
- Airport-specific candidates use CIFP approach runway identifiers, procedure
  fixes before the missed approach and the local STARS `feeds.jsonl` catalogue.
  These are published possibilities. They do not establish runway use, the
  actual sector frequency or an issued clearance. A missing source contributes
  no candidates. The “Possible” line remains a separate interpretation.
- Boosted probabilities include the effect of the prior. They cannot establish
  that an entity was spoken. Neither the captions nor the hints affect tracks.

### Paired local evaluation

Use a non-pilot snapshot with the corresponding local review recordings.
The exporter verifies the snapshot and clip hashes, and queries the offline
traffic reader with times and site metadata only. It uses cached ADS-B by
default. Supply `--tais DIR` to include a local TAIS archive. Keep the output
private, including the candidate lists and paired transcripts.

```sh
cmake --build build --target stt_check atc_context stt_booster_tests
ctest --test-dir build -R '^stt_booster$' --output-on-failure
# Set SNAPSHOT to the exact whisper-<sha256>.zip and MODEL to a GGML file.
python3 cmd/atcreview/benchmark.py "$SNAPSHOT" build/validation
for strength in 0 1.2; do
  REDS_WHISPER_BOOST=$strength REDS_WHISPER_OPENER=0 \
    build/stt/stt_check "$MODEL" build/validation/*.pcm >"build/run-$strength.jsonl"
done
python3 cmd/atcreview/benchmark.py "$SNAPSHOT" build/run-0.jsonl \
  --compare build/run-1.2.jsonl
```

When either boost variable is set, even to zero, the runner requires a
matching JSON context file beside each PCM. Otherwise it accepts plain PCM
as before. Each segment has a corresponding diagnostics entry containing raw
text, no-speech probability, hint and text tokens with IDs, probabilities,
log probabilities and approximate clip-relative milliseconds. Negative times
mean unavailable. The UI holds these records only in its rolling window cache.

Comparison reports raw WER using the notebook tokenizer, strict numeric
matches and changed clips. Possible phantom insertions are newly matched
whole candidate phrases absent from the normalized reference. Review changed
rows manually too. Partial callsigns, alternate spellings and values without
a cue can escape this metric. Isolated validation clips and cached traffic
are a different workload from rolling playback windows.

To compare a local audio model with this baseline, see the
[offline multimodal benchmark](../cmd/atcreview/multimodal.md). This uses
a separate llama-server process during evaluation only.

### Initial validation

On snapshot `5a97e9fefdcf`, the merged epoch 2 Turbo adapter was evaluated
with cached ADS-B and the local frequency catalogue on 20 N90 and 15 SCT
clips. No local TAIS archive was supplied. The following settings produced
identical segment text and boundaries.

| Continuation | Airline opener | Clips with a token probability shift above 0.00001 | Word errors | New unmatched phrases |
| ---: | ---: | ---: | ---: | ---: |
| 0 | 0 | 0 | 180/299 | — |
| 1.2 | 0 | 16 | 180/299 | 0 |
| 1.2 | 0.3 | 35 | 180/299 | 0 |

All three runs matched 4 of 26 distinct reference candidate phrases counted
per clip and 2 of 31 strict numeric sequences. No change in text means these
runs provide little evidence about false insertions when a boost does change
a decision. Both boosts remain disabled by default.

### Uncertain captions

REDS keeps the decoder output intact for evaluation. During playback it
displays `[unintelligible]` for words with a token probability below 0.05.
The threshold doubles for numbers and parsed callsign, fix and runway
spans. A spoken frequency is masked as a unit. The display suppresses
suggestions and field tooltips for partially masked segments so they do
not reveal the withheld guess. A segment with no recognized words, missing
or unaligned token evidence, or no-speech probability above 0.6 gets a
single marker. Gaps without a decoder segment stay empty.

These cutoffs are experimental. A confident transcription can still be
wrong. See the [coverage sweep](../cmd/atcreview/multimodal.md#coverage-sweep)
for measuring this trade-off before changing the defaults.

## FAA phraseology

The interpreter uses selected templates from
[FAA JO 7110.65CC](https://www.faa.gov/documentLibrary/media/Order/7110.65CC_Basic_dtd_12-24-26.pdf)
(2-1-17, 4-5-7, 4-8-1, 5-2-1, 5-3-3, 5-6-2 and 5-7-2).
It distinguishes relative turns and speed changes from assigned headings and
speeds. A plain “at” needs a preceding crossing fix to introduce an altitude.
An instruction to intercept a runway localizer identifies the runway without
implying approach clearance.

The [Pilot/Controller Glossary](https://www.faa.gov/air_traffic/publications/media/PCG_Basic_dtd_12-24-26.pdf)
informs a small set of exact aliases such as “instrument landing system” and
“I L S”. The parser retains source offsets and leaves masked words unresolved.
Neither publication is loaded at runtime or sent to a recognizer.

### Coordination fixes and conflicting callsigns

The receiver airport may differ from the aircraft destination. The interpreter
also checks the facility's CRC coordination fixes against the navigation
database. It can suggest a unique sound-alike in phrases such as “and Gwennie,
maintain 11000” without inserting the suggestion into the audio transcript.

With traffic available, the post-processor can replace a leading callsign
that has no matching track. A single broadcast must match the full flight
number (at least three digits) or restore one repeated leading digit, as in
“United 81” to “BigStripe 881” when JSX881 is the only matching broadcast.
Competing suffixes and conflicting plan identities block replacement.
The caption marks the radar correction and preserves masked words. Incomplete
coverage and incorrectly decoded numbers can still produce wrong assignments.

Window score JSON keeps the decoder output in `text`, the corrected caption
in `display`, and the two sets of parsed fields in `literal` and `context`.
Only contextual callsign scores include the correction. Acoustic WER and
numeric metrics still use the original words. Human references are never
corrected. Inferred callsigns do not select a route or change radar tracks.

Approach and departure greetings are checked against the facility’s adapted
radio names. An unfamiliar self-identification prompts a review notice.
Handoffs can refer to other facilities. These checks leave the transcript
and the scored literal fields unchanged.

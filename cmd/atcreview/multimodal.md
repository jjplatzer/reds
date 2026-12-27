# Local ATC audio comparison

Run from the repository root with Python 3.11+, zstd, and the native
`atc_context` and `stt_check` targets built. Use one frozen, non-pilot
snapshot. Keep recordings, radar, drafts, model weights, server logs and
per-clip results private. All example output lives under ignored `build/`.

Use the [paired local evaluation](../../stt/README.md#paired-local-evaluation)
instructions to produce `build/validation/` and `build/run-0.jsonl`. Only
the strength-zero run is needed. Keep `SNAPSHOT` set to the same file.

## Run one audio model at a time

Use an audio-capable llama-server with its matching GGUF projector. Tested
with llama.cpp b13368, Qwen3-ASR-1.7B Q8_0 and Gemma 4 E4B-it Q4_0, both
with Q8_0 projectors. For Qwen include `Qwen3-ASR` in the alias so the
runner places the hints in the system message. Start a dedicated server
with one model and no other clients.

```sh
llama-server -m "$MODEL" --mmproj "$PROJECTOR" --alias "$NAME" \
    --host 127.0.0.1 --port 18765 -c 4096 -np 1 --reasoning off
```

In a second terminal, set `NAME` to the same model name.

```sh
python3 cmd/atcreview/multimodal.py "$SNAPSHOT" build/run-0.jsonl \
    build/validation "build/$NAME"
python3 cmd/atcreview/audio_score.py "$SNAPSHOT" build/run-0.jsonl \
    "build/$NAME"/*.jsonl > "build/$NAME-scores.jsonl"
```

By default Qwen runs audio and bare, and Gemma runs audio and draft.
Radar prompts and decoys are explicit experimental controls only.
Each variant writes a new file. Use a fresh directory for a new run or
`--variants` to run a subset. Stop the server before switching models.
The client only connects to loopback, ignores proxy settings and refuses
redirects. Review labels are excluded from model inputs.

| Variant | Inputs |
| --- | --- |
| audio | Audio and short ATC prompt |
| context | Audio, prompt, nearby callsigns, runways, frequencies and fixes |
| draft | Audio, prompt and saved Whisper text |
| both | Audio, prompt, context and draft |
| decoy | Same as context with shifted flight numbers absent from the candidate list |
| english | Qwen with only the word English in the system message |
| qwen-draft | Gemma with audio and a matched Qwen audio-only draft |
| bare | Qwen only, audio with empty system message |
| short | Optional Gemma control, audio before a one-line instruction |
| text-draft | Optional Gemma control, draft without audio or radar hints |
| text | Gemma only, draft and context without audio |

The default shortlist contains 20 airline callsigns ordered by approximate
distance to the recording airport. Use `--limit 10` or `--limit 30` to vary
it. Airport proximity is a heuristic for sector relevance. The other
lists use bounded prefixes of the native candidate order. Each request is
independent and contains no previous or future transcripts.

## Read the scores

The first JSON line reports Whisper. Each subsequent line describes one
complete variant. Strict WER and exact digit-bearing token sequences use
the boost benchmark tokenizer. Normalized scores apply the existing ATC
normalizer to both sides first. Empty and length-limited responses count.
Coverage counts clips with a whole normalized callsign phrase in the
reference and in the top 10, 20, 30 or full list.

`suspect_clips` counts clips containing candidate phrases absent from the
reference. `suspect_prompt_calls` narrows this to callsigns actually shown.
`unmatched_literal_calls` also screens parsed callsigns outside the list.
Inspect the reported phrases manually. This screen can miss invented
values outside the list and flag aliases or labeling mistakes.
Field counts use automatically parsed reference values. The native parser
runs once on literal text and once with radar evidence. New runs retain token log probabilities for the coverage sweep.
No word timestamps are inferred.

`rtf` is total request seconds divided by total audio seconds. Values below
one are faster than playback. Timings exclude server startup, context
preparation, and generating any Whisper drafts. The saved Whisper timings
come from stt_check and may include initialization.

## Coverage sweep

With the Qwen server running, capture the audio-only inputs. Switch to
Gemma for the second command. The remaining commands run offline with
the rebuilt stt_check. Use a fresh output directory for each experiment.

```sh
python3 cmd/atcreview/multimodal.py "$SNAPSHOT" build/run-0.jsonl \
    build/validation build/qwen --variants audio english
python3 cmd/atcreview/multimodal.py "$SNAPSHOT" build/run-0.jsonl \
    build/validation build/gemma --variants qwen-draft \
    --qwen-draft build/qwen/audio.jsonl
python3 cmd/atcreview/abstention.py "$SNAPSHOT" build/run-0.jsonl
python3 cmd/atcreview/abstention.py "$SNAPSHOT" build/run-0.jsonl \
    --trial build/gemma/qwen-draft.jsonl --qwen-draft build/qwen/audio.jsonl
```

This prints private captions followed by totals for the raw run and five
thresholds. `covered_wer` excludes clips with any abstention. Always report
`coverage` alongside it. `wer` removes the marker but still charges for
missing words across the whole split. `value_precision` compares normalized
digit-bearing values as multisets per clip. It ignores order and field type,
so it can overstate accuracy. Report emitted and unmatched counts as well.
Undefined ratios are null.

The offline trial gate also rejects truncated responses, empty output and
known prompt echoes in either stage. This catches some confident errors
but cannot identify arbitrary invented speech. Raw predictions remain
available for comparison. Runs created before log probability capture
can still use audio_score.py but need fresh inference for this sweep.

Use `normalized_wer` for comparisons across models that spell numbers
differently. Both sides use the same ATC normalizer. Each visible span
is normalized separately so digits cannot merge across an abstention.
`normalized_covered_wer` uses only complete clips. Different thresholds
may retain different clips, so compare coverage and whole-set scores too.
`normalized_numeric_exact` counts exact digit-bearing token sequences
among `normalized_numeric_clips` reference clips.

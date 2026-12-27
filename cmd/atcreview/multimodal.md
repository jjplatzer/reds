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
runs once on literal text and once with radar evidence. The audio model
supplies no token probabilities or timestamps.

`rtf` is total request seconds divided by total audio seconds. Values below
one are faster than playback. Timings exclude server startup, context
preparation, and generating any Whisper drafts. The saved Whisper timings
come from stt_check and may include initialization.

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

The optional “Possible” line leaves recognized words intact. It uses FAA
operator names, the pane's recent active tracks and cached ADS-B identities.
A number alone requires a unique broadcast match among available tracks.
Incomplete coverage can hide competing aircraft. Fix suggestions use a
limited spelling comparison after directional cues, local procedure legs,
runway and, for explicit matched callsigns, relative aircraft geometry.
Shared receivers with multiple airports omit fix suggestions. These are
experimental hints. The desktop does not yet reproduce offline readback
pairing, full numeric normalization or clearance extraction. No hint acts
on a track.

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

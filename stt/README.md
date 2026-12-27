# Local ATC transcription

Open **ATC Communications**, load a recording, then select **Transcribe**.
Playback works independently of transcription. Audio and radar data stay on
the device during inference.

## Model setup

Use the trusted Qwen3-ASR 1.7B radio model with the Stage 2 LoRA weights
merged before GGUF conversion. The model and its matching audio projector
are distributed separately from the application. No adapter file or local
server is required.

Place both files in the application's `stt` folder, under
`~/Library/Application Support/STARS/` on macOS.

- `qwen3-asr-radio-stage2-Q8_0.gguf`
- `mmproj-qwen3-asr-radio-stage2-Q8_0.gguf`

Alternatively, select the main GGUF when prompted or set `REDS_QWEN_MODEL`
to its absolute path. The projector must be in the same directory with
`mmproj-` prepended to the model filename.

## Reading captions

Captions follow detected speech intervals. The initial pass uses up to 250 ms
of extra audio on each side, bounded by neighboring intervals. A confidence
threshold of 0.2 (0.4 for interpreted values) masks uncertain spans with `[unintelligible]`.

For a flagged climb or descent, the decoder can retry with 500 and 750 ms
of padding, stopping at neighboring transmissions. If two distinct retries
agree on a plausible altitude, the caption shows that alternative separately.
Check the audio to resolve the discrepancy.

The decoder receives no radar or facility lists. Post-processing can correct
a leading callsign using the current radar snapshot and spoken operator names.
A clipped operator can yield several radar candidates without a correction. **Possible** shows
additional interpretations. These estimates can be wrong, especially on
overlapping or clipped transmissions. Check the recording before relying on
a value. Captions never change radar tracks.

## Building

CMake initializes the pinned [llama.cpp](https://github.com/ggml-org/llama.cpp)
submodule for desktop builds. To prepare it manually, run
`git submodule update --init --depth 1 -- stt/llama.cpp` from the repository
root. The application links llama.cpp and its mtmd audio library directly.

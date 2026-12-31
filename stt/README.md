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
of extra audio on each side, bounded by neighboring intervals.
The decoder keeps up to ten complete paths and ranks them using acoustic
scores, agreement on numbers and instructions, phrase patterns and local
evidence. The ranker only considers paths within 2.5 length-adjusted log
score units of the acoustic winner. Transcribe pauses playback and prepares
the entire loaded recording, starting at the playhead. Wait for **Recording
ready** and tap Shift to play. Completed captions stay in memory with the
recording. REDS checks display corrections against radar at playback time.

The immediately preceding transmission can favor matching headings,
altitudes, speeds, runways, radar callsigns and verified frequencies.
Only unflagged fields from the confidence-masked transcript contribute.
Their influence decays with a ten-second time constant and expires after
20 seconds. Missing or overlapping transmissions break the chain.

When two sentences share one audio window, REDS can time the reply
separately if the same spoken callsign opens the first sentence and closes
the second, and one pause separates two distinct pitch ranges. Pitch only
helps time the captions. It cannot identify an operator or a controller.

The display normalizes phrases such as “descent to maintain 2000” to
“descend and maintain 2000”. For a speed discretion instruction and reply
with matching spoken callsigns, REDS can infer “at our discretion” in the
reply and marks it as an inferred readback. The original decode is retained.

For a matching arrival, an explicit TAIS runway takes priority. Otherwise
the assigned leader direction and the profile's ATPA rules can support a
unique runway within each runway number, even outside the ATPA volume.
The runway must survive the confidence gate in the candidate itself.

The caption masks uncertain spans with `[unintelligible]`. Minimum token
probabilities are 0.15 for ordinary words, 0.4 for callsigns, runways and
fixes, 0.6 for frequencies and squawks, and 0.5 for other numeric values.

Numeric captions require agreement at normal speed and at least two of
0.95×, 0.90× and 0.85×. The slower passes use pitch-preserving overlap-add
and the same beam search. REDS skips unnecessary passes once the result is
decided. This increases latency and can withhold correct values. All speeds
can repeat the same error. Masked values stay out of readback memory.

For a flagged climb or descent, the decoder can retry with 500 and 750 ms
of padding, stopping at neighboring transmissions. If two distinct retries
agree on a plausible altitude, the caption shows that alternative separately.
Check the audio to resolve the discrepancy.

In US airspace, REDS flags flight levels below FL180. A suspect low level
or decimal before a maintained altitude can trigger a 750 ms retry. REDS
suggests a heading only if the retry explicitly says heading and agrees on
both the three digits and the maintained altitude.

Fix spelling depends on a cue such as “direct”, “cross” or “over”, or a phrase such
as “at … maintain”. REDS checks local CIFP procedure legs and the facility's
CIFP-verified coordination fixes. An explicit runway narrows the search to
matching approaches. Only a unique close spelling changes the displayed
name. For example, “over Cameron” can become “over CAMRN” near JFK when
the local identifier omits interior vowels. Weaker matches remain
suggestions. Masked names stay masked.

The decoder receives no radar or facility lists. Post-processing can correct
a leading callsign using the current radar snapshot and spoken operator names.
When the recording has mapped frequencies, REDS considers all matching CRC
positions together. Otherwise it uses the selected scope position. A unique
current owner can supply an inferred operator for a leading flight number.
Pending handoffs and the former owner for 20 seconds after acceptance can
block an ambiguous match. Ownership does not prove which radio a pilot uses.
A handoff can favor an existing beam with a matching contact frequency or
an incoming check-in. It never supplies missing audio.

For the first reply to a check-in, REDS compares the facility name the
pilot used with the CRC radio names for the channel. If the same callsign
opens the next transmission within ten seconds, a close decoding alternative
at any tested speed can support a station name in place of “need to” before
a command. The alternative must agree on the callsign, wake suffix and
clearance. The display marks this as **inferred facility** and keeps the
original numbers. The pilot and controller can use different forms of the
same radio name, such as “Boston Approach” and “Boston”. REDS uses the
short form when only one side includes the role. A masked phrase stays masked.

**Possible** shows
additional interpretations. These estimates can be wrong, especially on
overlapping or clipped transmissions. Check the recording before relying on
a value. Captions never change radar tracks.

## Building

CMake initializes the pinned [llama.cpp](https://github.com/ggml-org/llama.cpp)
submodule for desktop builds. To prepare it manually, run
`git submodule update --init --depth 1 -- stt/llama.cpp` from the repository
root. The application links llama.cpp and its mtmd audio library directly.

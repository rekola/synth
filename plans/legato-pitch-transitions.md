# Reliable legato and instrument-specific pitch transitions

**Status:** revised after independent review (request changes, addressed below). The plan and its implementation share one pull request; the reproducing tests are in, the fixes are not yet.
**Review baseline:** main `81ecc5d`; initial inspection at `663ccf62`. Recheck current main before each phase.

## Goal

Intelligent chord entry should sound like continuous instrumental performance: overlapping keys retarget a held note or chord, releasing the newest key returns to the preceding held key, and the final chord reaches its corrected pitches. Live monitoring, preview, step entry and recorded playback must implement the same intent. Preserve existing chord/register rules, ordinary strikes, and the manually authored tracker pitch effects.

Keep three distinct layers:

1. Harmony/voice assignment selects target pitches and continuing/starting/ending slots.
2. Instrument articulation selects the automatic transition to apply to those slots.
3. The audio thread owns the instantaneous pitch and renders the transition to the corrected target.

## 1. Diagnosis and review evidence

The reviewing agent produced these failing regression tests against main `81ecc5d` (the first is in `tests/ChordEntryTests.cpp`, the others in `tests/LegatoTests.cpp`; each fails until its fix is in):

| Failure | Test |
| --- | --- |
| A late hammer in a row stops short | `a_hammer_recorded_late_in_a_row_reaches_its_note` |
| A new note with the original identity of a glided voice in another column cuts it | `a_note_struck_where_a_glided_voice_began_does_not_cut_it` |
| A glide that lands mid-chunk is stretched to the end of the chunk | `a_glide_lands_when_its_rate_says_inside_a_longer_block` |
| A glide on a backend that cannot bend leaves the old pitch sounding | `a_glide_on_an_instrument_that_cannot_bend_strikes_the_note` |
| A glide following OFF bends a release tail instead of striking | `a_glide_after_the_note_was_let_go_strikes_the_note` |

Confirmed by code inspection/arithmetic:

- `Hammer.h` computes a shared rate in sixteenths of an EDO step/row to arrive in 0.35 rows. FE caps it at 15.875 steps/row. The cap binds above 5.556 steps. In 53-EDO, an octave takes 3.34 rows instead of 0.35: 417 ms rather than 43.75 ms at 120 BPM. Even a two-semitone move can exceed this cap in 53-EDO, unlike 12/24/31-EDO. The shared speed also makes shorter voices land earlier; intentional for rate-based portamento, but not necessary for a coordinated section.
- The previous plan missed the delayed first row. `hammer::landingRows()` assumes the first row is available in full. Example from the reviewer: C→F in 53-EDO (22 steps), pressed 90% through its row, covers only about 17.4 steps before generated G00 rows run out, leaving nearly 100 cents of error. G00 may also replace a live glide's 64-row lifetime, potentially freezing live sound short. Reproduce both paths; the latter is an inspection hypothesis.
- Rate calculation and assignment see nominal EDO steps, whereas the target contains JI correction. A zero-step change gets code 1: a 49-cent same-step change (9/5→7/4 in 12-EDO) would take about eight rows live, while step entry writes one. The review found four same-step degree pairs per otonal/utonal scale in 12-EDO. Interrupted transitions also make the last requested pitch a poor estimate of the actual start of the audible movement.
- `ChordPlayer::glideNote()` records a hammered group note as a new strike in a take. The step editor writes Gxx and G00 rows, including extra cursor steps. These routes disagree with live/preview.
- `InstrumentTrackState` chooses an active voice (which can be releasing) with a separate column-level pitch anchor, applies the column rate to active voices rather than only the owned held voice, and uses the original note value for subsequent duplicate-note retriggers. A delayed/waiting voice's glide can already advance before it first sounds. Move the relevant state to the voice; a second generation/ownership framework is not necessary.
- `InstrumentVoice` clamps the chunk endpoint to the target, but interpolates over the whole render chunk. The renderer must split at arrival. `jumpPitchGlide()` itself is not a demonstrated bug: both callers advance before render, refreshing cached ratios.
- `docs/known_bugs.md` incorrectly claims the Additive glide target starts a new voice. It does not; the current pitch is held. Correct that documentation and make the fallback real.

**Withdrawn hypotheses.** The review found no initially short target-capacity problem for Tenor/Alto: across the four tunings, their unshifted key entries have a stable four/five slots, even for lone notes; shifted bass resizes. Soprano/non-group widths were not checked. Likewise no generated chord in those checks contains two distinct ratios on the same step, so the existing within-chord lookup by value is valid there. Preserve the existing harmony/voicing, closing notes, Bass/Tenor/Alto semantics, voice-leading/parallel choice and 40 ms release-together behavior; test unexamined cases but change them only on a demonstrated failure. Do not redesign chord capacity, ratio identity or voicings speculatively.

No original user performance has yet been reproduced or listened to. The reviewer evidence establishes specific failures, not that every audible problem is diagnosed.

## 2. Decisions from review

### Voice behavior and compatibility

- OFF ends the held voice's eligibility immediately; its existing release tail may ring at the pitch at release. A later glide with no held voice strikes normally, not a released tail. Apply this correction to existing Gxx as well as future YGxx. This is an intentional fix to existing erroneous playback, not a change to the G rate/00 memory/FF/row-gating semantics. Document it.
- A backend that cannot bend must strike the target instead of pretending to have glided. The voice itself reports whether it supports continuous pitch, including wrapper/composite handling; no instrument-family lookup table for capability. Verify SF2 and Oscillator, and the Additive fallback. Do not redesign Additive/Noise synthesis here.
- Keep pitch transition state and base/target bookkeeping with the actual voice, and mark released voices as ineligible. Update the voice's **logical** note identity when retargeted so striking its former pitch in a different column does not cut it. Preserve initial sample-selection identity and intentional ordinary duplicate-note retrigger/SF2 exclusive-class behavior where needed. No separate generation system.
- Handle waiting owned notes deliberately: a retarget before their delayed attack must not cause the voice to start partway through an inaudible glide. Review whether rescheduling/replacing a waiting note or setting its initial target is simplest; OFF/cancel before start must prevent a phantom attack.
- Real stop/seek/clip replacement clears displaced pattern voice transition state and legacy command memory according to existing playback ownership. A live held note's new duration glide continues through an unrelated transport jump or edit cursor movement; releasing the key or stopping live voices does end it. Test and document this distinction. Do not invent pattern pre-roll at seek.

### First implementation: duration only

Implement fixed-duration movement and a strike fallback first. Duration zero covers instant legato; no separate instant mechanism. Fixed duration means that all moving notes receiving the same duration, event time and target chord land together; unchanged corrected common tones remain stationary. This fixes the trombone-section use case and is suitable for sustained synth voices (Choir Aahs/Oohs) where restarting the vowel/envelope would be undesirable.

Initially use a code default around 45 ms (approximately 0.35 rows at 120 BPM); final value is a listening decision. Use wall-clock durations in the command. A tempo-related automatic default can be resolved once at the gesture using the playing tempo, or song tempo when stopped. All members of a batch use the same time basis. Recording then stores the resolved duration; a later tempo edit need not rescale that physical movement. Do not introduce multiple time bases in the pattern language in the first implementation.

Keep the instrument-owned articulation profile architecture, initially with a minimal code-defined default and voice capability fallback. No user-facing settings dialog, new instrument attributes or persistence/undo plumbing. Later, implement code-defined fixed-speed motion and optionally asymmetric hammer-off/return defaults, guided by listening. Fretted-string hammer-on has audible bend speed as the string is pushed down toward the fret; it should not be treated as an arbitrary smoothing ramp or assumed instant. A pull-off may be fast or separately tuned. Slide guitar also benefits from speed; sustained vocal/choir and trombone sections from coordinated arrival. This is a useful articulation approximation, not a physical string, brass, vocal or formant-preserving synthesizer. Avoid hardcoded name checks in chord player; resolve a code profile at the existing instrument definition/library boundary, also used by preview. No profile mutation of shared backend instances.

### New per-note command and recording limit

Existing Gxx, local Gxx, G00, GFF and U/D/H are preserved. No migration of old G patterns.

- Add **only per-note YGxx** for the first new pattern effect: specified wall-clock glide duration, with YG00 instant and positive codes using 0.5 ms × 2^((xx−1)/20), rounded to the closest code logarithmically (YG01 0.5 ms, YG83 about 45.25 ms, YGFF about 3.33 s). The actual pitch speed is the corrected pitch distance divided by that duration. Only note-on cells may store YGxx. Setting it on an empty/OFF/aftertouch/lost/lacuna cell is disallowed, and changing a note-on to any of those forms clears the transition. A malformed imported transition without a note is ignored. Without an eligible bend-capable voice it strikes normally. **YG00 is instant legato, not effect memory:** unlike G00, it never repeats a previous rate. A nonzero YGxx runs automatically across rows until exact arrival, without any further commands; a new target interrupts from the actual current pitch. The target holds after arrival. Note velocity does not change the specified duration or pitch trajectory. A normal strike fallback retains ordinary note velocity; a continuing voice does not receive an attack merely because a different velocity is present. **Heritage:** Little Sound DJ's Lxx (duration-based slide) is the precedent; see its [v9.2.6 manual §4.10](https://www.littlesounddj.com/lsd/latest/documentation/LSDj_9_2_6.pdf#page=49). Use synth's reserved Y namespace and the familiar G (glide) mnemonic because 0Lxx is track level and YLxx is already azimuth slide left. Jxy is traditionally arpeggio in S3M/IT, so do not allocate J for this feature. Use the complete four-character YGxx in the independent per-note transition field rather than pretending it is the existing three-character local 0-device FX.
- YGxx is a separate optional per-note transition field because the existing three-character FX slot stores JI correction. Do **not** add row-wide YGxx or a separate fixed-speed command. This avoids applying an unrelated glide to a strike in another note column. An explicit YGxx is the transition intent for that note; resolve conflict with existing row/local G/H commands once and test the precedence. Document interaction with independent U/D, song offset and vibrato. Preserve authored tuning correction in the existing FX field, including +00 and coarse correction; target is the represented corrected pitch. Do not duplicate pitch/correction data.
- Older versions ignoring the new optional attribute will strike the note as usual; verify actual old-reader behavior. New reader treats absent field as no transition. Make it actually editable/visible in the note inspector/editor without a permanent extra grid column if feasible. No general new effect-chain model.
- Audit serialization (notably `Song.cpp` load/save), `PatternView` properties, `PlaybackContent` hash, `convertNoteTuning()`, `Note::clear()` / `hasContent()`, copying/block operations, transposing, JI apply/clear, quantize/humanize, editing and undo. Validate command round trip, note content equality and that edits invalidate the playback snapshot.
- Preserve the existing pattern resolution: one note cell per column per row, with sub-row delay. **Last target wins** when there are multiple target events for a cell. If an overwritten cell was a strike, the final target remains a strike so there is no orphan glide. If OFF would erase a same-row note-on, preserve the note-on as current recorder behavior; document that a same-row short note/return cannot be captured exactly and verify the existing note termination/clip boundary behavior. Raw recording preserves the final representable sub-row delay; quantized recording aligns intentionally. No multi-event cell extension, fake extra voice columns or claim of exact live fidelity below row resolution.
- Resolve and encode the automatic duration once before dispatch/write. Keep the same represented duration and corrected target for listening and recording. Fine JI correction has 1/16-cent resolution and coarse 1-cent; distinguish exact encoded pitch and live ratio precision, if different.
- Automatic articulation is initially velocity-independent. A future velocity-sensitive code profile could choose a duration/speed from the input velocity (e.g. a faster guitar bend from a harder hammer-on), but the recorder still stores the resolved YGxx duration, and manual YGxx playback does not consult velocity to determine pitch movement. No user-facing settings or additional effect needed.
- YGxx is the only new command. For a speed-based code profile, ChordPlayer estimates the pitch already reached using its previously dispatched start, target, resolved duration and elapsed gesture time (or the authored timeline for step entry). Compute duration as corrected pitch distance / predefined speed (cents/second, or cents/beat resolved at the playing tempo). Quantize once and send/write that same YGxx value. A slightly inaccurate estimate affects the **duration**, not destination: the audio engine always starts its trajectory at the actual current pitch and lands at the corrected target. This does not require an audio-thread feedback round trip, a second command, or UI state as the audio authority. Test rapid interruption and bound/measure rate deviations; avoid claiming an exact rate when timing/encoding is approximate.
- **Encoding decision:** adopt the logarithmic mapping above before serialization. 5 ms linear steps were rejected. At 10,000 cents/s a semitone takes 10 ms (YG02), with adjacent codes 5/15 ms; moves shorter than 2.5 ms round to instant, and an octave slower than about 940 cents/s exceeds the 1275 ms limit. The chosen mapping has about 3.53% adjacent steps and at most about 1.75% relative rounding error within the supported range; positive requests below the minimum clamp to the minimum rather than becoming instant. Listening remains necessary to tune the instrument profiles. Use the same mapping in live and playback. Traditional manually authored rate glides and deliberately longer row-gated motion remain available through Gxx.

## 3. Implementation sequence (each phase reviewable)

### 1 — Correct the engine, no format change

First reproduce the review's four engine failures with deterministic tests; their tests are in `tests/LegatoTests.cpp`; add further regression coverage. Keep the existing manual Gxx language.

- Move pitch-glide state/anchor and effective held/released tracking to the actual voice in `InstrumentTrackState`, `InstrumentVoice` and `VoiceState`. Only bend the eligible held voice, freeze released voice motion, and use current logical target identity for future note matching. Distinguish original sample/note-on metadata where still required.
- Add a voice-owned supports-pitch-glide contract and honest note-on fallback (also in preview). Verify wrapper/composite forwarding. Correct the misleading Additive known-bug entry.
- Compute the exact landing frame for the legacy rate and split render chunks accordingly, including a chunk longer than the remaining glide.
- Preserve G00, GFF, row-gated rate, existing pitch/overtones offsets, pressure and exclusive-class semantics. Target pitch includes original/source and destination JI detune correctly. Audit waiting/staggered starts, and add tests.
- This is a narrowly scoped correctness phase: no pattern-format change, chord planner change or instrument profiles.

### 2 — Fixed-duration live and preview hammers

- Reuse `dsp::ValueRamp` where suitable: capture the actual instantaneous offset and ramp from it to the corrected destination over N sample frames. Interrupt with a new target from the current value; clamp exactly and split at landing. Use the same primitive for live and preview, no 64-row expiry, no shared EDO-dependent capped rate. Instant is duration zero. Avoid alternate rendering implementations.
- Carry typed duration/target in playback control, using `ChordPlayer::Together` and existing batch scheduling so voices across children/workers start on the same event sample. Maintain separate pitch glide, U/D, vibrato and song offsets.
- Preserve live voice ownership through transport jumps. Keep legacy pattern voice reset behavior. Determine how old G00 can alter a live note; new duration state must not be overwritten by unrelated legacy row continuation.
- Share the mostly duplicated hammer move planning of `ChordPlayer::hammerTo()` and `PatternEditor::hammerTo()`, separating side effects. Leave harmony intact; retain symbolic assignment, but calculate audio motion from the actual corrected current pitch. Avoid speculative allocation changes. Test rapid hammer-on/off and simultaneous release, same-step ratio changes, common tones, Shift/bass, and different chord types. Replace tests that assert automatic rate caps or G00 behavior at the point where their call sites migrate; keep legacy manual G tests.
- During the intermediate phases, document any temporary disparity between audition and recorded/step playback until phase 3/4; do not claim the feature fully fixed yet.

### 3 — Per-note YGxx command, step entry and pattern transport recording

- First settle the duration encoding using the short/long-bend cases in §2. Add the minimal note-on-only XML/model/editor representation from §2; decode the same duration primitive in pattern scheduling. Delay starts the transition at its event sample, transition runs independently of remaining row length. Fix the reviewed late-row repro and same-step corrected target. Test YGxx + JI, YG00 instant with no memory even after a long prior glide, reject/clear non-note-on transitions and ignore malformed input, unchanged duration at different note velocities, delays, mixed strike/glide columns, uninterrupted multi-row motion without continuation commands, stop/seek, conflict precedence, save/load, editing and snapshot hash/invalidation.
- Write one target YGxx command for step-entered hammer and transport-owned pattern entry, without generated G00 rows or artificial extra cursor steps. Match monitored live duration to the written command. Remove old rate/landing helpers only once no automatic paths require them; replace obsolete `HammerTests` and `ChordEntryTests` expectations while retaining manual G regressions.
- Implement/verify last-target collision rule without adding multi-event pattern storage. Test raw and quantized writes, including strike overwritten by a transition and OFF in same row.

### 4 — Group takes store YGxx

- `Controller::recordTakeNote()/writeTakeNote()` accept a note/transition intent and one captured take clock for a chord batch. Route through existing group-child mapping and written columns. Continuing voices record YGxx, new targets record strikes, removed notes record OFF. Use existing clip creation, arming, monitoring, trimming, undo and persistence conventions.
- Apply same-row collision policy and explicit tuning correction. Compare live and replay for representable timelines: attack count, note count, corrected pitch, duration and landing frame; document expected row/delay and JI quantization. No misleading claims about exact same-row sub-events.
- At this point the trombone/choir problem must be fixed through live + recorded + manual pathways before adding extra articulation choices.

### 5 — Fixed speed and code-only instrument defaults

- After listening to phase 4, implement code-defined instrument profiles that derive a YGxx duration either directly or from pitch distance and predefined speed. Validate actual-pitch retargeting and resolved-duration recording for interrupted and uninterrupted bends. No new pattern command or row-gated continuation. Resolve the same policy for both gestures unless a code-only hammer-off override is justified. Tempo-linked defaults, if used, resolve to the explicit recorded wall-clock parameter.
- Guitar hammer-on/slide tests should compare audible speeds over different intervals; trombone and Aahs/Oohs should reach together with no unwanted attack. Piano and unsupported instruments strike normally. Tune defaults by ear, not universal assumptions about an instrument family. No new profile editor/persistence or physical synthesis overhaul.

## 4. Acceptance criteria and evidence

Automated tests: add the review's five failing cases (before/after evidence), same-step JI transition, delayed/staggered attack, block-size independence and live versus take playback. Cover supported 12/24/31/53-EDO, fine/coarse corrections, note event at 90% of a row, duration zero, an octave and unequal intervals, an instant/rapid A→B→C retarget and A→B→A hammer-off, release/strike in different columns, release tails, common tones, child routing, supported/non-bending instruments, existing G00/GFF and U/D/H, transport jump with live held notes, seek/stop, clip loops, saved pattern/undo/redo, and tempo changes. Preserve existing Bass/Tenor/Alto/closing/Shift and parallel/voice-leading behavior (fix only proven failures).

Render pitch and measure, not just assert that an event or note cell exists:

- Three continuing notes moving 0, 100, 700 cents with identical 45 ms duration and onset: zero-distance voice stays, moving voices land together within one engine sample (subject to documented audio measurement/encoding precision). No new attack.
- Mid-chunk landing holds pitch immediately; interrupted moving modes begin at the actual current pitch; subsequent OFF cannot be bent by a new gesture.
- Use isolated oscillator and a suitable synthetic/existing SF2 fixture. Natural samples may have inherent tuning/vibrato, so compare against their own correctly tuned reference. Distinguish computed pitch trajectory from modulation.
- Test different sample rates, block sizes including larger than the glide, direct/buffered workers, no audio-thread waits or per-sample allocations. Full suite and relevant Linux/macOS/Windows CI.

Listening and real-time overhead measurement belong in PR evidence, not pass/fail unit tests. Render/listen to actual SF2 trombone and choir chord slides, then guitar speed variants in phase 5. If the original performance still fails after the measured regressions pass, obtain the specific progression/instrument and trace target chord, slot identity, start/target pitch, event/landing sample and attacks; investigate that concrete issue before claiming success.

## 5. Review disposition

Accepted: the missing late-row failure, four engine regressions, Additive documentation correction, reduced first-phase scope, per-voice state and capability, no row-wide new commands, one-cell recording policy, shared planner without speculative harmony changes, and phased duration-before-speed approach. Decisions: OFF makes the old voice ineligible even for Gxx; live duration transitions continue across unrelated transport jumps. The user approved YGxx as the sole new command; the logarithmic range is settled for the new format, while the code-only default remains provisional until tested by ear. Code-defined speed profiles and asymmetric return are deferred to phase 5, not a second command.

Implementation proceeds in this pull request, one phase after another in small commits. Preserve this document as the design record. No unrelated synthesis or harmony changes.

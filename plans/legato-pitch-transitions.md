# Reliable legato and instrument-specific pitch transitions

**Status:** Phases 1–4 merged in #792. Phase 5 instrument defaults are a follow-up; listening and tuning the provisional defaults remain open.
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

### Track-wide command and recording limit

Existing Gxx, local Gxx, G00, GFF and U/D/H are preserved. No migration of old G patterns.

- Add **only track-wide YGxx**: explicit wall-clock duration, with YG00 instant and positive codes using 0.5 ms × 2^((xx−1)/20), rounded logarithmically (YG01 0.5 ms, YG83 about 45.25 ms, YGFF about 3.33 s). A target note-on retargets the held bend-capable voice in its column; without one it strikes normally. Other already-sounding voices with no target do not start a new transition. YG00 is instant, not rate memory. Nonzero YG runs across rows until it arrives; a new target interrupts from actual pitch. Velocity does not change the duration, and a continuing voice does not receive a new attack.
- **Scope decision after implementation review:** the old optional per-note proposal is withdrawn. Notes have a three-character FX slot, usually occupied by JI; the four-character YG belongs in the existing track effect column. The tracker precedent is LSDj's duration-based Lxx; use synth's Y namespace because 0Lxx is track level and YLxx is azimuth slide left. No new note attribute, extra editor, model field or pattern format. The existing command parser, persistence, undo and hash already support four-character commands. Older readers ignore the unimplemented YG. Preserve both fine and coarse JI in note FX unchanged.
- Track-wide scope is intentional: any held voice with a target on the row glides unless its local G/H explicitly overrides YG. YG takes precedence over a legacy row-wide G/H target. A row with no note-on target starts no transition; running glides continue independently. Tests cover fresh strikes and held voice targets on the same row, delay, valid zero, command persistence, legacy G/H, and corrected pitches.
- Last target wins per note cell within the existing row resolution. An OFF never erases a same-row note-on. A same-row replacement of only strike cells does not create YG. If a track row has multiple target notes and any is a duration glide, the one YG applies to the held voices; simultaneous intentional re-strikes of held notes and different durations on that track row cannot be represented separately. Keep the row limit rather than inventing further commands.
- Automatic articulation is initially velocity-independent. A future velocity-sensitive code profile could choose a duration/speed from the input velocity (e.g. a faster guitar bend from a harder hammer-on), but the recorder still stores the resolved YGxx duration, and manual YGxx playback does not consult velocity to determine pitch movement. No user-facing settings or additional effect needed.
- YGxx is the only new command. For a speed-based code profile, ChordPlayer estimates the pitch already reached using its previously dispatched start, target, resolved duration and elapsed gesture time (or the authored timeline for step entry). Compute duration for each track as its corrected furthest pitch distance / predefined speed (one shared duration if the track has several moving voices) (cents/second, or cents/beat resolved at the playing tempo). Quantize once and send/write that same YGxx value. A slightly inaccurate estimate affects the **duration**, not destination: the audio engine always starts its trajectory at the actual current pitch and lands at the corrected target. This does not require an audio-thread feedback round trip, a second command, or UI state as the audio authority. Test rapid interruption and bound/measure rate deviations; avoid claiming an exact rate when timing/encoding is approximate.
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

### 3 — Track-wide YGxx command, step entry and pattern transport recording

- First settle the duration encoding using the short/long-bend cases in §2. Register YGxx in the existing track command parser and decode the same duration primitive in pattern scheduling. No changes to Note or its FX. Delay starts the transition at its event sample, transition runs independently of remaining row length. Fix the reviewed late-row repro and same-step corrected target. Test YGxx + JI, YG00 instant with no memory even after a long prior glide, ignore target-less and malformed commands, unchanged duration at different note velocities, delays, mixed strike/glide columns, uninterrupted multi-row motion without continuation commands, stop/seek, conflict precedence, save/load, editing and snapshot hash/invalidation.
- Write one YGxx per affected leaf track and row for step-entered hammer and transport-owned pattern entry, without generated G00 rows or artificial extra cursor steps. Match monitored live duration to the written command. Remove old rate/landing helpers only once no automatic paths require them; replace obsolete `HammerTests` and `ChordEntryTests` expectations while retaining manual G regressions.
- Implement/verify last-target collision rule without adding multi-event pattern storage. Test raw and quantized writes, including strike overwritten by a transition and OFF in same row.

### 4 — Group takes store YGxx

- `Controller::recordTakeNote()/writeTakeNote()` accept a note/transition intent and one captured take clock for a chord batch. Route through existing group-child mapping and written columns. Tracks with continuing voices record YGxx, new targets in empty columns strike, removed notes record OFF. Use existing clip creation, arming, monitoring, trimming, undo and persistence conventions.
- Apply same-row collision policy and explicit tuning correction. Compare live and replay for representable timelines: attack count, note count, corrected pitch, duration and landing frame; document expected row/delay and JI quantization. No misleading claims about exact same-row sub-events.
- At this point the trombone/choir problem must be fixed through live + recorded + manual pathways before adding extra articulation choices.

### 5 — Fixed speed and code-only instrument defaults

- After listening to phase 4, implement code-defined instrument profiles that derive a YGxx duration either directly or from pitch distance and predefined speed. Validate actual-pitch retargeting and resolved-duration recording for interrupted and uninterrupted bends. No new pattern command or row-gated continuation. Resolve the same policy for both gestures unless a code-only hammer-off override is justified. Tempo-linked defaults, if used, resolve to the explicit recorded wall-clock parameter.
- Guitar hammer-on/slide tests should compare audible speeds over different intervals; trombone and Aahs/Oohs should reach together with no unwanted attack. Piano and unsupported instruments strike normally. Tune defaults by ear, not universal assumptions about an instrument family. No new profile editor/persistence or physical synthesis overhaul.

#### Initial phase 5 implementation

The resolved SoundFont bank/program and built-in instrument definition
supply named, code-only presets (see `PitchArticulation.h`). Provisional
values:

| Profile | Value | Representative instrument |
| --- | --- | --- |
| Strike | new attack | acoustic/electric piano, organs, harp, pizzicato, percussion |
| Keyed slur | 18 ms | clarinet, oboe, flute, accordion |
| Brass/reed slur | 30 ms | trumpet (including muted), tuba, horn, saxophone |
| Coordinated glide | 45 ms | trombone, brass/strings ensembles, choir Aahs/Oohs, synth voices/pads |
| Fretted hammer | 10,000 cents/s | fretted guitar, finger/pick electric bass |
| Bowed slide | 4,000 cents/s | solo violin, viola, cello, contrabass, fiddle |
| Fretless slide | 2,400 cents/s | fretless and upright bass; example for continuous string slides |

A valved trumpet's shorter slur approximates its articulation rather than
pretending it has a trombone slide; the default is not a physical
simulation or a limit on manual portamento. Each preset is adjustable in
code. Unclassified instruments retain coordinated 45 ms. Non-GM banks and
fonts loaded without GM mapping are not classified as GM; drum bank 128
strikes. Built-in pianos (including modeled FM pianos), organ fallback
and tinkle bell explicitly choose strike at library construction; generic
synth oscillators and pads remain bend-capable. No song attribute, second
command or runtime mutation of shared instrument instances.

The one-child instrument wrapper and GenericInstrument forward the policy;
a library definition can explicitly choose a preset for a layered sound.
The voice capability check remains authoritative for all effects, including
manual YG. For a multi-layer custom instrument without an explicit code
profile, the default is coordinated 45 ms.

The shared gesture resolver estimates pitch linearly in corrected cents
using the previously dispatched, encoded duration. It selects a code
for each actual leaf's farthest-moving note, and uses that code for the
sound and the write. Step entry estimates along the authored row timeline
(at the song tempo); a running transport, group take, or preview uses
the gesture clock. A clock change starts from the previous target. These
are duration estimates, not an audio-thread pitch read; an arpeggiated
attack, buffering, swing or tempo automation and a separately timed
step audition can differ from the estimate. The audio-side exact landing
contract is unchanged. Hammer-off uses the same profile pending listening.
No acoustic/physical accuracy or ear-tuned values are claimed.

## 4. Acceptance criteria and evidence

Automated tests: add the review's five failing cases (before/after evidence), same-step JI transition, delayed/staggered attack, block-size independence and live versus take playback. Cover supported 12/24/31/53-EDO, fine/coarse corrections, note event at 90% of a row, duration zero, an octave and unequal intervals, an instant/rapid A→B→C retarget and A→B→A hammer-off, release/strike in different columns, release tails, common tones, child routing, supported/non-bending instruments, existing G00/GFF and U/D/H, transport jump with live held notes, seek/stop, clip loops, saved pattern/undo/redo, and tempo changes. Preserve existing Bass/Tenor/Alto/closing/Shift and parallel/voice-leading behavior (fix only proven failures).

Render pitch and measure, not just assert that an event or note cell exists:

- Three continuing notes moving 0, 100, 700 cents with identical 45 ms duration and onset: zero-distance voice stays, moving voices land together within one engine sample (subject to documented audio measurement/encoding precision). No new attack.
- Mid-chunk landing holds pitch immediately; interrupted moving modes begin at the actual current pitch; subsequent OFF cannot be bent by a new gesture.
- Use isolated oscillator and a suitable synthetic/existing SF2 fixture. Natural samples may have inherent tuning/vibrato, so compare against their own correctly tuned reference. Distinguish computed pitch trajectory from modulation.
- Test different sample rates, block sizes including larger than the glide, direct/buffered workers, no audio-thread waits or per-sample allocations. Full suite and relevant Linux/macOS/Windows CI.

Listening and real-time overhead measurement belong in PR evidence, not pass/fail unit tests. Render/listen to actual SF2 trombone and choir chord slides, then guitar speed variants in phase 5. If the original performance still fails after the measured regressions pass, obtain the specific progression/instrument and trace target chord, slot identity, start/target pitch, event/landing sample and attacks; investigate that concrete issue before claiming success.

## 5. Review disposition

Accepted: the missing late-row failure, four engine regressions, Additive documentation correction, reduced first-phase scope, per-voice state and capability, one-cell recording policy, shared planner without speculative harmony changes, and phased duration-before-speed approach. Decisions: OFF makes the old voice ineligible even for Gxx; live duration transitions continue across unrelated transport jumps. The user approved YGxx as the sole new command and subsequently requested track-wide scope because note FX are three characters and primarily retain JI; the logarithmic range is settled for the new format, while the code-only default remains provisional until tested by ear. Code-defined speed profiles and asymmetric return are deferred to phase 5, not a second command.

Phases 1–4 were implemented in #792; phase 5 is the follow-up #797. Preserve this document as the design record. No unrelated synthesis or harmony changes.

# Buffered track rendering

Status: implemented and on by default (`--render-threads auto`). Stage 1
(`docs/low-latency.md`) made the callback real-time safe; this moves the tracks
off it. This file describes what exists, what is left, and a design that is shelved
(realtime-ness per node of the track tree, below).

## Why

Stage 1 measured, on the heavy test song with 12 voices at a 128-frame period
(null audio, headless): mean 44 % of the period, p99 77 %, p99.9 154 %,
33 underruns in 14896 callbacks; steady-state worst callbacks 75 to 115 %. The
goal was a worst case under half the period. Separately, with the same song
under `synth_rtbench` (one block at a time, no clock), removing the send bus
takes 1.04 ms to 0.80 ms and silencing the sends 1.04 to 0.77 ms: the bus is
about a quarter, the tracks and their effects most of the rest. Moving the
tracks off the callback is where the margin is. (Measured since, `docs/low-latency.md` "Where a block's time goes": the tracks
are 97 to 98 % of the mean block, the bus `process()` 1 %, the cardioid decode
nothing, the sequencer under half a percent; the binaural decoders are still to
measure.)

## How it works now

**Tracks, FIFOs, positions.** Each top-level track is rendered into its own
`TrackFifo` (`src/playback/TrackFifo.h`) by whoever renders it, in chunks as
big as the callback's block, addressed by absolute sample position (int64; a
seek changes which song row a position means, never the position). The
callback sums what the FIFOs hold at the playhead
(`TrackState::sumChildren()`), then does what is global: solo/mute, master
sends, the send bus, the mixer's decode. A chunk carries Main plus AuxA/AuxB,
the structural-silence shape and the track's solo flag. A missing span is
silence with a 64-frame fade at its edges, and the position still advances: a
late worker costs a gap, never drift, and the callback never waits for one.
The fades are decided by the consumer: data that resumes after a read that ended
in silence fades in, and a read of a track a lead ahead (`setLookahead()`) whose
data ends with fewer than 64 frames ready behind it fades its last 64 frames out,
since the next chunk should have been there a lead early. A late chunk that is
contiguous with the one before it (the usual case, as chunks line up with blocks)
therefore fades like any other gap.

**The lead.** Tracks are rendered a *lead* `R` ahead of where they sound
(`setRenderAhead(R)`; `--render-lead`, default 2048 frames, rounded up to whole
blocks), so the song is heard `R` after the sequencer schedules it and the
first `R` frames are silent. The sequencer needs no lead of its own: the chunk
is made when the playhead is `R` before where it sounds. A track that takes
longer than a block to render has `R` to catch up before there is a gap.

**Scheduling is separate from rendering.** `SongState::renderBlock()` reads the
published content once and calls `scheduleBlock()` (rows to queued events and
timelines; no audio; the sequencer, scenes, launches, tempo stay on the audio
thread) and `renderScheduled()` (tracks, send bus, mixer, frame-offset carry).
Per top-level track there are two `RenderContext`s: the sequencer's, which only
queues (`track_contexts_`), and the renderer's own (`render_contexts_`, owned by
whoever renders the track), plus `render_context_`, the template that holds the
song-wide values. Song-wide changes (tempo, tuning, the song's pitch and its
slides, transport jumps) are recorded as `globalOp()`s that every renderer
context applies before it takes over the entries the sequencer queued
(`takeQueuedFrom()`); ops capture by value, because a worker runs them later.
`ensureContexts()` creates both contexts for every top-level track before
anything is queued.

**Timed control.** Everything the sequencer wants a track to do lands in the
track's timelines at a frame: notes, offs, stop-all, slides, glides, azimuth
ticks, sample starts and stops, global pitch slides, tempo changes
(`addBpmChange()`), and the level/position/extent commands and `Y` glides as
`TrackControl`s, applied at the exact frame by
`LeafTrackState::applyDueControls()`. A control cuts the render call after it
to `kControlRampFrames` (64), so the voices' level ramp is the same in any block
size. Commands are therefore sample-accurate (they used to take effect at the
start of the block holding their row). Continuous slides still step per render
call.

**Worker threads.** `RenderWorkers` (`src/playback/RenderWorkers.h`): N threads,
each with a single-producer job queue; a track goes to worker `id % N`, so one
thread ever touches a track's state. Workers use the ordinary heap, not the
real-time one. Each block the audio thread moves a track's queued entries out of
the sequencer's context into a job and posts it; the worker drains the track's
control queue, applies the ops, takes the entries, renders, shifts its context,
pushes the chunk (waiting for FIFO room, never dropping) and publishes the
summary. The audio thread does not wait for the workers: jobs share what
they write to, a cleared track's state and a closed buffer's whole state are
retired to a background thread once their jobs are done (`quiesceWorkers()`
remains for setting a state up and for tests). `suggestedRenderWorkers(cores)`: two
cores stay free, at most four, none on one core; `cellui::availableCoreCount()`
gives the cores the process may use.

**Seek.** `setPosition()` bumps an epoch and cuts every FIFO from 64 frames
after the playhead (`TrackFifo::cut()`, consumer side only): chunks of an
earlier epoch at or after the cut are ignored wherever the worker is, the old
audio fades out and the new position fades in a lead later. The realtime track,
rendered at the playhead, has no FIFO to cut: what the sequencer queued for it
from the cut on (every pending timeline, in the sequencer's context and the
renderer's) belongs to the old position and is dropped, while its sounding voices
ring on as they do unbuffered, and live notes and monitored input are never
touched. The new position's events come a lead later, as for every other track.
The seek's changes to the song-wide state (the jump, the rescanned tempo and
pitch offset) reach it a lead later too (`delayed_ops_`), when its events for the
new position begin. Applied then, they must not drop what the sequencer queued
behind them in that lead (the new position's first pitch slides and glides): the
renderer sets aside everything queued that has not begun
(`RenderContext::takeNotYetBegun()`), applies them and puts it back, which is what
a worker's context does by taking a chunk's entries after its ops. While the transport is stopped a cursor move does none of
this (nothing is being scheduled, so nothing that is heard changes). Pause drops
nothing; tails ring on and the stop is heard a lead late.

A pattern break (`ZBxx`) is the song's own flow, not a seek: the sequencer reaches
it a lead ahead of the sound, so it only moves the sequencer (`moveSequencerTo()`).
Nothing rendered ahead is cut, the realtime track's queued events stay, and
`position_edit_seq_` does not count it (it would otherwise run ahead of the UI's
own count and make the UI's moves look stale). Its changes to the song-wide state
(`keepGlobalPitchThroughJump()`, `noteTransportJump()`) are held a lead for the
realtime track as a seek's are: made where the sequencer is, they would otherwise
end that track's slides a lead before the break is heard.

**Calls from outside.** `SongState::onTrack<T>(id, f)` runs a call on a track's
state now when the tracks are not buffered or the track is realtime, else posts
it to that top-level track's `ControlQueue`, run by the renderer at the start of
its next chunk (a lead later). `Player` routes live notes and pressure, note-off,
stop-all, mute, solo, sends, azimuth, glides, the performance targets, the
monitor feed and stop, and the input loudness through it; `CLEAR_VOICES` retires the
state. The callback drains a control queue only for tracks it renders itself.

**Summaries.** What snapshots report (voice counts, track info incl. nested
tracks, active voices, clipping) comes from a `TrackSummary` per top-level
track, published by the renderer into a `TrackSummaryBoard` (atomic
`shared_ptr`; neither side waits) and never from a tree a worker may be
rendering. Clipping is held until read.

**The realtime set.** The top-level tracks rendered in the callback at the
playhead, so live notes and monitored input keep their short latency. A track is
in the set while any of these holds (`Controller::getRealtimeTrackIds()`): it
holds the selection (`getLiveTrackId()`); it holds the armed track, a pinned take
or a threshold arm's recording track; it is a sample track with
`isMonitoring(id)` true (Monitor In on an unselected track included). Any track
id works: the top-level track it sits under is the member.
`Controller::syncMonitoring()` sends `SET_REALTIME_TRACK` (a track and 1 or 0)
for each difference from what it last sent per buffer, so nothing is sent while
the set holds still. `--realtime-tracks N` additionally keeps the first N
playable tracks in the set, for measuring.

The audio thread owns the set (`SongState::realtime_entries_`: per track
whether it is wanted and, once it is not, when it may leave). A track joins when
the condition becomes true, not on the first note. It leaves only when it has
not been wanted for `kRealtimeHoldSeconds` (10 s, counted in playhead frames) and
has no sounding live voice (`VoiceState::isLive()`, set from `NoteOverride::live`
on a PLAY_NOTE; the pattern's voices do not count), so tracks do not flip back
and forth. Fallback: a live note-on for a track that is not in the set still goes
through `onTrack()` a lead late, and `noteLiveInput()` adds the track as an
unwanted member, so it is in the set (held the hold time, longer while its note
sounds) for the next note. Several tracks may be switching at once, in both
directions, and the callback waits for none of them.

The mechanism is the one-track one, per track. Its own pattern events are
scheduled a lead later so it stays in time with the song; live calls reach it at
once. Each track has an *ahead* distance (render position minus playhead): `R`
for a buffered track, 0 for a realtime one, moving to its target a block at a
time: no render for a lead's worth of blocks when a track joins (its FIFO plays
out), extra chunks in the callback when one leaves; pattern events are scheduled
with lead `R - ahead`. Tests switch tracks mid-song, two at once, one joining as
another leaves, all at once in both directions, with and without workers, and
get the unswitched output. Per-track `worker_owned_` says whether a worker may be
running it. The callback never waits for a worker to take a track over: each
track counts the jobs posted and the jobs its worker has finished
(`JobProgress`), and the callback touches the track's state (its control queue,
rendering, summary) only once they are equal, which they are long before the
FIFO's lead has played out. If the worker is still busy when the render position
would reach the playhead, the callback holds the position at one block ahead,
renders nothing, and counts it (`lateHandovers()`); that block is a gap like a
late chunk.

**Live note sources.** There is no per-device routing, and every source plays
the selected track: all Launchpads (`resolveTrackId()`: no per-device track
assignment, so several pads at different octaves are one track), MIDI input (the
pattern editor's cursor track, which follows the selection; headless: the live
track), the computer keyboard, the chord player, the chord palette, arpeggios
and auditions (the cursor track). None reaches another track. The one wrinkle is
that the pattern editor's cursor track and the selection can differ for a frame
after a move; a note in that frame is the fallback above. So the set is
several tracks because of arming and monitoring, not because of routing.

**Player.** `--render-threads N|auto` (default auto; 0 is the old callback-only
path) and `--render-lead` turn buffering on for every buffer's `SongState`
(`Player::stateFor()`); each state has its own workers. All the open buffers
render into the one shared mixer as before. `docs/low-latency.md` has the user's
view.

The arming, monitoring and capture system, and how it meets all this, is in the next section.

## Arming, monitoring and capture

These are five separate things that share words. Each has one owner; this is
what they are today.

**1. The selected track is the live track.** `Song::getCurrentTrackId()`;
`Controller::getLiveTrackId()` reads it. Live notes (MIDI, the computer keyboard,
chords, pad presses, auditions) go to it, and it is in the realtime set of the
renderer above (`SET_REALTIME_TRACK`). It is not an arm: nothing records because a
track is selected.

**2. The armed track is where a take goes.** `Controller::armed_track_`, an
`optional<int>`: at most one. `armTrack(id)` disarms the previous one (which
ends its take) and selects the new one; `disarmTrack(id)` ends its take at once,
never queued. Arming starts nothing: a *note take* begins later, on a pad press
or a clip launch (`ClipPlayer::triggerClip()`), quantised to the launch row. A
running or queued take **pins** the selection (`Controller::syncTrackPin()` ->
`Song::setTrackPinned()`): the cursor cannot leave the take's track, so the live
track, the armed track and the recording track stay one track for the whole
take. So does a **threshold arm**: arming selects the sample track and pins the
selection until the arm is cancelled or triggers, and the take that the trigger
starts (`Controller::isRecording()`) holds it until it ends, so the track waiting
for or taking input is the live (realtime) one and the notes on any other track
are not the ones made late. The arm comes before the slot's clip take, which pins
the selection where it is (the clip grid and a pad press arm both). If another
track's take already holds the selection, it stays there; the armed track is in
the realtime set anyway, so its monitored input is not late.

**3. `toggle-record-arm` is one command with a priority list.** Whatever is in
progress is stopped first, whichever track is selected: a running sample take
(finish it), a threshold-armed sample take (cancel it), arrangement record arm
(disarm it). Only if none is, it arms something new, by what the target is
(the selected track, or the clip grid's cursor track when the clip grid has
focus):
- a **sample track**: threshold arm (below), and in the clip grid also arm the
  clip slot; no transport needed;
- a **note track in the clip grid**: `toggleTrackArmed()`, the Live View arm;
- a **note track elsewhere**: `armArrangementRecord()`, which sets
  `arrangement_record_armed_` and arms the selected track if none is armed (the
  transport then starts from the Launchpad manager's edge detection); disarming
  either ends both.

The confusing part: a sample track's arm is **not** `armed_track_`. It is
`threshold_armed_` plus `recording_track_id` (a take in progress is
`isRecording()`), kept per buffer. `isMonitoring()` is what ties them together.

**4. Monitoring is what is heard of live input.** `LeafTrack::Monitor`, set by
`cycle-monitor`:
- a **note track**: Auto or Off. Auto hears live notes while it is the live
  track. Only a live note-on is gated (at the call sites, before `PLAY_NOTE`:
  MIDI input, the chord player, the pattern editor's audition, the Launchpad),
  never clip playback, edit auditions or releases;
- a **sample track**: Auto (heard while it is armed or recording:
  `isTrackArmed(id)` or threshold-armed with it as the recording track), In
  (always hears the input; at most one track, setting it clears the other) or
  Off.

`Controller::isMonitoring(id)` answers it. For sample tracks
`Controller::syncMonitoring()` (every UI frame) sends `SET_TRACK_MONITORING` for
each sample track whose answer changed, per buffer, and the Player keeps a set
(`monitoring_`) of them.

**5. Capture is the audio input stream, and `Player` owns it.** It runs while
`capture_needed = recording || threshold_armed || monitoring` (monitoring here
meaning the active buffer has a monitored sample track), started and stopped on
the edges. Each block read (`audio.record()`) goes to:
- the **monitor path**, if monitoring: `pushMonitoredInput()` puts it in a mono
  FIFO (trimmed to two blocks) and the next block's `feedMonitoredInput()` hands
  one block to every monitoring sample track of the active buffer
  (`SampleTrackState::setMonitorInput()`), where it plays as the track's third
  voice (`kMonitorVoiceId`) through its position, sends and effects. The track
  keeps the input as a stream (a ring the voice reads from, silence when it has
  run dry), so a block handed over late, or two chunks rendered in one block,
  neither loses nor repeats input. Each worker job runs only the calls posted
  before it (`ControlQueue::drain()` up to the count taken when the job is
  posted), so a worker a block behind still gets each block at its own chunk.
  On the track the callback renders at the playhead only the newest block is
  kept: becoming realtime skips the backlog built while the track moved off its
  worker (about a lead of input, crossfaded over 64 frames), the one place
  input is dropped; leaving realtime plays silence for the lead, then the
  stream. A track in
  another buffer gets `stopMonitoring()` (it fades out): only the active buffer
  hears the input;
- a **take**, if recording: a `RecordEvent` to the UI thread, which appends to
  the take (`Controller::addToSample()`). Once per take, on the edge, the Player
  measures the round trip (`getPlaybackDelayFrames() + getCaptureDelayFrames()`,
  only while the transport plays) and sends `RecordingLatencyEvent`;
  `beginSampleCapture(track, latency)` then creates the clip, trimmed and placed
  with that compensation;
- the **threshold arm**, if armed and not yet recording: the pre-roll ring
  buffer. When a block's RMS crosses `kThresholdRecordTriggerDB` (once per arm
  cycle) the Player sends `ThresholdRecordingTriggeredEvent` with the pre-roll
  and a *backdated row* (the transport row now, minus the pre-roll's length in
  rows). The UI starts the take as if it had been recording all along: a clip
  take has no placement; an arrangement take starts on the bar before the row,
  with real silence filling the gap, then the pre-roll.

The input loudness (the VU while armed) is set on the recording track as well.

**How this meets the renderer today.**
- Live notes reach the tracks in the realtime set at once and every other track
  a lead late (`onTrack`, which also adds it to the set). The live track is the
  armed track during a take (pinned), so a take is always on a realtime track.
- A monitoring sample track is in the set, selected or not (Monitor In, a
  threshold arm, an armed track), so its input is played in the callback it was
  read in. Only the input of a track a lead ahead (the fallback case, the hold
  not yet begun) is queued with a copy of the block.
- Capture and the monitor FIFO are in the callback and unchanged; nothing in the
  buffering lowers the monitoring floor (capture period, the FIFO's slack, the
  playback period).
- **Positions are the heard ones.** A take's placement, the pre-roll's backdated
  row and the row a live note is written to come from the snapshot, which is
  the sequencer's view as it was a lead ago (`SongState::heardView()`,
  recorded per block and kept for one lead), not the sequencer's own position,
  which is a lead ahead of what a performer hears. The Player's pre-roll
  backdating reads the same view.

## Known limits

- **The sequencer is a lead ahead of what is heard.** Snapshots report the
  sequencer's view as it was when it scheduled the block now being heard
  (`SongState::heardView()`: position, tempo, running bars, scenes and live
  clips), so the cursor, takes and live-written notes follow the sound. A
  launch or a control change is still heard a lead after the press (a launch
  applies on the next launch row, so this only shifts when it is heard). The
  meters, voice counts and clipping flags come from what the workers publish
  after rendering, so they are a lead early.
- Anything on a track outside the realtime set (a Launchpad control, a note on
  a track the cursor reached a frame before the selection did) is heard a lead
  late, once; the track then joins the set.
- Every track in the set costs the callback its whole cost (0.10 ms for each
  of the heavy song's 12-voice tracks; see the numbers below): the set is as
  large as the person's selection, arms and monitors, and only these.
- The default lead and the worker count come from reasoning, not measurement on
  real hardware; a late worker is counted and logged (`late_chunks`, below) but
  nothing yet reacts to it.
- `Controller::syncMonitoring()` sends `SET_REALTIME_TRACK` only when buffering is on.

## Done since, with numbers

1. Late chunks. A track's FIFO with a hole where its worker was due to have
   delivered is a *late chunk* (`SongState::lateChunks()`; not the silence before
   the first chunk or after a seek); a chunk that came in time but after the block
   before it had its tail faded (the worker was late against its lookahead) is
   counted apart (`lateRecovered()`: nothing was missing). Both are per track and
   total in `CallbackStats` (`late_chunks`, `late_recovered`, `late_by_track`),
   with `worker_overflows` (jobs dropped because a worker's queue (1024) was full:
   the chunk is skipped like a late one, the audio thread never waits, the
   track's voices are let go in case a release was in it, and the job's song-wide
   changes are kept and applied first by the track's next renderer; its queued
   events are dropped on purpose, since they cannot be put back at the right
   frames), and the Player logs it at most every five seconds. Nothing reacts to it.
2. Worker priority: `SCHED_FIFO` 60 when granted (the callback's is 70), else
   nice -5 (the callback's is -10); the Player logs which once. No per-thread
   real-time heap: a worker's frees of pool blocks go to a lock-free return
   stack and the audio thread's frees of malloc blocks to the janitor, so no
   thread blocks another. (TSan found one race here, `RtHeap::inPool()` reading
   the pool's base while `initialize()` wrote it; fixed.)
3. Worker wake-up. It was an `eventfd` write per posted job: one syscall per
   track per block, never blocking. Now a worker sets a `parked` flag before
   it sleeps and the audio thread signals only a parked worker (a seq_cst
   handshake with a recheck of the queue), so a running worker is never
   signalled. A worker drains every job queued per wake; it cannot render
   further ahead than the sequencer has posted, so "several blocks per wake"
   has nothing to add.
4. Pattern breaks, scene follow actions and clip loops move no position or go
   through `moveSequencerTo()`: no epoch bump, no cut. Tests: a ZBxx song
   buffered against unbuffered, a note held across the break, a scene follow.
5. ThreadSanitizer over the worker tests, the realtime switch and set tests,
   the `Player` tests and the real `synth` (headless, null audio, one and two
   realtime tracks): no reports after the RtHeap fix.
6. Cost split (`synth_rtbench --split`, heavy12, 128 frames, mean per block): the
   tracks are 0.77 ms, of which voices 0.74 ms (0.03 to 0.10 ms per track),
   the sends' bus 0.03 ms, the rest 0.02 ms. With a chorus and a compressor
   wrapped round every track (`make_heavy_song.py --track-effects`), a track's
   effects chain costs about 0.0036 ms (8 to 16 % of its voices and effects);
   the nonlinear effects reduce their children to mono, which makes the voices
   cheaper (0.39 ms in all) and leaves the wrappers and re-encoding as "rest"
   (0.17 ms).
7. The realtime set (above), `--realtime-tracks N`, the set's size and the
   callback time spent on it in `CallbackStats` and the log.
8. Measured, null audio at 128 frames x 2 periods, heavy12, 40 s each, a 4-core
   VM that stalls the process now and then (maxima and underruns are inflated by
   that: seconds whose slowest callback was under 1 ms had underruns), as a
   share of the 2.667 ms period:

| Mode | mean | p99 | p99.9 | max | underruns | late (holes / recovered) | realtime cost per callback, mean / max |
| --- | --- | --- | --- | --- | --- | --- | --- |
| everything in the callback | 30 % | 76.8 % | 129.1 % | 693.6 % | 149 | n/a | n/a |
| ahead, nothing live | 6 % | 13.6 % | 64.6 % | 133.8 % | 14 | 0 / 0 | none |
| ahead, 1 live | 9 % | 19.2 % | 54.3 % | 120.8 % | 9 | 0 / 0 | 0.102 / 3.0 ms |
| ahead, 2 live | 11 % | 27.1 % | 54.3 % | 345.1 % | 19 | 0 / 0 | 0.153 / 9.0 ms |
| ahead, 4 live | 15 % | 38.4 % | 91.3 % | 390.1 % | 32 | 0 / 0 | 0.262 / 10.3 ms |

   A worker's chunk takes 0.06 ms on average (16 to 17 ms at most, at the song's
   start) with a turnaround of at most 21 ms against a lead of 42.7 ms; no chunk
   was late at one, two or four live tracks. Each live track adds about 0.07 to
   0.11 ms to the callback's mean, linearly, so a large set is visible in
   `realtime_mean_ms`.

## Left, small

1. Measure on real hardware (`tools/rtbench/measure.py --seconds 40`): the
   numbers above are a VM's.
2. Delay the meters, voice counts and clipping by the lead too (the summaries
   carry the position they were rendered for).
3. The default lead and the worker count come from reasoning and a VM;
   nothing reacts to late chunks.

## Next: realtime-ness per node (shelved)

Status: **shelved; do not start.** A track's own processing is a node of the
tree; the idea was to make each node realtime or not, instead of the whole
top-level track, and to split a leaf into a pattern part (in a worker) and a live
part (in the callback).

**Motivation, and why it is not enough.** With no per-device routing, "several
tracks live at once" is not a reason: the realtime set already covers every
track a live note can reach (the selected one) and the ones that hear the
input (armed, monitored). What remains is the callback cost of the selected
track's *pattern* voices, which the callback renders because the track is
realtime, though only the live notes need it. The cost split says how much that
is: the voices are 97 % of a track's cost and its effects chain 8 to 16 % of
voices plus effects (0.0036 ms a track with a chorus and a compressor). So the
node design would leave the pattern voices in a worker and run the live voices
and the effects in the callback; its saving is the selected track's pattern
voices, which is 0.10 ms of a 2.667 ms period (4 %) for a track of 12 voices
playing six chords, and costs a second render path, per-node FIFOs and a new
handover. The set already brings the callback from 30 % of the period to 9 to 11 %
with one or two live tracks. That does not justify it until one track's pattern
alone does not fit the callback; a song like that is not among those in `songs/`
(2 to 5 % of the period for the whole song). Revisit if a measurement on
hardware shows the selected track's pattern voices, not the tracks in total,
causing the callback's p99.9 to exceed the period.

What follows is the design as it would be, kept in case that happens.

**Rule.** A leaf is split in two: the *pattern part* (voices from the pattern,
clips, the background bed) is rendered by a worker, a lead ahead, as now; the
*live part* (voices from live notes, and the monitored audio input) is rendered
in the callback at the playhead. A node whose descendants include a realtime
part is itself realtime: its effects and processing (the leaf's own gain, send
and position, Chorus, Distortion, Compressor, the performance effects, ducking)
run in the callback, on the sum of the dry audio the workers produce for the
pattern part and the live part. Effects that nothing live passes through stay in
the workers. Realtime-ness propagates up to the top-level track, where the sum
goes to the mix as before.

**Which nodes, and when: the realtime set, not the first note.** A node with
stateful effects (a compressor's envelope, a chorus's delay line, a filter) cannot
be handed over when the first live voice appears: the handover takes one lead, so
the note would bypass the effects, wait a lead, or force a cut. So a node is
handed over when its track joins the realtime set (the selection, the armed or
monitored track, see above), before any note. A track therefore has its
realtime nodes ready for the whole time it is in the set; its live part is
created empty then (allocated off the callback), and the first note is just a
voice added to it. A leaf whose path to the top has only gain, send and position
(no stateful effect) needs no handover at all: those are per-voice or
instantaneous, and the live voices can go to the mix directly. A live note for
a track not in the set is the same fallback as now (a lead late; the track joins).
Leaving is the reverse, after the same hold time (`kRealtimeHoldSeconds`) and
with no live voice sounding.

**Pattern part and live part.** They are two performances in two time frames (a
lead apart), so they do not interact. What that means, per rule:
- *Mono instruments.* A live note no longer cuts a pattern note, and the other
  way round: each part has its own monophonic voice. (A change from today's
  behaviour; `docs/` would say so.)
- *Glide (portamento) from the last note.* Each part glides from its own last
  note. A live note does not glide from the pattern's last note, and the first
  pattern note after live playing does not glide from the live one.
- *Voice stealing and polyphony limits.* Each part has its own budget (the
  instrument's polyphony applies to the pattern part and again to the live
  part), so the track can sound up to twice the limit; a live note never steals a
  pattern voice and a pattern note never steals a live one. The track's
  voice count is the sum.
- *Stop-all.* A clip change's stop-all (`stopAllVoices()`, the launch's release
  of the track's voices) belongs to the pattern: it releases the pattern part and
  leaves live voices sounding, as the person holding a key expects. `CLEAR_VOICES` still silences both.

**Changes it needs.**
1. *Lead per node.* The schedule lead (`R - ahead`) is per top-level context
   today. A command or event for a node must be delayed by the lead if the node
   is realtime and not if it is in a worker. The timelines are keyed by track id
   already; the lead moves to the key.
2. *A dry buffer per edge.* A `TrackFifo` for each node that can go realtime,
   carrying what the worker produced for it before the node's own processing, so
   a realtime parent can read it.
3. *Handing a node over, without waiting.* The effect's state in the worker is at
   the output position `R` ahead of the playhead, exactly what the callback needs
   after a lead: the worker plays the node's processed output for one lead (its
   FIFO), then stops processing it and pushes its children's dry output; the
   callback takes the node's state (an ownership flag, as `worker_owned_` does for
   a whole track) and runs it from that position with no cut. This is the "ahead"
   mechanism applied to a node. Handing back is the same in reverse. Rebuilding the
   tree instead would need a `quiesceWorkers()` wait in the callback, which is not
   allowed.
4. *The live part*, with the budgets above.
5. *Summaries and meters* merge the two parts.
6. *Monitoring and recording*: a sample track's live input voice is its live
   part (it already runs in the callback while its track is in the set). Arm, pin
   and take semantics stay.

**Order.** It starts from the realtime set, not from the selection rule:
1. Measure on hardware whether the selected track's pattern voices matter (above);
   stop if not.
2. The lead per node (no behaviour change: the realtime set's tracks stay
   all-or-nothing).
3. Per-node dry FIFOs, with the existing top-level handover rebuilt on them
   (the set keeps working, tests as they are).
4. Splitting a leaf into its pattern and live parts and handing nodes over on
   joining the set, for polyphonic and mono instruments alike.
5. The live part of a track in the set only; hand-back after the hold.

## Stage 1.1 (before Stage 2)

Done: the one-live-track rule (selection is the live track, arming selects it
and one track is armed, a take pins the selection and a queued one pins at the
press, the edit arm and the Launchpad's arrangement recording use the one arm,
the Launchpad fan-out is gone, Monitor is Auto/Off for note tracks and one In
for sample tracks); the capture path's measures (a capture overrun counter per
backend, capture work in `CallbackStats`, a test that monitoring never reaches
`malloc`).

Left: the monitoring latency measured end to end on hardware, and the monitor
FIFO's slack cut to what clock drift needs (it holds one to two blocks today);
the audit of a whole take (`RecordEvent` copies, the threshold ring,
`AudioAPI::record()`) under a fake input device.

# Buffered track rendering

Status: implemented and on by default (`--render-threads auto`). Stage 1
(`docs/low-latency.md`) made the callback real-time safe; this moves the tracks
off it. This file describes what exists, what is left, and the next design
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
summary. The audio thread waits for the workers only where the track tree
changes (never when the selection changes; the wait sleeps on a notifier
instead of spinning) (`quiesceWorkers()`: a structure rebuild, `setBuffered(false)`,
`setRenderWorkers()`, `CLEAR_VOICES`). `suggestedRenderWorkers(cores)`: two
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
monitor feed and stop, and the input loudness through it; `CLEAR_VOICES` quiesces
first. The callback drains a control queue only for tracks it renders itself.

**Summaries.** What snapshots report (voice counts, track info incl. nested
tracks, active voices, clipping) comes from a `TrackSummary` per top-level
track, published by the renderer into a `TrackSummaryBoard` (atomic
`shared_ptr`; neither side waits) and never from a tree a worker may be
rendering. Clipping is held until read.

**The realtime track.** One track, the selection (`Controller::getLiveTrackId()`;
arming selects it, a take pins it), is rendered in the callback at the playhead
so live notes keep their short latency. `Controller::syncMonitoring()` sends
`SET_LIVE_TRACK` when the selection or buffer changes (any track id: the
top-level track it sits under is it). Its own pattern events are scheduled a
lead later so it stays in time with the song; live calls reach it at once.
Each track has an *ahead* distance (render position minus playhead): `R` for a
buffered track, 0 for the realtime one, moving to its target a block at a time
when the selection changes: no render for a lead's worth of blocks when a track
becomes realtime (its FIFO plays out), extra chunks in the callback when it
stops being so; pattern events are scheduled with lead `R - ahead`. A test
switches the track mid-song, with and without workers, and gets the unswitched
output. Per-track `worker_owned_` says whether a worker may be running it. The
callback never waits for a worker to take a track over: each track counts the
jobs posted and the jobs its worker has finished (`JobProgress`), and the
callback touches the track's state (its control queue, rendering, summary) only
once they are equal, which they are long before the FIFO's lead has played out.
If the worker is still busy when the render position would reach the playhead,
the callback holds the position at one block ahead, renders nothing, and counts
it (`lateHandovers()`); that block is a gap like a late chunk.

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
chords, pad presses, auditions) go to it, and it is the realtime track of the
renderer above (`SET_LIVE_TRACK`). It is not an arm: nothing records because a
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
track's take already holds the selection, it stays there: the armed track is not
the live one, and its monitored input is heard a lead late (the take is not
affected).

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
- Live notes reach the realtime track at once and every other track a lead
  late (`onTrack`). The live track is the armed track during a take (pinned), so
  a take is always on the realtime track.
- A monitoring sample track is the realtime track when it is the selected one,
  which a threshold arm makes it (it pins the selection); one that is `In` but
  not selected gets the input a lead late, queued with a copy of the block.
- Capture and the monitor FIFO are in the callback and unchanged; nothing in the
  buffering lowers the monitoring floor (capture period, the FIFO's slack, the
  playback period).
- **Positions are the heard ones.** A take's placement, the pre-roll's backdated
  row and the row a live note is written to come from the snapshot, which is
  the sequencer's view as it was a lead ago (`SongState::heardView()`,
  recorded per block and kept for one lead), not the sequencer's own position,
  which is a lead ahead of what a performer hears. The Player's pre-roll
  backdating reads the same view.

**What changes in the next design.** The live track stays the selection (cursor,
chords, where pad presses go), but it stops deciding which track can sound live:
every track has a live part. Monitoring of a sample track becomes its live part
(the input voice runs in the callback whether or not the track is selected). The
armed track, the pin, the take flow and `toggle-record-arm` keep their meaning;
the pin is still needed to keep a take's track and its clip placement stable.

## Known limits

- **The sequencer is a lead ahead of what is heard.** Snapshots report the
  sequencer's view as it was when it scheduled the block now being heard
  (`SongState::heardView()`: position, tempo, running bars, scenes and live
  clips), so the cursor, takes and live-written notes follow the sound. A
  launch or a control change is still heard a lead after the press (a launch
  applies on the next launch row, so this only shifts when it is heard). The
  meters, voice counts and clipping flags come from what the workers publish
  after rendering, so they are a lead early.
- Anything on a track other than the realtime one (a Launchpad control, a note
  from a second MIDI device) is heard a lead late; only one track is live.
- The default lead and the worker count come from reasoning, not measurement on
  real hardware; a late worker is counted and logged (`late_chunks`, below) but
  nothing yet reacts to it.
- `Controller::syncMonitoring()` sends `SET_LIVE_TRACK` only when buffering is on.

## Left, small

1. (Done.) Late chunks: when a track's FIFO has a hole where its worker was due
   to have delivered (`SongState::lateChunks()`; not the silence before the
   first chunk or after a seek), `CallbackStats` counts it (`late_chunks`, with
   `worker_overflows`, the jobs dropped because a worker's queue (1024) was full: the
   chunk is skipped like a late one, the audio thread never waits, the
   track's voices are let go in case a release was in it, and the job's
   song-wide changes (tempo, tuning, pitch, jumps) are kept and applied first
   by the track's next renderer (its next job, or the callback if the track has
   become the realtime one by then); its queued events are dropped on purpose, since
   they cannot be put back at the right frames), and the Player says so in the log at most every five
   seconds of sound, with what to raise. Nothing reacts to it yet (a lead that
   grows by itself is a possibility once there are measurements).
2. (Done.) Worker priority: each worker runs under `SCHED_FIFO` 60 when granted
   (the callback's is 70), else nice -5 (the callback's is -10), and the Player
   logs which once (`RenderWorkerPriority`, `RenderWorkers::describe()`);
   elsewhere ordinary scheduling. Real-time heaps for the workers: not done, on
   purpose. The workers use malloc and the audio thread never does (it has its
   own heap), so they cannot delay it, and a worker blocked in malloc only
   delays itself; the real-time heap serves one thread at a time, and giving it
   per-thread lists would add risk to the callback's path for nothing.
(ThreadSanitizer over the worker tests, the realtime switch and the `Player`
loop is done: no reports. It found one race in the test scaffolding,
`NullAudio`'s block counter, now atomic.)
3. Measure on hardware: worker time per chunk against the lead, and how much of
   a track's cost is voices and how much effects (decides the next design).
4. Delay the meters, voice counts and clipping by the lead too (the summaries
   carry the position they were rendered for).

## Next: realtime-ness per node

Today a whole top-level track is either realtime or buffered, and only one is
realtime. The next design makes it a property of a *node* of the track tree and
lets every track be played live.

**Rule.** A leaf (an instrument or sample track's voices) is split in two: the
*pattern part* (voices from the pattern, clips, the background bed) is rendered
by a worker, a lead ahead, as now; the *live part* (voices from live notes, and
the monitored audio input) is rendered in the callback at the playhead, created
when the first live voice appears. A node whose descendants include a realtime
part is itself realtime: its effects and processing (the leaf's own gain, send
and position, Chorus, Distortion, Compressor, the performance effects, ducking)
run in the callback, on the sum of the dry audio the workers produce for the
pattern part and the live part. Effects that nothing live passes through stay
in the workers. The realtime-ness propagates up to the top-level track, where
the sum goes to the mix as before.

**Why it is better than the selection rule.**
- Several tracks can be live at once (a second MIDI device routed to another
  track); nothing is a lead late because it is not selected.
- Non-linear and stateful effects see the full sum, so a live note and the
  pattern under it distort, chorus, compress and gate each other exactly as
  they do unbuffered. (A separate live copy of the whole track would not do
  this.)
- The callback does less than today: only the live voices and the effects
  above them, not the whole selected track.
- A live voice and a pattern voice of one instrument are two performances, in
  two time frames (the lead apart), so they do not interact: a monophonic
  instrument's live note does not cut a pattern note, and each part has its own
  polyphony budget. This changes today's behaviour for a live note over a mono
  pattern note; document it in `docs/`.

**Changes it needs.**
1. *Lead per node.* The schedule lead (`R - ahead`) is per top-level context
   today. A command or event for a node must be delayed by the lead if the node
   is realtime and not if it is in a worker. The timelines are keyed by track id
   already; the lead moves to the key.
2. *A dry buffer per edge.* A `TrackFifo` for each node that can go realtime,
   carrying what the worker produced for it before the node's own processing, so
   a realtime parent can read it. The summing of children is the same.
3. *Handing a node over, without waiting.* The effect's state in the worker is
   at the output position `R` ahead of the playhead, exactly what the callback
   needs after a lead: the worker plays the node's processed output for one lead
   (its FIFO), then stops processing it and pushes its children's dry output;
   the callback takes the node's state (an ownership flag, as `worker_owned_`
   does for a whole track) and runs it from that position with no cut. This is
   the "ahead" mechanism applied to a node, with the parent reading dry
   children. Handing it back when the live voices have ended is the same in
   reverse (extra chunks in the callback until the node is a lead ahead), after
   a hysteresis so a node does not flip back and forth; rebuilding the tree
   instead would need a `quiesceWorkers()` wait in the callback, which is not
   allowed.
4. *The live part.* Created when the first live voice appears: the voice group
   state must exist already (allocated before, off the callback), and an
   instrument's per-track processing starts from the track's current values
   (the control timelines are duplicated to it, lead-shifted).
5. *Summaries and meters* merge the two parts.
6. *Monitoring and recording* no longer need the selection rule: a sample
   track's live input voice is its live part. Arm, pin and take semantics stay.

**Order.**
1. The small items above (late-chunk counter, priority) and the
   voices-against-effects measurement: if the effects chain is a large share of
   a track's cost, putting it in the callback may cost more than it saves for
   heavy chains, and a node can stay in the worker with its live voices.
2. The lead per node (no behaviour change: tracks stay all-or-nothing).
3. Per-node dry FIFOs, with the existing top-level handover rebuilt on them
   (the selection rule keeps working, tests as they are).
4. Splitting a leaf into its pattern and live parts, with the handover of a
   node, for polyphonic and mono instruments alike.
5. Several live tracks at once; hand-back with hysteresis; drop the selection
   rule for input (keep it for the edit cursor).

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

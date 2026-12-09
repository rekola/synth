# Buffered track rendering (design, for review)

Status: proposal. Nothing here is implemented. Stage 1 (docs/low-latency.md)
made the callback real-time safe; this is what to do if that is not enough.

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

## Model

Each top-level track is **buffered** or **realtime**. A buffered track is
rendered by a worker thread ahead of the playhead into a per-track FIFO of
`AudioBuffer`-shaped chunks; the callback only reads FIFOs, sums them and runs
what is global (solo/mute, master sends, the send bus, the mixer's decode). A
realtime track is rendered in the callback as today. Exactly one thread owns a
track's `TrackState` tree (voices, effects, ramps) at any time; an atomic
owner flag per track says which, and only the owner touches it.

Named constants: `kLeadFrames = 4096` (how far ahead of the playhead a worker
keeps a FIFO; 85 ms at 48 kHz); the chunk size is separate and configurable
(`--render-chunk`, default 512; ramp 128, 256, 512 when starting).

Chunks are addressed by **absolute sample position** (int64, from the
transport's start; it never rewinds, a seek changes which song row a position
means, not the position). The callback reads exactly [p, p + block). Missing
span: silence, with a short fade in/out at its edges, and the position still
advances, so a late worker costs a gap, never drift. The callback never waits
on a worker and never renders a buffered track. A chunk carries Main plus AuxA/
AuxB as the track produced them, the structural-silence shape (a chunk with no
channels is a silent span) and the track's solo flag, so the summing that
`TrackState::renderChildren()` does is the same.

There is no invalidation: an edit, a mute, a send move, a pad glide reaches a
buffered track when the sequencer reaches the playhead + lead, so it is heard
up to one lead late (about 85 ms). This is the price of the design and is why
live input uses realtime tracks.

## Questions

**Which thread runs the sequencer and owns `SongState`?** The audio thread
keeps both. `SongState` is today the sequencer (rows, bars, scenes, launches,
tempo, pattern breaks) and the root of the track tree. Split `renderBlock()`
into `schedule(frames)`, which advances the song one block *ahead of the
playhead by the lead* and writes each track's events as absolute positions (the
role of `RenderContext`'s block-relative timelines, now with int64 positions and
single-producer queues per track), and the track render, which workers run from
those queues. The callback calls `schedule()` each period, so no new thread owns
transport state and no lock appears. The cost of the sequencer alone is under half a percent of the period on the heavy songs (`docs/low-latency.md`). Agreed in review: the audio thread. If measurement shows it is large, a
dedicated sequencer thread is the fallback (it would own `SongState` and the
callback would own only the sum), at the price of every control event crossing a
queue to it.

**Where does the audio thread touch track state directly today?** All in
`Player` and `SongState`: (1) `handlePlaybackControlEvent()`: `PLAY_NOTE`/
`NOTE_PRESSURE`/`STOP_NOTE` call `InstrumentTrackState::noteOn()` and friends;
`STOP_TRACK`/`stopAllVoices()`, `SET_TRACK_*` sends/azimuth/volume, the
`GLIDE_*` events, `SET_TRACK_MONITORING` and sample start/stop all resolve
`state.getChildByInternalId(id)` and call a method on it; (2) `feedMonitoredInput()`
and the input-loudness updater call `SampleTrackState::setMonitorInput()`/
`setInputLoudness()`; (3) `createPlaybackEvent()` (snapshots) reads
`getAllTrackInfo()`, `getAllActiveVoices()`, `getVoiceCount()` across the tree;
(4) `SongState::renderBlock()` creates missing track states (`getState()`), applies
row commands, pushes performance targets and renders; (5) `Player` calls
`renderPreview()`, which is its own voices, not a track. Under this design the
callback owns (4)'s scheduling and (1) for realtime tracks. For a buffered
track the same calls become messages on that track's control queue (SPSC,
consumed by its worker at chunk boundaries, timestamped with an absolute
position), so they land one lead late; (3) reads a small published per-track
summary (voice count, track info, active voices) that the owner writes after
each chunk, instead of the tree.

**Position reporting.** The UI position is the playhead's, not the sequencer's.
The sequencer records a checkpoint per scheduled block (absolute sample ->
song row, bar, tempo, running signature, scene); the callback reports the
checkpoint of the block it is playing, so snapshots, the edit cursor, the
volume meters and the Launchpad see the song as heard. Pause and seek are
playhead operations, below.

**Quantised launches less than one lead before their row.** Decided: no
exception. A launch applies on the next launch row (`Song::isLaunchRow()`, the
song's launch quantisation, already settable down to one row, up to 256) that
the sequencer has not yet passed, and the sequencer is one lead ahead of the
playhead. So a launch pressed less than a lead before a launch row simply takes
the next one; the finer the quantisation, the smaller the miss (one row is about
107 ms at 140 BPM, close to the 85 ms lead; a tick-level grid is not needed
unless the lead grows past a row). With the default bar quantisation a press in
the last 85 ms before a bar line lands on the following bar, where today the
cut-off is one period. The launch needs no realtime promotion.

**Adding or removing tracks, song swaps.** The track tree is rebuilt from
`PlaybackContent` at a block start (`getState()`); a new track starts realtime
and moves to buffered lazily like any other; a removed track's worker stops at
the next chunk, its FIFO drains and is dropped (its tail is heard until then:
one lead late, as any edit). A buffer switch or kill (`BUFFER_KILLED`,
`BUFFER_RENAMED`, `Player::live_states_`) drops that `SongState`'s FIFOs by
bumping a per-state generation that workers check before and after each chunk;
a chunk of an old generation is never read. The workers' TrackState ownership
means the callback must not destroy a state a worker may be using: destruction
is deferred to the worker after its generation check (or to the janitor when the
worker has gone).

**Multiple `SongState`s per block.** Each open buffer that has made sound has
its own `SongState` and tracks; all render into one shared `Mixer`. FIFOs are keyed
by (state, track); one worker pool serves all of them. A demoted buffer, which is
not playing but keeps ringing, is scheduled by nobody and its realtime/buffered
tracks finish their voices where they are (a buffered one renders to silence,
then its FIFO ends). Only the active buffer takes live input, so at most one
buffer has realtime-by-input tracks.

**Worker threads.** Count `min(cores - 2, 4)`, at least 1 (`--render-threads`),
started with the audio setup. Priority one below the audio thread's under
`SCHED_FIFO` when granted, else a raised nice value, using the same
`ThreadSupport` code and the same real-time heap registration (each worker is
a second real-time thread for `rt_heap`, which now serves one: it needs
per-thread free lists). Wake-up: workers are timer-driven, not signalled by
the callback; each loop renders every buffered track whose fill is below the
lead, then sleeps until the earliest fill would fall below it again (clock-
based, computed from fill and sample rate). The callback therefore never makes a
syscall for them. Rare control changes (a track switching owner) use an eventfd
`Notifier` like the existing queues. Track-to-worker assignment is by track id
modulo workers, fixed, so a track's state stays on one core's cache; a
rebalance is a later optimisation.

## Switching

*Realtime -> buffered*, lazily: a realtime track that has had no live input and
no pending launch for a few seconds (`kIdleBeforeBuffering`, 3 s) is handed over
at a block boundary at position P: the owner flag moves to the worker, which
renders from P in chunks of 128, 256, 512 frames, each ready well before the
callback needs it (it renders faster than real time, so the lead grows
geometrically to `kLeadFrames`). While the lead is short a late worker gives
silence with the fade, not a stall; this is the one risky moment and the
reason handing over is not done during dense passages (skip the switch if the
callback's recent worst case is above a threshold).

*Buffered -> realtime*: structural, by the track selection. Exactly one track
is realtime for live input, and monitoring and recording follow it: the
**selected track** (`Song::getCurrentTrackId()`, `Controller::getLiveTrackId()`).
Arming a track selects it; there is one armed track (`optional<int>`), and
disarming it ends its take. A running or queued take pins the selection
(`Song::setTrackPinned()`: the cursor cannot leave the take's track, and the
editor's cursor snaps back), so the live track cannot change during a take
and a Launchpad press that queues a take pins it at the press, before the launch
row. The arm follows the cursor while notes are only being entered. Several
tracks at once is a restriction to lift later, when several MIDI devices can be
patched to separate tracks; such tracks will be realtime from the start. Tracks
added later are realtime until they are idle and buffered like any other. The Controller sends the Player the
live-input track whenever it changes (`SET_LIVE_TRACK`, in order with the
notes). The switch: the callback posts a request; the worker finishes the chunk
it is on and publishes the position S it stopped at; the callback plays FIFO
data up to S, then renders the track from exactly S, with no flush and no
crossfade (the state is continuous). S is about one lead ahead, so a note played
within one lead (85 ms) of a selection change is late by the remainder; a note
that reaches any other track is applied one lead late and never promotes it.

Input exists only now, so the realtime track is also the only one that hears the
live audio input (monitoring) or records; a `SampleTrack` that is neither selected
nor being recorded is buffered like the rest.

## Audio input

The same rule covers audio recording and input monitoring, and for the same
reason: live input exists only now. Today one capture stream feeds the Player,
which hands each block (through the monitor FIFO, one to two blocks of slack)
to the one monitoring `SampleTrack`, and a take is recorded on the one
recording track (`Controller::getRecordingTrackId()`); threshold arming waits on
a pre-roll ring in the Player. Under the one-live-track rule only the realtime
track monitors and records (a note track's Monitor is Auto or Off; a sample track's
Auto, In or Off, with at most one In), so a `SampleTrack`'s live-input voice, its position,
sends and effects always run in the callback; every other sample track plays its
clips from a FIFO. A running take pins the realtime track (see above). Recording stays aligned with what is
heard because the buffered tracks come out of the callback at the playhead, so
the measured round trip (playback delay plus capture delay) is unchanged.
Position stamps for a take use the playhead's checkpoint, not the sequencer's.

Nothing in this design lowers the input monitoring floor: capture period, the
monitor FIFO's slack and the playback period all add up in the callback, and
they are Stage 1.1 work (below), not buffering.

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

## Implementation progress

1. `TrackFifo` (`src/playback/TrackFifo.h`): chunks addressed by absolute
   position, one producer and one consumer without locks, silence with fades
   over a gap, slots released as the playhead passes them, `flush(origin)` for
   when the producer is idle (the epoch handshake with a running worker comes
   with the workers). A chunk is allocated and freed by the producer only.
   Measured on the way: block-size independence of a render is to rounding
   level, not bit-exact (see Verification).
2. Read before splitting `SongState::renderBlock()`: the scheduling loop does
   not only queue timed events. `RenderContext` already carries events across
   blocks (`updateFrameOffset()`), so notes, offs, aftertouch, stop-all, pitch
   slides and glides, azimuth ticks, global pitch slides and sample starts and
   stops can be queued ahead by adding the lead to their frame. But
   `applyRowCommands()` also changes track state directly, at schedule time:
   `0Lxx`/`0Pxx` (`setSendMain()`/`setAzimuth()`), `0E` extent (`setExtent()`)
   and the `YMxy`/`YAxy`/`YBxy`/`YZxy` glides (`glideSendMain()`/`glideSendA()`/
   `glideSendB()`/`glideAzimuth()`), and `applyTempo()`. With the sequencer one
   lead ahead those would be heard one lead early, before the notes they belong
   with, so each has to become a timed event on the track's queue. Today they
   take effect at the start of the block that holds their row (a row in a
   128-frame block: up to 2.7 ms off; in an offline render's larger block
   more), so making them sample-accurate changes the output of songs that use
   them, slightly, including `--render`. Songs without those commands render
   unchanged.
3. Timed control events (done): `RenderContext::TrackControl` timeline per
   track; `0Lxx`/`0Pxx`, the extent set and the `Y` glides are queued with the
   row's frame and applied by the track at exactly that frame
   (`LeafTrackState::applyDueControls()`, before notes starting on the same
   frame). The onset is now block-size independent (test). A voice still
   smooths a level change over the rest of the render chunk it lands in (the
   encoder's anti-click ramp), so the shape right after the onset depends on
   where the chunk ends; fixed by nothing here, noted for the lead-offset step.
   The song fixtures and `demo3`/`disco_test` use none of these commands.
4. The split (done): `SongState::renderBlock()` reads the content, calls
   `scheduleBlock()` (rows to queued events, no audio), then
   `renderScheduled()` (tracks, send bus, mixer, frame-offset carry). Behaviour
   unchanged; the suite passes as is.
5. Lead offset (done): `RenderContext::setScheduleLead()` adds the lead to
   the frame of everything the sequencer queues, so the output is the song
   delayed by the lead; test: a three-track song with a 4133-frame lead equals
   the unbuffered render shifted by it, silent before. Not yet covered: a
   level command (0Lxx etc.) differs slightly, because the voice's level ramp
   spans the render chunk it lands in and the chunk ends move with the lead -
   the ramp needs a fixed length before the buffered path ships; and the
   scheduler's synchronous track calls (transition stops, live launches) are
   not shifted by the lead yet.
6. Read before the workers: a worker cannot render a track against the one
   shared `RenderContext`. Its per-track timelines are keyed by track id, but
   three things are shared and block-relative: the frame origin
   (`updateFrameOffset()` moves every track's timelines at once at the end of a
   block), the song's pitch (`globalPitchCents()`, the global slides) and the
   tempo/tuning/scale (`getBpm()`, `setGlobalPitchTuning()`). A worker a lead
   behind the sequencer would read the sequencer's values. Chosen shape: one
   `RenderContext` per top-level track, owned by whoever renders the track,
   with its own frame origin; the sequencer broadcasts the shared items to
   every track's context as timed entries (a global pitch slide, a tempo or
   tuning change at its frame), so each track sees them at the right sample.
   Sequence: per-track contexts with the callback still rendering (output
   identical, tests as they are), then a synchronous chunk driver feeding
   `TrackFifo`s (test: equals the realtime sum), then the worker threads and
   the owner hand-over.
7. Per-track contexts (done): `SongState` keeps one `RenderContext` per
   top-level track (`contextFor(id)`, any track under it maps to its top-level
   owner) and renders each top-level track against its own;
   `render_context_` is the template holding the song-wide values, and every
   change to them (tempo, tuning, the song's pitch and its slides, transport
   jumps, the lead, the frame shift at the end of a block) goes to all of them
   through `forEachContext()`. Output unchanged (the suite passes as is).
8. The two gaps (done). The scheduler no longer touches track state at
   schedule time except through queues; the one thing left that was applied at
   the sequencer's moment was the tempo (`getBpm()`), now a timed entry
   (`addBpmChange()`, read at the frame it is used at), so a track a lead behind
   hears a tempo change when its notes do. A level or position command cuts
   the render call after it to 64 frames (`kControlRampFrames`), so the voices'
   ramp is a fixed 1.3 ms and not the rest of a chunk: the signal is the same in
   128- and 512-frame blocks and under a lead (tests), except when a block
   edge falls within 64 frames after the command. Continuous slides still
   step per render call, as before.
9. Synchronous driver (done): `SongState::setBuffered(true)` renders each
   top-level track into its own `TrackFifo` at the absolute position and sums
   the block from what the FIFOs hold at the playhead, chunk equal to the
   block, in the same call. Test: sample for sample equal (0.0) to the
   unbuffered render. Not on in `Player`; shared summing is
   `TrackState::sumChildren()`.
10. Lead and transport on one thread (done): `setRenderAhead(R)` pushes each
    track's chunk at position + R, so the output is the unbuffered render
    delayed by R (silent for the first R, sample for sample otherwise; the
    sequencer needs no lead of its own, because the chunk is made at the moment
    the playhead is R before where it sounds). A seek (`setPosition()`) drops
    what was rendered ahead from 64 frames after the playhead
    (`TrackFifo::dropFrom()`): the old audio fades out with no step, and the
    new position is heard a lead later, equal to the unbuffered render (test).
    Pause drops nothing; the tails ring on, as they do today, and the stop is
    heard one lead late. The FIFO is sized for the lead.
11. Published summaries (done): `TrackSummary` (voice counts, track info incl.
    nested tracks, active voices) per top-level track, published by whoever
    renders the track into a `TrackSummaryBoard` (an atomic `shared_ptr`;
    neither side waits) and read by the snapshot code. With buffered tracks
    `SongState::getVoiceCount()`/`getAllocatedVoiceCount()`/
    `getAllActiveVoices()`/`readTrackInfo()` read the boards, never the tree
    (`Player` calls `readTrackInfo()`). Clipping is held until a read, as a
    snapshot reports it. Test: same counts, meters and voices as unbuffered.
    Published every chunk for now; a cadence can come if it shows in the
    callback's time.
12. Control queue (done): `SongState::onTrack<T>(id, f)` runs a call on a
    track's state now when its tracks are not buffered or it is the realtime
    track (`setRealtimeTrack()`), else posts it to that top-level track's
    `ControlQueue` (one producer, one consumer, no locks), run by whoever
    renders the track at the start of its next chunk, so it is heard a lead
    later. `Player` routes live notes and pressure, note-off, stop-all,
    channel pressure, mute, solo, the sends, azimuth, the glides and the
    monitor stop through it (a note-on carries its resolved tuning, override
    and coordinate, and gets the instrument from the pool the chunk renders
    with). The realtime track is rendered in the callback at the playhead and
    its own pattern events are scheduled a lead later, so it stays in time;
    live calls reach it at once. Test: calls on buffered tracks are heard a
    lead later, with and without a realtime track. Not routed yet: removing a
    track's voices (`CLEAR_VOICES`, structural), the monitor input feed, the
    performance pushes, and the Player's choice of the realtime track (a
    `SET_LIVE_TRACK` event from the Controller).
13. Hand-off (done, one thread): with buffered tracks the sequencer queues into
    one context per top-level track and the renderer renders with its own
    (`feedRenderContext()`). Each block, before rendering, the renderer's
    context applies the song-wide changes made since (`globalOp()`: tempo
    set, tuning and scale when they change, transport jumps, the pitch
    offset's reset), then takes over everything the sequencer queued
    (`RenderContext::takeQueuedFrom()`, same frames: both are at the start
    of the same block) and shifts itself by the chunk after rendering.
    Every top-level track has both contexts before anything is queued
    (`ensureContexts()`), so a song-wide entry (a pitch slide, a tempo change)
    reaches all of them and a track added mid-song starts from the reference
    state. Test: tempo changes, a pitch slide and a seek give the same
    output as unbuffered (a seek fades the new position in over 64 frames).
    What a worker thread gets is exactly this: the ops, the entries, the
    chunk size.
14. Then: the worker threads (timer-driven; the epoch handshake for
    `dropFrom()` and `flush()`), the owner hand-over, per-thread real-time heaps.

## Transport

*Pause*: the callback gates the buffered tracks' read with a short fade and holds
the playhead; workers and the sequencer stop where they are, FIFOs keep their
data, and resuming plays it with no gap (realtime tracks pause as today).
*Stop/seek/restart*: the callback bumps the epoch (chunks of an older epoch are
ignored), flushes the FIFOs, the sequencer is repositioned at the playhead and
refills; buffered tracks are silent for about one chunk after a seek (sounding
voices cut with the fade), realtime tracks respond at once. This is the one
place a buffered track is invalidated, because a transport jump is not an
edit.

## Verification

- A buffered-versus-unbuffered test: the same song and events rendered with all
  tracks realtime and with all buffered, the worker driven synchronously (a
  test hook that runs a track's chunks on the calling thread, in order). With
  the chunk equal to the callback block this is sample for sample (the float
  order of the sum is kept identical). Measured: a song rendered in 512-frame
  blocks differs from the same song in 128-frame blocks in about 1 sample in
  100 by at most 6e-8 (a few float ulps, -144 dBFS), so with a larger chunk
  the comparison is to a tolerance of 1e-6, and a live buffered render is not
  bit-identical to `--render`'s (which keeps its own block size) - inaudible,
  but not zero.
- Both switch directions: output equal to the all-realtime render across the
  hand-over, at several positions, including a switch mid-note and mid-release.
- Underrun: a worker held back (hook) gives silence with fades, advances the
  position, and the next chunk lands at its absolute position (no drift).
- Start/stop/seek: pause-resume continuity; a seek discards stale chunks; a
  buffer kill drops FIFOs and never reads an old generation.
- Transport and `schedule()` unit tests: the sequencer's events at lead L equal
  today's block-relative ones shifted by L.
- Instrumentation: per-track FIFO fill (min/mean), underrun count and chunk
  render time, logged with `SYNTH_AUDIO_STATS` off the audio thread; the
  callback's worst case and underruns before and after, from the Stage 1
  tables in `docs/low-latency.md` on the same songs.

## Risks

- The sequencer ahead of the playhead changes every control path's latency from
  "next block" to "one lead" for buffered tracks; the realtime promotion is
  what keeps live playing at one period.
- The send bus, master performance effects and the decode stay on the callback.
  They are about a quarter of the heavy song's cost, so the best case is a
  callback near 10 to 20 % of the period, not zero.
- `rt_heap` is built around one real-time thread; workers need their own lists
  (or use plain `malloc` after warm-up, since a late worker costs a gap, not an
  xrun: worth deciding).
- A buffered track's voices are born on the worker, so voice start times round
  to a chunk's start unless the sub-chunk offset is kept (it is: events carry
  absolute positions and the worker renders from the chunk start with the
  existing in-block offsets).

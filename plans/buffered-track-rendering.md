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
tracks off the callback is where the margin is. (Mixer decode is not yet
measured separately: first thing to do, since it stays on the callback.)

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
transport state and no lock appears. The cost of `schedule()` alone has not been
measured; before building, add it to `CallbackStats`. If it is large, a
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

**Quantised launches less than one lead before their row.** Today a launch
applies on the first row of the next bar the callback has not yet rendered,
sample-exact. With the sequencer one lead ahead, a bar boundary within the lead
has already been scheduled. Proposal: a launch applies at the next boundary the
*sequencer* has not passed, which makes presses within 85 ms of a bar line land
on the following bar (today's cut-off is one period, 2.7 ms). To keep Live View
tight, treat a launch like live input: a `QUEUE_LAUNCH` makes its track
realtime until the boundary has passed, so its change is applied by the callback
at the boundary (the sequencer is not involved for a realtime track). Open
question for the reviewer: accept the late-by-a-bar cut-off, or require the
realtime promotion for launches? The latter costs CPU only while a launch is
pending.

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

*Buffered -> realtime*, when a track becomes the target of live input or a
`PLAY_NOTE`/`STOP_NOTE`/`NOTE_PRESSURE` arrives on it: the callback posts a
request; the worker finishes the chunk it is on and publishes the position S it
stopped at; the callback plays FIFO data up to S, then renders the track itself
from exactly S, with no flush and no crossfade (the state is continuous). The
live note is held in the track's control queue and applied at S, so the first
live note on a track not already targeted is up to one lead late. To avoid that
case the Controller tells the Player which track is the live target whenever
it changes (cursor to another track, a pad's track, arming, monitoring), so the
switch is made before the first note; an unarmed note-entry track on the
cursor is the normal case. An immediate fallback for the late first note:
none proposed; reviewer to say whether an audible 85 ms late first note on an
unselected track is acceptable.

A monitoring `SampleTrack` (live input monitoring), a track being recorded and a
track with a take in flight are always realtime: their input exists only now.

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
  test hook that runs a track's chunks on the calling thread, in order), must
  match sample for sample (floating-point order of the sum is kept identical).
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

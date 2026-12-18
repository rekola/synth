# Low-latency live playing

How long a played note takes to become sound, what the audio thread does to
keep that short, and how to measure it. The target is a 128-frame period at
48 kHz with two periods on ALSA (2.67 ms per period) without underruns.

## Setting the buffer

```sh
./build/synth --period-frames 128 --periods 2 song.xml
```

`--period-frames` (16 to 16384, default 256) and `--periods` (2 to 16,
default 2) are requests: ALSA may round them, and the real values are logged
at start ("Buffer: N frames x P periods at R Hz"; a mismatch is reported).
`--null-audio` honours them too, pacing blocks by the clock and counting a
block that arrives too late as an underrun, so the real `Player` loop can be
measured without a sound card.

## Rendering ahead

```sh
./build/synth --render-threads 2 --render-lead 2048 song.xml
```

With `--render-threads N` (on by default, see below) every track but those in the
*realtime set* is rendered by N worker threads a *lead* (`--render-lead`, in
frames, rounded up to whole blocks) ahead of the playhead and played from a
buffer; the tracks in the set are rendered in the callback as before. A track is in
the set while it is the selected track, the armed track (or the track a take
is pinned to), or a sample track that monitors the input (Monitor In, also when
another track is selected). It joins when that becomes true, not on its first
note, and leaves ten seconds after it stops being true and only when none of
its live notes still sounds, so it does not flip back and forth when you move
the cursor. Notes played live on a track in the set keep the short latency
above, and the rest of the song is heard one lead late (2048 frames is 43 ms at
48 kHz), which also keeps a busy track from causing an underrun. Moving the
selection, arming or monitoring moves the work over without a gap, and
without the callback waiting for any worker: a worker still busy with the
track after a whole lead costs a counted late block instead. Every live note
source (every Launchpad, MIDI input, the keyboard, the chord player, auditions)
plays the selected track. A live note for a track outside the set, in the one
frame the cursor is ahead of the selection, is heard a lead late, and the track
joins the set. Changes to a track outside the set (a Launchpad control on
another track) are heard a lead later too. The default is `--render-threads auto` (`--render-threads 0` turns it off): it picks the count from the cores the process may use
(affinity and container limits count): two cores stay free for the callback and the UI,
at most four workers, none on a single core (`suggestedRenderWorkers()`). A track is never
split between workers, so more threads than heavy tracks gain nothing; if gaps remain, a
longer `--render-lead` helps more than more threads. The lead and thread
priorities are still being tuned; `docs/glossary.md` has the terms.

## Where the time goes

From a key or MIDI note-on to sound, on ALSA (frames at 48 kHz, period P):

| Step | Cost | Notes |
| --- | --- | --- |
| MIDI device and driver | about 1 ms for USB | Outside this program. |
| MIDI read on the UI thread | wake-up, then the UI's handler | The UI thread reads MIDI (`midi/`), so a note waits for whatever the UI loop is doing: a redraw delays it. Not measured here. |
| Hand-off to the audio thread | microseconds | A lock-free push on `MessageQueue` and an eventfd the audio thread polls. |
| Wait for the next callback | 0 to P (mean P/2) | The audio thread applies the note in the callback that follows (`Player::play()` drains events before it renders), so it sounds in the first block rendered after it arrives. |
| Render | well under P | See the measurements below. |
| Device buffer ahead of it | about (periods - 1) x P | The data already queued plays first. |

For 128 x 2 that is roughly 1.5 periods on average and 2 at worst: 4 ms to 5.3 ms,
plus the MIDI and UI steps. The floor on ALSA is one period of waiting
plus one of queue, so a smaller period is the only lever, and it is limited by
the worst callback (below).

PulseAudio and PipeWire are reached through ALSA's plugins (`pw:` devices and
the default device): this program has no native Pulse backend. Both add their
own buffering and a mixing stage on top of the numbers above. PipeWire can be
configured to run at 128 frames; PulseAudio's server buffer is normally tens
of milliseconds and is not something this program can shrink. If the server
cannot reach the target quantum, the latency is the server's, and nothing here
works around that. None of this was measured: the build machine had no sound
device or audio server.

## What the audio thread does and does not do

- It runs under `SCHED_FIFO` when the system allows it (rtkit is not used),
  else with a raised nice value; the log says which. Memory is locked only
  where `RLIMIT_MEMLOCK` is unlimited, and malloc is told not to trim or
  mmap-and-return memory. Denormals are flushed to zero.
- The render workers (see "Rendering ahead") run below whatever the audio
  thread was actually granted: `SCHED_FIFO` one step under it (at most 60) when
  it has FIFO, nice -5 under a FIFO of 1, a few steps nicer than a nice value
  it got, ordinary scheduling when it got none. So a worker never delays the
  callback on a core they share and is never above it when the request for 70
  was refused. The log says what each thread holds, once. They use malloc, not the
  real-time heap: the callback never calls malloc, so they cannot hold it up.
  What crosses between them is safe both ways: a block the callback made and a
  worker frees goes back to the heap's lock-free return stack, and a block a
  worker made and the callback frees (a chunk, once played) is handed to the
  heap's janitor thread, which does the real `free()`.
- Handing a worker a job is a store into its queue. A worker that is running
  picks it up without being told; one that is asleep is woken with one
  non-blocking `eventfd` write, once, however many tracks' jobs follow (it
  runs everything queued before it sleeps again), so the callback makes about
  one system call per sleeping worker per block and none per track. It never
  waits for a worker: a full queue skips the chunk and counts it.
- `new` and `delete` on that thread are served from the real-time heap
  (`util/RtHeap.h`): free lists over memory mapped and touched ahead by a
  janitor thread. A request it cannot serve (larger than 512 KiB, or a burst
  past what is stocked) falls back to malloc and is counted as a miss.
- It never waits for a worker. A track-tree rebuild or a new block size is
  not a reason to wait: a job holds shared ownership of the FIFO, summary,
  control queue and context it writes to, so dropping them from the song state
  leaves a job already posted filling objects nobody reads. Clearing a track's
  voices detaches its state and a background thread (`util/Retire.h`) destroys
  it once the jobs posted for it have finished; a closed buffer's whole state,
  with its worker threads, goes the same way.
- Control work before a due block is bounded. When the device wants a block
  the event drain stops after a quarter of the period (the rest waits one
  block, in order; the queue stays raised so the next wait returns at once)
  and the snapshots wait for the one sent after the block. A buffer's first
  use builds its state (tracks, send bus, worker threads) on a thread of its
  own, and the events that need it wait with those behind them.
- A sample clip whose tempo or pitch differs from the song's is stretched by a
  thread of its own (`model/SampleVariants.h`). A launch stops what was
  sounding, as every launch does, and the clip comes in when the audio is
  ready, as far into it as the time that passed, so it stays on the grid; a
  stop or a newer launch for the voice replaces a waiting one. Offline renders
  and tests build it in line.
- Playback is written without blocking (`audio/PlaybackWriter.h`): the PCM
  is opened non-blocking, readiness is read through ALSA's own revents decoding
  and needs a period of room, the frames a device did not take stay for the
  next call (the song never advances twice for one block), and an underrun or a
  suspend is recovered a bounded number of times per call, never by sleeping.
- Events from the UI arrive on a lock-free queue. The open buffers are looked
  up in an immutable directory the UI publishes (`BufferDirectory`), with a
  hazard pointer, not under the Controller's mutex. Posts to the UI go through a
  lock-free hand-off to a forwarder thread.
- A seek asks the content's `SeekIndex` for the pitch offset and tempo at
  the new position (binary search); only a position past its horizon of 16384
  rows replays the arrangement from the start.

Still true: a callback allocates (about 530 times per block on the heavy test
song), served from the pool in constant time; the song's own `Song::Edit`
publication frees on the UI thread; the first block after a song starts
builds voices and takes tens of milliseconds (see below).

## Reading an XRUN report

The log line after a playback xrun splits the time between two writes into the
loop's control work, the wait for the audio thread to run, the render, and the
hand-over of the block to the device, and names the largest. `SYNTH_AUDIO_STATS`
also gives `control_max_ms` and `write_max_ms`, and `late_chunks` counts the
workers' late chunks separately from the xruns.

## Measuring

`SYNTH_AUDIO_STATS=<file>` makes the audio thread record, per callback, its
wall-time duration against the period, and a reporter thread logs a line a
second and a final summary: callbacks, mean, p50/p99/p99.9, max, the maximum in
thread CPU time (a wall time far above it was spent not running), a histogram
in percent of the period, late starts, underruns as the backend counts them
(ALSA's `-EPIPE`, `NullAudio`'s modelled one), and the heap counters.

When the device underruns, the audio thread says why in the log, right after
the backend's own "XRUN (playback)." line (at most one report every two
seconds; a burst is one). The gap between two writes to the device is what its
queue has to cover, so the report splits it into the time before the callback
began (the thread woke late or was busy outside rendering: scheduling or CPU
contention) and the time inside it, and the latter by CPU against wall time: a
render that is mostly CPU is simply too heavy (with how much of it was on
tracks rendered on the audio thread itself), one that is mostly wall time was
preempted or blocked. It also says whether the render workers were late in that
block. Input overruns are not playback xruns and get no report.

With rendering ahead (see above) the summary also counts:

- `late_chunks`: blocks where a worker had not delivered a track's sound by the
  time the playhead reached it (that track had a gap, with a short fade at its
  edges), and `late_recovered`: blocks where it was so late that the block
  before had its tail faded out, though the chunk then came in time and nothing
  was missing. `late_by_track=[id:holes/recovered ...]` says which tracks.
- `worker_overflows`: jobs dropped because a worker's queue was full (the audio
  thread never waits for it).
- `worker_chunks`, `worker_render_mean_ms`/`_max_ms`: what a chunk costs a
  worker, from the job's start to its filing in the track's buffer;
  `worker_turnaround_max_ms`: from the callback posting it to that, a busy
  worker's wait included, to be read against `lead_ms`, which is all a chunk has;
  `turnaround_over_quarter_lead` and `_half_lead` count the chunks that took
  that much of it.
- `realtime_tracks`, `realtime_tracks_max`, `realtime_mean_ms`/`_max_ms`: the
  tracks the callback itself renders at the playhead (see "Rendering ahead") and
  what that costs it per callback.

Any growth in the late counts means the lead or the thread count is too
small for the song; the program also logs it, at most every five seconds.

While input is wanted (a take, a threshold arm or a monitoring sample track)
the summary also counts the reads of the input (`capture_reads`), the longest
one with what is done with it (`capture_max_ms`) and the input the device lost
because it was not read in time (`capture_overruns`: ALSA's `-EPIPE` on the
capture stream, WASAPI's data discontinuity flag; `NullAudio` has no input).

`tools/rtbench/` has a song generator (`make_heavy_song.py`; `--tracks 12` is the
"heavy12" below, `--track-effects` wraps each track in a chorus and a
compressor) and `synth_rtbench` (`-DSYNTH_BUILD_BENCH=ON`), which renders block
by block on a registered audio thread with no clock and lists the allocation
sites with `--sites`; `--split` also says, per track, how long its voices took
and how long the effects wrapped around it did.

`tools/rtbench/measure.py` runs the real `Player` loop for a fixed time in
several modes and prints one line each (callback mean, p99, p99.9 and max as a
share of the period, underruns, late chunks, the workers' cost against the
lead). On a machine with a sound card, this is the measurement that matters:

```sh
tools/rtbench/measure.py --seconds 40
```

It uses the system's default ALSA device at 128 frames x 2 periods and compares
`off` (everything in the callback) with `on:1` (tracks rendered ahead, one
track at the playhead); `--modes off,on,on:1,on:2,on:4` picks others,
`--playback-device NAME` another device (see `--list-devices`), `--null-audio`
the clock-paced one the tables below were made with. `--realtime-tracks N` is
the option behind `on:N`: it keeps the first N tracks in the realtime set
whatever is selected. Each track in the set costs the callback about 0.1 ms on
the heavy song (`realtime_mean_ms` and `realtime_tracks` in the summary).

### Monitoring the input

A monitored input goes capture device -> `Player::pushMonitoredInput()` -> a
`dsp::MonoFifo` -> the sample track's monitor voice -> the output, so what you
hear is late by the capture device's delay, the FIFO's slack, one block of
rendering and the playback device's queue. The FIFO is trimmed to two blocks
after each push and one block is pulled per render, so it adds between one
and two blocks (at 128 frames and 48 kHz, 2.7 to 5.3 ms). This has not been
measured end to end on hardware; the figure above is the design's, not a
measurement. `tests/RealtimeTests.cpp` checks that, once warm, a monitored
input never reaches `malloc`. A monitoring sample track is in the realtime set, selected or not, so its
input is played in the callback it is read in. A threshold arm pins the
selection on its track, and so does the take it starts.

### Results

Null audio, headless, 40 s each, the build machine (a shared VM whose
scheduler stalls the process for 10 to 50 ms now and then, so maxima and
underrun counts are inflated; percentiles are more telling):

| Song | Period | mean | p99 | p99.9 | max | over period |
| --- | --- | --- | --- | --- | --- | --- |
| light (1 track) | 128 | 0.13 ms (5%) | 0.26 ms | 1.2 ms | 3.1 ms | 2 of 14911 |
| heavy12 (12 voices x 6 chords) | 256 | 2.09 ms (39%) | 4.1 ms | 6.9 ms | 31.8 ms | 12 of 7431 |
| heavy12 | 128 | 1.17 ms (44%) | 2.0 ms | 4.1 ms | 33.1 ms | 33 of 14896 |
| heavy (24 tracks) | 256 | 3.91 ms (73%) | 6.9 ms | 11.6 ms | 52.8 ms | 391 of 7388 |
| heavy | 128 | 2.22 ms (83%) | 4.1 ms | 6.9 ms | 26.8 ms | 2478 of 14858 |

The first second of every run has one callback of 25 to 50 ms: the first blocks
of a song build its voices and fill the heap. After that the worst callback on
heavy12 at 128 frames is 2.0 to 3.1 ms, 75 to 115 percent of the period.
`heavy` does not fit the 128-frame period on one core at all; it is a stress
song, far past what the real songs need (real songs in `songs/` use 2 to 5
percent of a 128-frame period).

Rendering ahead (`measure.py --null-audio --seconds 40`, heavy12 at 128 frames,
the same machine), the callback as a share of the 2.667 ms period:

| Mode | mean | p99 | p99.9 | max | underruns | late chunks |
| --- | --- | --- | --- | --- | --- | --- |
| everything in the callback | 30 % | 76.8 % | 129.1 % | 693.6 % | 149 | n/a |
| rendered ahead, none live | 6 % | 13.6 % | 64.6 % | 133.8 % | 14 | 0 |
| rendered ahead, 1 track live | 9 % | 19.2 % | 54.3 % | 120.8 % | 9 | 0 |
| rendered ahead, 2 tracks live | 11 % | 27.1 % | 54.3 % | 345.1 % | 19 | 0 |
| rendered ahead, 4 tracks live | 15 % | 38.4 % | 91.3 % | 390.1 % | 32 | 0 |

The maxima and the underruns are the VM's scheduler (a callback's wall time
against its CPU time, and underruns in seconds whose slowest callback was
well under the period), and the first callbacks of the song. A worker's chunk
takes 0.06 ms on average against the lead's 42.7 ms.

### Where a block's time goes

`synth_rtbench` splits a block into rendering and summing the tracks, the send
bus's `process()` and the mixer's `encode()` (cardioid stereo decode), and what
is left over is the sequencer (scheduling, row commands) and the mixer reset.
128 frames (2.667 ms), 3000 blocks, mean / p99 / max in ms:

| Song | all | tracks | send bus | decode | rest (sequencer) |
| --- | --- | --- | --- | --- | --- |
| heavy12 | 0.884 / 1.52 / 6.06 | 0.855 / 1.46 / 6.02 | 0.026 / 0.052 / 2.12 | 0.0006 / 0.0009 / 0.023 | about 0.004 mean |
| heavy (24 tracks) | 1.937 / 3.31 / 8.15 | 1.899 / 3.25 / 8.12 | 0.030 / 0.067 / 0.28 | 0.0008 / 0.0014 / 0.021 | about 0.008 mean |

So 97 to 98 % of the mean block is the tracks (voices, per-track effects and
the sends' own encoding, which happen inside them), the send bus's processing
is about 1 %, the cardioid decode is nothing, and the sequencer is under half a
percent of the period. Rendering the tracks ahead of the playhead would leave a
callback of about 1 to 2 % of the period plus the FIFO summing, which is not yet
measured; the binaural decoders (MagLS, legacy) are not in this table either.
(The first-stage figure that the bus is a quarter of the cost counted the
sends' encoding inside the tracks.) These maxima include the VM's scheduler
stalls.

## What still runs on the audio thread

- A `BATCH_END` applies its whole batch at once: batches are atomic so launches in one land in the same bar, so they are bounded by what the UI sends, not split.
- The first note on a buffer that has no state yet waits for the state to be built on another thread (tens of ms) instead of stalling every block; blocks keep flowing meanwhile.
- A new mixer (decoder, filters) is built on another thread and swapped in at a block boundary.

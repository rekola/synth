# Audio follow-ups

## Buffered playback and monitoring

Use [the latency guide](../docs/low-latency.md) as the baseline.

- Run `tools/rtbench/measure.py --seconds 40` on hardware. Check the default lead and worker count against late chunks and XRUNs. Measure the selected track’s pattern voices before reconsidering the shelved per-node worker design.
- Align meter, voice-count and clipping summaries with audible playback using their render positions.
- Measure monitoring latency end to end and determine how much FIFO slack clock drift requires. Audit a whole take with fake input, including RecordEvent copies, the threshold ring and AudioAPI::record().

## Pitch transitions

Listen to SF2 trombone and choir slides, compare guitar speeds over different intervals,
and check whether hammer-off needs a different profile in PitchArticulation.h. Measure
real-time overhead. For failures, trace slot identity, target pitch, attacks and the
event and landing samples against the intended chord.

## Modulation

- Tune the aftertouch pressure floor on hardware. Check the FM index range and whether the resonant filter envelope should use the corrected modulation path.
- Evaluate group and percussion routings, biquad filters, per-note vibrato and tremolo commands, azimuth, sends and effect parameters. Keep per-voice sources out of shared track parameters.
- Consider note envelopes, random values, step sequences and linked controls. Audio-derived sources need defined ordering or delay independent of worker count. Rate modulation must preserve seek behavior.
- For each destination verify audible output, deterministic seek and loop behavior, unchanged zero-depth renders, block-size independence and allocation-free evaluation.

## Spatial placement

- Spatial modes: `kSpiralFull` (6) and the oscillator array's `spread` against
  its slot are by-ear values, as is the 20 cent cap.
- Spatial modes: native pan on percussion and the arc presets may double the key
  table and the arc; check by ear with FluidR3, which this container lacks.
- To settle at the end: which slot a drum or a live note takes on the ring. The
  slot is the `NoteCoordinate` column, which each source fills its own way: a
  pattern note its authored column; keyboard, Launchpad note mode and MIDI the
  lowest free column; and the Launchpad step-grid audition (the sound played
  once when a step is switched on in the step view) the note value, because
  `PLAY_NOTE` and `STOP_NOTE` also use that column as the voice key and a step
  press has no pattern column its release could find. So on a track set to
  `ring`, one drum can sit at three different points: auditioned from a step,
  played on the pad, and played back from the pattern. A kit on `auto` uses its
  key table and ignores the slot, so this matters only for a percussion track
  set to `ring`. One idea: the pad's offset in the 4x4 rack (note - 36, 0 to 15)
  as the slot in the audition and on the playing surface. That makes the first
  two agree but not the playback, which would still use the pattern column; a
  consistent answer needs the percussion slot to come from the note value in the
  placement itself, or the voice key to be separate from the slot. Pitched tracks
  have no rack to take an offset from.

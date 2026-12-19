# Time signatures and bars

## 1. Rows, beats and bars

In synth a row is a sixteenth note. A time signature n/d is stored as its
numerator and denominator and gives whole rows:

- rows per bar = n x 16 / d
- rows per beat = 16 / d, or 3 x 16 / d in a compound meter

The synth treats a meter as compound when its numerator is a multiple of 3
above 3 and its denominator is 8 or 16 (6/8, 9/8, 12/8, 6/16, ...): its beat
is then a dotted note of three units, as usually counted. Every other meter
counts its units, one beat for each: 3/8 and the meters over a quarter or
longer. This is the rule the synth applies, not a claim about how every such
meter is felt: 6/4, for one, is often felt as two beats of a dotted half, but
the synth counts six quarter-note units (4 rows each, 24 rows a bar) and
sounds the metronome on each; only meters over an eighth or a sixteenth
are grouped in threes.

The denominator is therefore 1, 2, 4, 8 or 16, and the numerator at most 32.
Anything else (`2/3`, `100/4`) is refused wherever a signature is typed.

The table is what the synth does with each signature:

| Signature | Rows per bar | Rows per beat |
|---|---|---|
| 2/4 | 8 | 4 |
| 3/4 | 12 | 4 |
| 4/4 | 16 | 4 |
| 5/4 | 20 | 4 |
| 3/8 | 6 | 2 |
| 6/8 | 12 | 6 |
| 7/8 | 14 | 2 |
| 9/8 | 18 | 6 |
| 12/8 | 24 | 6 |
| 6/4 | 24 | 4 |

3/4 and 6/8 are both 12 rows and differ in how they group them: three beats
of 4 rows in 3/4, two of 6 in 6/8. The metronome and the beat accents follow
the beat: the metronome clicks on every beat, the first beat of the bar
accented, and the pattern editor marks the bar start and each beat start. A
beat is always a plain division of the bar into equal beats, which is the
synth's whole accent model; a grouping such as 3+2 in 5/4 or 2+2+3 in 7/8 is
outside it. 7/8 is seven beats of two rows with no mark where the groups
change, so the grouping is not shown or clicked and has to be written into
the notes themselves (their velocities, say).

## 2. The song's time signature

A song has one time signature, 4/4 unless it says otherwise, saved as an
attribute of `<song>`:

```xml
<song tempo="90" timeSignature="3/4" ...>
```

Nothing is written for 4/4.

`set-time-signature` asks
for it; the prompt is filled with the current one, so Enter alone changes
nothing. The *Song Settings...* page (`song-settings`, Song menu) shows it with the key, scale, tuning,
launch quantization and tempo, and sets them together. The arrangement counts its bars in it from row 0 (until a change, below): the arrangement
grid (one row per bar), the bar and beat accents in Arrangement view, where
clips and stops are placed, how an arrangement recording is rounded to bars,
copy-to-clip rounding in Arrangement view, and the arrangement's length. The
info line shows the signature in force next to the tempo.

Changing it moves no content: arrangement content is positioned by absolute
row, so only how rows are grouped into bars changes, never when anything
sounds.

### Changes in the arrangement

The song's signature holds from row 0 until the first **signature change**:
an object of the arrangement (like a clip instance) that says that from its
row on, bars are counted in a new signature, from that row.

```xml
<arrangement>
  <signature row="112" timeSignature="12/8"/>
  <signature row="136" timeSignature="2/4"/>
```

Bars are numbered straight across the changes (`ArrangementBars`,
`Song::getArrangementBars()`), so a 12/8 bar in a 2/4 song is one bar, number
13. A change belongs on a bar start of the bars before it; one that is not cuts
the bar before it short. The arrangement grid writes each change in its header
at its bar (`3/4`, next to the locators and tempo changes `♩90`).
In Arrangement view, `set-signature-change` sets one at the bar under the
cursor, `set-tempo-change` does the same for the tempo and
`clear-arrangement-changes` removes both there (Song menu). Recording a live
show writes them (scenes.md section 3).

## 3. The running signature

The transport has its own idea of the bar, used for everything that happens
"on the next bar": queued launches (unless the song has a launch quantization,
`set-launch-quantization`, which makes them wait for the next multiple of that
many rows from the bar origin instead, whatever the signature), stops and returns to the
arrangement, the ZBxx pattern break (which jumps to a row of the next bar),
the metronome, and the quantization and length of clip takes.

By default that is the song's. Launching a scene that has a time signature
sets the **running signature**: the transport counts bars of that signature
from the launch bar (its *origin* row) onward. Rows before the origin keep
the song's bars, so the launch bar itself is a bar start of both. The song's
own signature and its changes are untouched, so a scene never re-bars the
arrangement; recording a live show with Record Arm on writes the scene's
signature into the arrangement as a change.

The arrangement's signature changes (above) apply under it: while a scene's
running signature is active it counts the bars; Back to Arrangement returns
to the arrangement's at that row.

The running signature ends when:
- another scene with a time signature launches, which replaces it; or
- Back to Arrangement is used for every track (`back-to-arrangement`), which
  hands the bars back to the song's on the next bar, or at once from a
  stopped transport.

It stays through stopping the scene's clips, stopping the transport and
single-clip launches. It is **saved** with the song, with its origin:

```xml
<song ... transportTimeSignature="3/4" transportBarOrigin="112">
```

and is active again when the song is loaded.

A scene without a signature leaves the running one alone. Such a scene is
shown and edited in the running signature, which is also what it plays in.

## 4. Which bars each part uses

| The arrangement's bars (the song's with its changes) | The running bars (else the arrangement's) |
|---|---|
| Arrangement grid and its bar numbers | Applying queued launches and stops on the bar |
| Arrangement-view row accents | Pattern break (ZBxx) |
| Placing clips and stops into the arrangement | Metronome click and accent |
| Recording into the arrangement | clip take quantization and length |
| Rounding for copy-to-clip in Arrangement view | Transport position display |
| Arrangement length | Info line signature |

Live View's pattern editor accents come from the scene itself: its own
signature, else the running one.

## 5. Timing

A launched scene's tempo and time signature are applied by the audio thread,
together with its clips. The press sends one event with the scene's tempo and
signature next to the clip launches; the audio thread holds it until the bar
line (or the first row played, from a stopped transport) and then, in the same
row, starts the clips, changes the tempo and starts counting bars in the new
signature. A press from the terminal and from a Launchpad take exactly the
same path (`ClipPlayer::launchScene()`), and the delay between a press and
the UI noticing it makes no difference as long as the press is before the bar.

The UI's own copies - the song tempo it shows and saves, the running
signature it quantizes takes by - are updated from the next snapshot the audio
thread sends after the change, so they can trail it by one frame (about
16 ms). Nothing the audio thread does reads them. A tempo edited since the
launch is not overwritten by an older snapshot, and an unrelated edit does not
put a scene's tempo back.

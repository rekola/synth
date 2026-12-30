# Pattern effect commands

A pattern row's effect column holds a 4-character command: a 2-character
mnemonic followed by a 2-digit hex argument (or two separate hex nibbles,
where noted) - e.g. `ZB00`. Character validation in the editor is
permissive (any letter, not just the mnemonics below), but only the
commands in the per-note and "Other implemented" tables below actually do anything during playback.
Anything else is accepted and stored but is *invalid* (`Command::isValid()`):
the pattern editor shows it in red and playback skips it. Invalid are an
unknown mnemonic, a planned one, a device digit other than `-`/`0` on a
device command, an argument with a `-` left in it, and `ZTxx` below `20`.

The effect column follows the tracker tradition described in the README. The
mnemonic's first character is either `Z` (a global command, not
scoped to any one track - `ZBxx`/`ZTxx` below), `Y` (this engine's own
reserved namespace - see below), or a device index (a digit `0`-`9`, then a letter `A`-`X` once the digits run out): how far up *this*
track's own ancestor chain the command actually targets (Group/Effect
tracks, not a flat per-track device list - the equivalent traversal this
engine's own track hierarchy actually offers). `-` (stored internally as
`0`, an accepted synonym for it - `Command::updateData()`) means the
track itself, `1` its parent, `2` its grandparent, and so on further up
the tree. Nothing beyond `-`/`0` is implemented yet - typing `1`, `2`, …
is accepted and stored (nothing rejects it) but currently behaves
exactly like `-` at playback, since nothing reads it yet. Every command
below is written with `-`, the form to actually type for a command that
doesn't (yet) target anything upstream.

`Y` is reserved as this engine's own namespace for a genuinely new
concept, not yet meaningful as a first character anywhere else in this
scheme. It works the same way `Z` already does for global commands: as
the first character, it replaces the device-index digit entirely,
opening a whole separate letter space where the *second* character is
free to mean anything - including reusing a letter already spoken for
elsewhere (`L`/`M` below, for instance), since the first character
already tells the two apart unambiguously - rather than hunting for a
single scarce free letter inside the crowded device-index namespace
every time a new idea needs one.

**Source** below says where the second character (the action letter)
came from - checked deliberately for every command in this table, not
just guessed.

## Where commands are read from

Playback reads a row's commands from two places, in this order
(`SongState::applyRowCommands()`): the track's own background pattern
in the arrangement, then a placed clip's own pattern at the row the clip is
supplying. So automation recorded into the background keeps playing
under any clip, and a clip's own command wins where both set the same
thing on the same row. `ZBxx` (pattern break) works from either, and
does the same wherever the clip is played from.

## Per-note commands

These work in a note column's local fx column as well as in the effect column.
The fx column sits after the delay column, is always shown, and holds three
characters: the command without its device-index digit, which is always an
implicit `-`/`0` there (so a note's `R24` is the row command `-R24`). A
character that is not set is `.` in the file and `·` on screen. It is
stored on the note (`fx` attribute, `---` when unset) and edited like the
effect column; Delete/Backspace clear all three characters of the current cell; Clear Cursor clears them for every note under
the cursor (user-interface.md, The cursor's height and the edit step). Typed in the effect
column a command acts on the whole track, in a note's fx column on that note
alone. Any other command typed in the fx column is stored but does nothing.

A cell can carry fx with no note: it starts and stops nothing and the fx acts on
its column, which a note-less cell has to be able to do for a command that
carries on from an earlier row. `Gxx`/`G00` there sets or repeats that column's
glide rate, `Hxx`/`H00` its overtone glide rate, and `Rxy` retriggers the column's last note; the others (`P`, `W`,
a tuning correction, fine or coarse) need a note to belong to and do nothing. Such a cell is
saved as a `<note>` with an `fx` attribute and no text.

| Command | Description | Source |
|---|---|---|
| `-Pxx` | Set azimuth to an absolute position (as a note's fx: that note's azimuth alone) - `xx` maps linearly from -90 degrees at `00` through +90 at `FF`. | Renoise (adapted) - matches Renoise's own `Pxx` "Track Pan" exactly, `xx` meaning included (`00`/`80`/`FF` = left/center/right), but that's a real, inherited limitation: it only reaches half this engine's own 360-degree azimuth range (the front hemisphere), since Renoise's own panning has no "behind" to reach in the first place. |
| `-Rxy` | Retrigger - re-fire every note still playing on the track (as a note's fx: only that note) every `y` ticks (12 ticks/row; `y=0`, or an interval reaching the next row, adds nothing) with volume factor `x` applied to each retrigger: `0`/`8` no change; `1`-`5` lower the original volume by 3/6/12/25/50%; `6`/`7` cumulatively lower by 33/50%; `9`-`D` raise it by 3/6/12/25/50%; `E`/`F` cumulatively raise by 50/100%. | Renoise (`Rxy`) |
| `-Wxx` | Set ambisonic extent - the source's physical half-width in meters (`SphericalPosition::extent`, 0 = a point source). `xx` maps linearly from 0 m at `00` up to 8 m (`Command::kMaxExtentMeters`) at `FF`. As a row command it sets the track's extent for the notes that start after it (voices already sounding keep theirs); as a note's fx, that note's extent alone. Extent is also how far a track's notes are spread around its position (`docs/spatial.md`). | Renoise (adapted) |
| `+hh` / `-hh` | Fine tuning correction - add (`+`) or take away (`-`) `hh` to that note's pitch, in sixteenths of a cent: two hex digits, the first whole cents and the second sixteenths, so `+10` is 1 cent, `+A8` 10.5 cents and `+01` 1/16 cent. The range is 0 to 15 15/16 cents (`FF`) either way; `+00` marks a note as tuned that needs no correction. Only a note's fx can carry it: it is a property of one note, and the sign takes the place of the mnemonic. Written by `apply-just-intonation-region` (below), which gives every pitched note the correction that brings it to its gamut note's just ratio, rounded to the nearest sixteenth of a cent (the song's scale names the gamut; live and recorded notes get it too; nothing in a scale without one). Transposing a tuned note gives it the correction for its new pitch; `clear-tuning-correction-region` removes them. | Tracker finetune (ProTracker `E5x`, Impulse Tracker `S2x`), adapted: a byte in sixteenths of a cent instead of a nibble in 1/8 semitone, which is too coarse for microtonal tuning |
| `>hh` / `<hh` | Coarse tuning correction - raise (`>`) or lower (`<`) that note's pitch by `hh` whole cents (two hex digits, up to 255). Like the fine correction only a note's fx can carry it and the symbol takes the place of the mnemonic; a note has one fx, so it carries a fine correction or a coarse one, never both. `apply-just-intonation-region` writes it only where the fine correction does not reach (12-, 19- and 24-EDO, where some ratios lie 20 to 35 cents from their key), rounded to the nearest cent; a correction over 255 cents is never clamped, the note is left untuned and the command says how many. The other tuning commands (`clear-tuning-correction-region`, transposing, `-Gxx`) treat both kinds alike. | The fine correction (`+hh` / `-hh`) under another symbol and in whole cents |

## Other implemented commands

| Command | Description | Source |
|---|---|---|
| `ZBxx` | Pattern break - when this row ends, jump to row `xx` (hex, from 0) of the next bar instead of playing on; past the bar's end it lands on the bar's last row. `ZB00` starts the next bar from its first row. Ends a scene early: on a clip's last row it keeps the clip bar-aligned, and a queued launch or stop fires on that bar. A launched clip keeps its own place (the live clock doesn't follow the jump), so a clip shorter than a whole number of bars still loops in step with the others. On a bar's last row `ZB00` changes nothing. | Renoise (`ZBxx`), adapted: a bar stands in for its pattern |
| `-Lxx` | Set Volume (Send Main) - an absolute level: `xx` (0-255) maps linearly in dB from -80dB up to 0dB/unity at 255, applied the instant this row starts and reaching every already-sounding voice too. | Renoise (`Lxx`, "Track Level") |
| `ZTxx` | **Use a tempo change in the arrangement instead** (`set-tempo-change` in Arrangement view, `<tempo row bpm/>` in the file): it is one object at a row, shown in the arrangement grid and the info line, and recording a live show writes it; `ZTxx` is for a tempo that has to travel inside a pattern or a clip. Set the tempo to `xx` BPM (hex: `78` = 120), from this row on - the row itself is already the new length, and every other command on it (a slide's ramp, say) times itself by it. A tempo change in the arrangement (the same effect) comes first on its row and a `ZTxx` on that row wins over it. Global like `ZBxx`: from any track, read from the background and from a placed clip like any command, and from a launched clip on a track Live View has taken over (whose other automation doesn't apply). `20` (32 BPM) to `FF` (255 BPM); below `20` it does nothing. Of several on one row, the last track in the song wins. It changes the tempo playback runs at, not the song's own tempo, which stays where playing from the start begins (the info line shows the playing tempo while the transport runs): a seek or restart recomputes it from the arrangement up to that row - the last `ZTxx` or arrangement tempo change before it, else the song's tempo - and a pattern break keeps it. Editing the song's tempo still applies at once. | Renoise (`ZTxx`), adapted: the song's tempo is a starting tempo the command never changes, as in classic trackers' tempo command, so a song plays the same each time from the top |
| `YMxy` | Set Volume (Send Main) with an explicit glide, timed the same way a live Launchpad fader glide already is - wall-clock seconds, unaffected by tempo (a fader press's own velocity-driven speed has nothing to do with it). `M` for **M**ain. `x` (0-15) is the target, a send position: `0` is off, `1` to `F` go from -42 dB in 3 dB steps up to 0 dB (unity) at `F` - the same 16 levels the Launchpad send faders and the clip grid's dials rest on; `y` (0-15) is the glide's own duration, exponential in seconds: `duration_seconds = kMinFaderRampSeconds * (kMaxFaderRampSeconds / kMinFaderRampSeconds) ^ (y / 15.0)` - `y=0` the fastest (0.03s), `y=15` the slowest (8s), so both a near-instant move and a slow fade keep useful resolution. Recorded automatically by a Launchpad Volume/Send Main fader press (`LaunchpadManager::recordFaderAutomationIfArmed()`) - into the take's clip during a clip take, else into the arrangement's background; hand-typing works the same way. | Classic tracker (IT) - Impulse Tracker's own `Mxx` sets channel volume directly, the same concept. |
| `YAxy` | Send A's own equivalent of `YMxy` - same encoding, targeting Send A instead of Volume. `A` for Send **A**. | Own |
| `YBxy` | Send B's own equivalent of `YMxy` - same encoding, targeting Send B instead of Volume. `B` for Send **B**. | Own |
| `YZxy` | Set azimuth with an explicit glide, timed the same way `YMxy`/etc. are - wall-clock seconds. `Z` for a**Z**imuth. Not called `YPxy`/matched to `-Pxx`'s own encoding: `-Pxx`'s `xx` only reaches half the circle, which would throw away exactly the range a live Pan press can actually reach, so `x` here instead spans the *full* circle in 16 steps of 22.5 degrees, -180 degrees at `0`, dead front at `8`, up to +157.5 at `F` (+180 is the same direction as -180) - every Launchpad Pan pad target is exactly one step; `y` is the same duration encoding as `YMxy`. Recorded automatically by a Launchpad Pan fader press. | Own |
| `-Uxx` | Slide pitch up - `xx` (hex) is in 1/16ths of one scale step of the song's tuning (`10` = one step: 100 cents in 12-EDO, about 38.7 in 31-EDO). The whole amount ramps linearly across the row, the phase increment interpolated per sample within each audio chunk (the slide's position is computed absolutely at each chunk end, so chunk length doesn't matter), independent of ticks per row, on every voice sounding in the track, including one started on the same row. A note that starts late in the row (a delay or swing) glides at the same rate as the others from its own pitch, so it gets only the rest of the amount. On a percussion track a hit slides too, a step being the song's tuning's. The offset is cumulative per voice, adds to the note's fine-tune and resets with the next note. `U00` repeats the track's last nonzero amount, so a column of `U00` under a `U10` keeps sliding at the same rate; `U` and `D` share the memory (`D00` after `U10` slides down by `10`), and a stop or seek clears it. | Renoise (`Uxx`), generalised to the tuning |
| `-Dxx` | Slide pitch down - as `-Uxx`, lowering the pitch. | Renoise (`Dxx`), generalised to the tuning |
| `YUxx` | Slide the song's pitch up - as `-Uxx` (same unit, same per-row ramp, `00` repeating the last amount, `U` and `D` sharing it), but for every track at once: it moves the song's pitch offset, which is applied after every per-track pitch effect, so notes started later sound at it too and nothing on a track resets it. The memory is the song's, separate from every track's `-U`/`-D`. Rows of several tracks on the same row add up. The offset is counted in sixteenths of a step and is not limited (only a voice's own frequency is, 20 octaves either way); when the tuning changes, the count stays and its size follows the new tuning. It is 0 at the start of the song; a seek recomputes it from the arrangement up to that row (a pattern break or a loop keeps it). The info line shows it, in steps, with the standard pitch it makes. A sample track's audio follows it too, pitch-shifted (its length kept) from the standard pitch it was recorded at to the song's at each trigger: a lap already sounding keeps its pitch. | Own, after `-Uxx` |
| `YDxx` | Slide the song's pitch down - as `YUxx`, lowering it. | Own, after `-Dxx` |
| `-Gxx` | Glide to note - on a row that has a note, the still-held note in that column glides to it instead of the note being retriggered (with no held voice or an instrument unable to bend, it plays as usual; release tails are not retargeted). The glide lands on the target note's pitch, its tuning correction included. `xx` (hex) is the rate in 1/16ths of one scale step of the song's tuning per row (`10` = a step a row, so a semitone a row in 12-EDO); `FF` is instant (and `G00` after it repeats that). The pitch moves linearly, interpolated per sample, and stops at the target. Each note column glides on its own: as a note's fx (`G04`) it is that column's rate, as a row command it sets the rate of every column. It moves only on rows that carry the command, so a long glide takes the rate on the first row (with the note) and `G00` in the effect column on the rows after, which carries each column on at the rate it last had (the row command's, for a column with none of its own) toward the same target; `G00` with no rate issued yet, or after a stop or seek, does nothing. The glide offset adds to a slide's. | Renoise (`Gxx`), generalised to the tuning |
| `YGxx` | Duration legato - use the note targets on this track's row to glide held voices to their corrected pitches, striking normally when a column has no held bend-capable voice. `00` instant; other codes map logarithmically to 0.5 ms–3.3 s (see Track-wide duration legato below). Runs to arrival without continuation commands. | Own, after `Gxx` and tracker duration-based slides |
| `-Hxx` | Overtone glide - the counterpart of `-Gxx` for the overtone profile: on a row that has a note, the note already sounding in that column keeps its pitch and is not retriggered, and its profile glides toward one in which every overtone it shares with the row's note is raised by 12 dB (with nothing sounding, the note plays as usual). `xx` (hex) is how much of the whole change happens in one row, in sixteenths: `H10` completes it in a row, `H08` in two, `H01` in sixteen; `HFF` is instant. Timed like `-Gxx`: as a note's fx (`H08`) it is that column's rate, as a row command every column's; it moves only on rows that carry it, linearly across the row and per sample, and stops at the target; `H00` carries a column on at the rate it last had toward the same target, also in the fx of a cell with no note, and does nothing with no rate issued yet or after a stop or seek (after `HFF` it repeats the instant change). A note whose fx is `Hxx` is an overtone target whatever the row's command is (one whose fx is `Gxx` glides its pitch), and with neither as its fx the row's `-Hxx` goes before its `-Gxx`. Details, and how each instrument does it, below. | Own, after `-Gxx` |
| `-Vxy` | Vibrato - the pitch of every voice in the track swings by a sine: `x` is the speed, in cycles per 16 rows (`A` is about 5 Hz at 120 BPM), and `y` the depth, in sixteenths of a semitone either way (`F` = 94 cents), the same in every tuning. A 0 in either keeps what the run of rows had. It acts only on rows that carry it; the cycle starts at the note's own pitch on the first row of the run, which is read back from the pattern, so playing from the middle of a run sounds the same. It adds to slides, glides and routings, and needs an instrument that can move in pitch (not additive or noise). Only as a row command; in a note's fx it does nothing yet. | Renoise (`-Vxy`) |
| `-Txy` | Tremolo - as `-Vxy` for the volume: `x` cycles per 16 rows, `y` the depth in steps of 1.5 dB (`F` = 22.5 dB). The volume swings between the track's own level and that much below it, starting at the track's level. A run that ends in the middle of a cycle returns over 5 ms. Only as a row command. | Renoise (`-Txy`) |
| `YLxx` | Slide azimuth left - decrease the track's azimuth by `xx` degrees per tick (12 ticks/row) for the duration of this row, moving both the track's own position and every currently-sounding voice. `L` for **L**eft. | Own |
| `YRxx` | Slide azimuth right - same as `YLxx` but increasing azimuth (this engine's convention: positive azimuth = right). `R` for **R**ight. | Own |

## Overtone glide (`-Hxx`)

A sounding note has two independent things. Its **pitch** is where its
fundamental lies; every overtone moves with it. Its **overtone profile** is
how loud each overtone is, counted by number (1st, 2nd, 3rd, ...), whatever
the pitch. `-Gxx`, `-Uxx` and `-Dxx` change only the pitch; `-Hxx` changes
only the profile. A note whose profile has changed and is then glided or
slid keeps the same overtone numbers raised, sounding at their new pitches.

**Which overtones are shared.** An overtone of the sounding note is shared
when it is exactly an overtone of the target too. That is found from the
notes' just ratios, not from the frequencies they sound at, so the match is
exact. Where the song's scale has a gamut, each note's ratio is the one its
key carries in that scale, as `apply-just-intonation-region` uses it, with
its octave, or the other ratio of its key if its tuning correction is that one's. The target's ratio divided by the sounding note's, in lowest
terms, is p/q; the shared overtones are the sounding note's p-th, 2p-th,
3p-th and so on. No other tuning correction changes anything: the
command raises the sounding note's own overtones by number. With p = 1 (the
target at the note's own pitch or any octave below it) every overtone is
shared, which is the plain profile. Where a note has no gamut ratio (a scale
with no gamut, or a key the gamut leaves out), only whole octaves match: an
octave up gives p = 2, two octaves up p = 4, and any other target shares no
overtone and leaves the profile plain.

Over a sounding C4:

| Target | Overtones of C4 that are raised |
|---|---|
| C5 | 2, 4, 6, 8 … |
| G4 or G5 | 3, 6, 9, 12 … |
| E4 (5/4) | 5, 10, 15 … |
| A♯↑4 (7/4) | 7, 14 … |
| C4 itself, or any C below | none: the plain profile |

**Amount and time.** A raised overtone is 12 dB above its normal level
(`OvertoneProfile::kRaiseDb`). The profile moves linearly in dB, per sample,
only on rows that carry the command, and stops when it reaches the target.
A later `-Hxx` with a note names a new target: the overtones raised for the
old one fall back at the same rate as the new ones rise, and an overtone
both raise stays up. A note has one target at a time. A note triggered
normally starts with the plain profile; a stop or a seek ends a glide in
progress where it is, as it does a pitch glide.

**Instruments.** Each pitched instrument does it in the way that suits how
it makes its sound:

- `<additive>` sets each string partial's level by its overtone number (body
  modes are not overtones of the note and stay as they are).
- `<padsynth>` builds its sound ahead of time, so it adds to the plain table
  a table holding only the shared partials, with the same phases and scale,
  times the raise less one: exactly those partials change.
- `<oscillator>`, `<fm>` and SoundFont instruments have no level per
  partial, so the voice's output goes through a comb: the average of `p`
  copies of the signal spaced 1/(p·f) apart, f being the note's pitch as it
  moves, which keeps every p-th harmonic and cancels every other one exactly.
  Adding it, scaled, raises only the shared overtones; its peaks sit on them
  and follow the pitch.
- `<noise>` has no overtones, so the command leaves it as it is; on a
  percussion track the row's note plays as usual.

## Planned

| Command | Description | Source |
|---|---|---|
| `-Axy` | Arpeggio | Renoise (`-Axy`) |
| `-Ixx` | Fade in | Renoise (`-Ixx`) |
| `-Oxx` | Fade out | Renoise (`-Oxx`) |


### Track-wide duration legato: YGxx

Intelligent chord entry writes a single `YGxx` in the track's effect
column on each row with a glide target. It does not occupy a note's
three-character FX column, which can retain its JI correction.

- `YG00`: instant legato, not rate memory.
- `YG01`–`YGFF`: duration in milliseconds, `0.5 * 2^((code - 1) / 20)`
  (approximately 0.5 ms–3.3 s, 3.53% per increment). `YG83` is about 45 ms.
- Each note-on target on that track retargets the held voice in its own
  column, from the actual current pitch to the corrected target. A column
  without a held bend-capable voice strikes normally; OFF ends the voice's
  eligibility. Columns without a target keep sounding (any running glide
  continues); a target-less YG has no effect.
- A delayed note begins its glide at the delayed event. Glides continue
  across rows until exact arrival without a G00/YG00 continuation. Different
  distances with the same duration land together if their targets start together.
- Duration is independent of tempo and velocity. Old `Gxx` commands still
  specify row-gated rates. Explicit local G/H takes precedence over YG;
  otherwise YG takes precedence over row G/H. Independent pitch offsets
  and vibrato still apply.
- A track row has one duration, so it cannot express an intentional strike
  on an already-held voice concurrently with another column's duration
  glide (unless the row is split or the notes use different tracks).
  Recording keeps the last target, preserves same-row note-ons over OFFs,
  and does not add YG merely for a strike replaced within its own row.
- An instrument with a layer that has no pitch (noise) glides as its
  pitched layers do.


Automatic keyboard hammers derive the recorded duration from a
code-defined instrument articulation profile. Brass slurs (trumpet, tuba,
horn) are shorter than the coordinated trombone/choir/ensemble glide.
Fretted guitars and basses use a fast pitch-bend speed; bowed and fretless
strings use slower slide speeds. Keyed winds use short slurs. Pianos,
organs, percussion and other attack-oriented presets strike instead.
These are automatic defaults only: explicit YG commands always mean
the duration specified, regardless of the instrument's keyboard policy.

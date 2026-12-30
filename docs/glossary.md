# Glossary

Terms with a specific meaning in this project.

**Messages buffer**
The buffer (`*Messages*`) that keeps the history of what the status line has said. It is the one buffer that is not a song.

**Out of range (audio flag)**
A note whose key (or velocity) lies outside every sample region of its SoundFont instrument, as a tuba asked for alto notes. It is never silenced: the nearest sample plays it, pitched from there, and the audio carries `AudioFlag::OutOfRange` through the voices, tracks, effects and the track FIFOs to the master, which reports it in its `TrackInfo`; the status line warns once for each time it is raised, so changing a track's instrument later changes the warning too.

**Bass octave**
The octave the bass keys (the root keys: the bottom and home rows of the otonal and utonal layouts, a root Launchpad) sound in: always two below the keyboard's, where a chord's fundamental lies.

**Level (Bass, Tenor, Alto, Soprano)**
A chord is a stack of levels, one per octave, each dividing its octave one round further than the one below. A bass key writes the Bass (K − 2); a chord key writes the Tenor (K − 1: the bass and a second note from the key's chord, its fifth or else its fourth, above or below) and its closing note; with Shift each moves up a register: the bass key the Tenor, the chord key the Alto (K: 4:5:6:7), upward or downward (docs/user-interface.md, Chord entry). The Soprano (K + 1, from a larger chord of the library) is switched off: no key writes it and the cursor is at most 8 columns wide.

**Chord stack**
The pitched instrument tracks of a group track, as the players of a chord's registers: chord entry on the group writes each register to its track (docs/user-interface.md, Chords on a group track).

**Closing note**
The anchor of the next level up (the key's note an octave above that level's anchor), written in the first column of that level: the Tenor's after the Tenor, in the first Alto column, and the Alto's (or a triad's) would be in the first Soprano column, which is switched off. It is a boundary the two levels share. A Tenor always writes it, in place of the whole Alto on the row; only a held Alto whose anchor is that very note, in value and ratio, stays under a bass key's Tenor. A key of the same entry that then writes the level replaces it. The Bass has none, and the Soprano's is written only where a larger chord was found; it adds nothing to a name.

**Shift (note keys)**
Held with a note key it moves the key up a register: a bass key writes the Tenor and its closing note instead of the Bass, a chord key the Alto instead of the Tenor. Pressed after the key, it plays the held note again a register up, until Shift is let go (docs/user-interface.md, Chord entry).

**Root track, chord track**
Of two selected tracks, the one of the lower ordinal plays the root keys and the other the chord keys.

**Adaptive just intonation**
Just intonation that follows the music instead of holding every note at one
ratio to the key: each note is tuned against what is sounding, so a melody
over a bass line is pure against that bass line. The application does not do
this and does not plan to: its just intonation gives every note one fixed
ratio to the tonic (see just intonation), and the otonal and utonal scales are
built so that this is enough. Adaptive tuning drifts: a pure interval is exact
only against its own reference, which may itself have been tuned against an
earlier note, so errors accumulate along a progression (four pure fifths
stacked from C reach an E about 21.5 cents above the pure major third over
C). Tuning every note against the key never drifts.

**Aftersound**
The slow tail after a piano note's fast first decay, from the strings'
out-of-phase motion draining the bridge more slowly.

**Aftertouch**
The pressure on a key or pad held down after its note has started, a control
signal that changes while the note sounds (a pattern row of it carries the
pressure as its velocity). Not the aftersound: that is a property of the
sound of a piano note, aftertouch is something the player does.

**Arrangement recording**
The mode that builds the arrangement from what is played while the transport runs: launched clips and scenes are
placed as instances, stops and scene tempo and signature changes written, fader moves recorded as commands, and the
armed track's notes written at the playhead. It needs the one armed track, and ends with it. Not a clip take, which
records into one clip of the armed track.

**Articulation profile**
What a hammer-on does on an instrument: glide for a set time, glide at a set speed, or strike the new note. It belongs to the instrument's definition, not to the song, and only picks the duration that is written; a typed `YGxx` means the same on every instrument.

**Chord**
Three or more notes sounding together, such as a triad (a root with its third
and fifth, like C E G). Not to be confused with a keyboard
*shortcut* (a key with its modifiers, `KeyStroke` in the code) or a *key
sequence* (several shortcuts in a row, such as `C-x C-s`).

**Degree, degree graph**
A note of the song's scale as a root, named by its exact ratio to the tonic. The degree graph joins the degrees nearest to each other by the interval
between them, and always those a fifth, 5/4, 7/4 or 9/8 apart, whatever the chords on them (docs/user-interface.md, Degree graph). The degree a
song is *on* is the one whose chord best accounts for what sounds, in an otonal or utonal song also one of the other scale (docs/user-interface.md, The degree graph in Live View).

**Affinity**
How near two things are in harmony, from 0 to 1. That of two *degrees* is from their interval alone: 1 for a fifth, less the larger the
odd parts of its ratio. That of two *Tenors* or two *Altos* compares the notes they share, the way their voices move, their roots and their
structure, and is shown beside it.

**Anchor, anchored chord**
The note a chord is built from, its root, and the chord a note has of its own: the fifth, then the third, then the seventh, in one direction from the
anchor (3/2, 5/4 and 7/4 above it, or the same below it), each only where the note's harmonic side has its exact ratio and the one before is
there. The *preferred* one of a note's two directions is what its key plays (extended-diamond.md, Chords).

**Hammer-on, hammer-off**
A note key pressed while another key of the same kind is held (hammer-on), or the newest of two held keys let go (hammer-off). The sounding notes glide to the other key's notes, or are struck anew on an instrument whose articulation profile says so, and a row is written, with the glide's duration (`YGxx`) where there is one. See `user-interface.md`, "Hammer-on and hammer-off".

**Harmonic fifteenth, subharmonic fifteenth**
The six-note chord 8:9:10:12:14:15 (C D E G A♯↑ B on C): the harmonic seventh with the 9th and 15th harmonic that the next octave of the series adds. The subharmonic fifteenth is its mirror, 1/8:1/9:1/10:1/12:1/14:1/15, hanging from its first note. It is in the chord palette (extended-diamond.md, The chord library).

**Subharmonic chord**
The downward form of a chord: its proportion is fractions written from the top
down (1/4:1/5:1/6:1/7, a subharmonic seventh), and it hangs from its top note, which names
it ("A♯↑ subharmonic seventh"; a chord of any size is named so, "D subharmonic ninth"). The harmonic chord 4:5:6:7 is built on
overtones, this one on undertones, whence the name. See Upward and
downward chord.

**Upward and downward chord**
The two directions of a chord in chord entry. An upward chord (harmonic seventh,
major seventh, 7♯9, major triad and the ninths built on them; whole-number
proportion, 4:5:6:7) is built from its lowest note, whose overtones the others
are. A downward chord (subharmonic seventh, minor triad and the subharmonic forms of the
others; fractions, 1/4:1/5:1/6:1/7) is built from its top note, from which the
others hang. The note a chord is heard as is its lowest note (upward) or its top
note (downward); a seventh chord is named by it. See user-interface.md, Chord
entry.

**Chord completion**
What the pattern editor adds to a note played on a group track: the other notes of the chord anchored on it, or for several notes those of a
chord that contains them (user-interface.md, Chord entry). Songs in the otonal, utonal and diamond scales only.

**Chord palette**
The list of a degree's chords the pattern editor offers for the notes of an
entry or the note under the cursor; moving through it writes and plays each
(user-interface.md, Chord palette).

**Cursor height**
How many rows the pattern editor's cursor covers, from 1 to one bar: the same
value as the edit step. Its first row is the cursor's position.

**Edit arm**
Whether notes played in the pattern editor (computer keyboard, MIDI keyboard, pad controller) are written (on) or
only played (off). Not the same as Record Arm, which arms a take (user-interface.md, Edit arm).

**Edit step**
How many rows the pattern editor's cursor moves down after an entry, from 1
to one bar. It is also the cursor's height.

**Clip launcher**
The grid of clips inside Live View: one column per track, one row per scene,
each slot triggered on the next bar. On a Launchpad it is the pad grid in the
Live mode (the device's Session button). See launchpad.md and scenes.md.

**Extended Diamond**
The gamut of the otonal and utonal scales: 147 just ratios of the 7-limit, closed under the mirror r → 2/r. They are the ratios between
the twenty *identities* that are products of at most three of 3, 5 and 7 (1, 3, 5, 7, 9, 15 ... 245, 343), octave-reduced: a diamond of the third *order*. The
second-order one inside it, of products of at most two, has 55 ratios and is the *melodic reference*, from which the roots are chosen. Thirteen are the
**Diamond**, the 7-limit tonality diamond (every ratio between two of 1, 3,
5 and 7: 1/1 8/7 7/6 6/5 5/4 4/3 7/5 10/7 3/2 8/5 5/3 12/7
7/4). In 53-EDO they lie on all 53 keys. Its notes are the roots of the two scales and the supporting notes of their chords. The diamond is Max Meyer's (1929),
and Harry Partch's is its 11-limit form; the extension is the author's own.
See extended-diamond.md.

**Gamut**
The complete set of notes available to a system of music, from which
its scales are drawn. The word comes from the lowest note of the
medieval scale, Γ, gamma, which appears in the *Dialogus de musica*
(c. 1000) and was taken up by Guido of Arezzo (c. 991–after 1033), in
whose syllables it was sung as ut; the whole range from gamma-ut
upward became the gamut, first the full scale of medieval music and
then any complete range. The
twelve chromatic notes are the gamut behind the tempered major and
minor scales, the 22 śruti behind the scales of Indian music, the 24
quarter-tones that 24-EDO renderings of the maqāmāt draw on. A gamut may be fixed, every note
having one ratio to the tonic; may hold pairs of notes a comma apart,
as the śruti do; or may be tempered, with no ratios at all. A just
major scale with free modulation has no gamut, only an unbounded
lattice. In the application a gamut is a rule for tuning every key, a
set of accidentals, and the scales drawn from it. Every scale names its gamut,
so choosing the scale chooses the gamut and the song stores nothing else: the
just-intonation tuner tunes any gamut note a song uses, whether or not it is
in the scale, and the scale decides the keys where two gamut notes share a
step. Keys with no gamut note stay tempered, and a scale with no gamut is
tempered throughout. The duodene (Ellis's twelve 5-limit notes) is the gamut of
major and minor; the Extended Diamond (above) is the gamut of the otonal and
utonal scales and is just; the quartertone gamut (see
maqāmāt) is 24-EDO and has no ratios, so the maqāmāt presets have none to tune.

**Groove**
The general word for rhythmic feel: how a pattern's timing (and often
accents) deviates from a rigid grid. Swing is the simplest groove. Other
DAWs go further. Ableton's *Groove Pool* holds templates of per-position
timing and velocity that you apply to clips. Renoise's *Groove* panel is
closer to this project: four sliders, each delaying the second line of a pair,
so the pattern repeats every eight lines (at four lines per beat), applied
song-wide at playback without changing the pattern data. Here,
"groove" means timing feel only, and for now that is just swing. The
Library's drum patterns are not grooves in this sense; see Rhythm.

**Join bar**
In the effects rack, the row where branches come together: the tracks and
effects whose sum a group, an effect around several tracks or the master gets.
A *branch* is all that leads into one side of it, and the *path* of a track is
its way from its instrument through every join to the master.

**Just intonation**
Tuning notes to simple whole-number frequency ratios (3/2 for a fifth, 5/4
for a major third) instead of equal steps. Intervals tuned that way sound
pure: for sounds whose partials are whole-number multiples of the fundamental,
as most pitched instruments' nearly are, the partials two notes share coincide
and do not beat. Every EDO approximates these ratios (only its octaves are
exact), so a song's notes stay on its EDO grid and each one carries a
small tuning correction, a fraction of a cent to a few tens of cents, that nudges it toward the pure ratio; see
user-interface.md. The correction is stored rounded (see tuning correction).

The application gives every key one fixed ratio to the key of the song, taken
from the gamut of the song's scale. That works in any EDO, 12 included, and
every interval between any two notes is then a whole-number ratio by
definition. What it cannot promise is that every chord comes out pure. In a major scale, the D
that suits a G major chord is a little too high for a D minor chord, and one
fixed D has to be a compromise: in C major D-A is 40/27, a comma flat of the
fifth. No tuning of a fixed set of notes avoids a comma somewhere.

The otonal and utonal scales (below) are different. The chord a key plays there is built
from its note by exact intervals, and only from notes the gamut has at those ratios, so no chord asks a note to be two
pitches. Where the scale lacks the ratio, a supporting note of its side has it, or the chord ends before it. One fixed pitch per note
therefore serves, whatever the chord, and a song in either
scale is tuned with the whole Extended Diamond.

**Lacuna**
A gap in a text: the place where a manuscript is torn or worn away and some of what
was written is lost (Latin *lacuna*, a hole). Editors of such texts mark one in
the edition. In a pattern a lacuna, written `~~~` (typed with `~` in the note
column), stands for a stretch of notes that are missing from the source, from its row
until the next cell in the column. It has no value, velocity or delay, makes no sound
and ends the previous note in its column, as an OFF does. A *lost note* is the smaller
case: a note was there, but its pitch is gone.

**Launch quantization**
How long a queued launch, stop or return to the arrangement waits, as a
number of rows (`launchQuantization` on `<song>`, `set-launch-quantization`).
0, the default, is the next bar of the running time signature; otherwise the
change applies on the next multiple of that many rows counted from the origin
of the bars in force, so 24 gives 24-row sections in any signature. Song-wide;
there is no per-clip value yet.

**LFO**
A low-frequency oscillator, a kind of source: its value follows the position in
the song, the rows since a clip was launched, or the start of each note
(user-interface.md, Sources and routings).

**Lift**
An OFF's velocity: how fast the key is let go. It scales the release time of
every envelope the note has, fixed when the OFF arrives:
`release = instrument release * 2^((64 - lift) / 32)`. Lift 64 leaves the release as
authored, 0 makes it four times longer, 127 about four times shorter. A user
instrument's `<envelope>` (which also releases PadSynth and Additive notes) scales its
release time; a SoundFont adds `(64 - lift) * 37.5` timecents to both its volume and
modulation envelope releases, held to the range the SF2 specification allows. In a
song file it is the `velocity` attribute of an OFF note.

**Live sequencer**
A tool used to program, trigger and manipulate musical patterns, notes and
rhythms in real time during a performance. Here that is Live View: clips are
launched, stopped and recorded into while the transport runs, changes land on
the next bar, and scenes launch a whole row of clips together. What is played
can also be placed into the arrangement.

**Live View**
The view with the clip launcher, the outline panel and the pattern editor
showing each track's own clip; Tab goes round it, the arrangement and the
effects rack. The Launchpad's Live mode shows the same clip grid on the pads.

**Locator**
A named marker at an absolute row of the arrangement, shown in the pattern
editor and the arrangement grid's header. It is an arrangement object too.

**Lost note**
A note that began on this row whose pitch is gone, written `???` (typed with `?` in
the note column). It has no value, no velocity and no delay, and it
makes no sound, but it ends the previous note in its column, as an OFF does. It is for transcriptions of music that survives
incompletely, such as the Delphic Paean of Athenaeus, where some of the notes are
unknown.

**Maqāmāt**
The scales of the quartertone gamut: 24-EDO pitch collections based on
selected maqāmāt of the Arabic tradition. Equal
quarter-tone tuning (24 equal steps to the octave) was debated at the Cairo
Congress of Arab Music in 1932, and is a convenient approximation here, not a
description of how the music is performed.
A maqām (plural maqāmāt) is a seven-note scale built from two or more
ajnās (singular jins), trichords, tetrachords and pentachords, and
in practice it also carries a melodic course (*sayr*), a dominant, and
customary modulations, of which the application holds only the pitch
collection. In performance the intonation of a degree varies with the maqām
and the musical context, and the same jins differs in size between maqāmāt
and between performers: the neutral degrees are not fixed at 150 and 350
cents. The gamut is tempered, so the just-intonation tuner leaves its keys
as they are; the 24-EDO degrees at 150 and 350 cents lie within about 1 and
5 cents of 12/11 and 27/22, neutral ratios given by medieval theorists for the
frets of the lute. Accidentals: half-flat 𝄳 and half-sharp 𝄲
(one quarter-tone), ♭ and ♯ (two). The presets are Rāst (C D E𝄳 F G A
B𝄳, given on C), Bayātī, Ḥijāz, Nahāwand, Kurd, ʿAjam, Ṣabā and Sīkāh. They
are written on C for convenience, whatever the tonic of the maqām in
practice. See Johnny Farraj and Sami Abu Shumays, *Inside Arabic Music*
(Oxford University Press, 2019), Scott L. Marcus, "The Interface between
Theory and Practice: Intonation in Arab Music", *Asian Music* 24 (1993), or
MaqamWorld (maqamworld.com).

**Narrow major and narrow minor**
Two triads that divide the perfect fourth the way major and minor
divide the fifth. A major triad (4:5:6) places its third at the
arithmetic mean of the fifth, a minor triad (10:12:15 = 1/4:1/5:1/6)
at the harmonic mean; a narrow major triad (6:7:8) places its middle
note at the arithmetic mean of the fourth, a narrow minor triad
(21:24:28 = 1/6:1/7:1/8) at the harmonic mean. Both consist of a
subminor third (7/6) and a supermajor second (8/7), with the larger
interval on the bottom in narrow major and on top in narrow minor, as
with major and minor. Neither has a fifth: the outer interval is a
fourth. In the otonal and utonal scales each is three notes of a
seventh chord: C otonal has narrow major on C (C D♯ F) and G
(G A♯↑ C) and narrow minor on A♯↑ (A♯↑ C D♯), and C utonal mirrors
this with narrow minor on C (C E𝄫 F)
and G (G B𝄫 C) and narrow major on B𝄫 (B𝄫 C E𝄫). Narrow major
is otonal and narrow minor utonal, in Partch’s sense. The names are
the author’s own; the chords have no settled name in the
just-intonation literature. See otonal and utonal.

**Otonal and utonal**
Two scales of 16 notes that mirror each other around the tonic (r → 2/r), drawn
from the Extended Diamond. A scale is the notes to play and to build chords on; the chords take their notes from the scale's whole
**harmonic side** of the gamut, 75 ratios, and never from the other side. Each grows from a core of seven notes, the
**Otonal Core** and the **Utonal Core**. On C the otonal one is the chords
C E G A♯↑ and F A C D♯ put together, 1/1 7/6 5/4 4/3 3/2 5/3
7/4, all harmonics (12, 14, 15, 16, 18, 20,
21) of one fundamental, so it is otonal in Harry Partch’s
sense; the fundamental is not the tonic but the note a fifth below it
(F for C otonal), the tonic sitting on identity 3. The utonal core is
the same turned upside down: 1/1 8/7 6/5 4/3 3/2 8/5 12/7, on C:
C E𝄫 E♭ F G A♭ B𝄫, undertones of the note a fifth above the tonic.
Each adds ten notes to its core, arithmetic and harmonic means of two notes of
the cores. Partch’s
Otonalities and Utonalities are chords, not scales; these scales and the rule for
their chords are the author’s own. The construction and the chords are in extended-diamond.md.
A third scale is the **diamond**, the 13 notes of the 7-limit
tonality diamond (the two cores and the two tritones).

**Principal tritone**
The tritone that makes a seventh chord with a scale's core: F♯↑ (7/5) in otonal, G♭↓ (10/7) in utonal.

**Modulation**
Moving a parameter by something other than an edit of it: what is stored stays
the *base* value, and each routing adds an *offset* to it, in octaves for a
cutoff or an index, cents for the pitch and decibels for the volume.

**Parameter**
A setting of an instrument or effect with a name, a unit and a range. A routing
can move those a track's instrument, or a resonant filter around the track,
offers.

**Routing**
What takes one source to one parameter, with a depth and its sides. It is kept
on a track or in an instrument; routings to one parameter add.

**Source**
What produces a value over time for routings to use, kept in the song's list and
numbered per kind (LFO 1). Aftertouch is one that every song has, in no list,
with a value for each note. SoundFont's "modulator" is a different thing: a whole
routing inside a SoundFont.

**Overtone profile and shared overtones**
A sounding note's overtone profile is how loud each of its overtones
is, counted by number (the fundamental is the 1st), independent of its
pitch: a pitch glide or slide moves every overtone and leaves the
profile as it is. An overtone of one note is shared with another note
when it is exactly an overtone of that note too; with the other note at
p/q times the first in lowest terms, the shared ones are the first
note's p-th, 2p-th, 3p-th and so on. The overtone glide (`-Hxx`,
commands.md) raises them.

**Performance effect**
An effect held on a track from the Launchpad's Custom grid (stutter,
shuffle, erode, shatter, gate, crush, duck, a send throw, orbit): it
lasts while the pad is held and never changes the song. See
launchpad.md.

**Pythagorean gamut and the Babylonian modes**
The Pythagorean gamut is thirteen notes of the chain of fifths, six below
the tonic and six above, octave-reduced (all 3-limit). Its scale has
seven modes, each a rotation of one seven-note pattern and named after
the Babylonian tuning text (the table below; išartum, the "normal" scale, is
the gamut's default). The gamut is for 53-EDO only: its fifth is almost
exact, and its spellings put a comma arrow on every note of the chain beyond
F, C, G and D: E↑, A↑ and B↑ above, B♭↓, E♭↓ and A♭↓ below. The ends of the
chain lie two commas from their plain names and are respelled: D♭ as C♯↑,
G♭ as F♯↑ and F♯ as G♭↓. The table gives the conventional names. 31-EDO cannot tune it under
any spelling (81/64 lies between its steps 10 and 11), and 12-EDO
approximates it as it does every just ratio.

| Name | Strings | Mode | Notes on C |
| --- | --- | --- | --- |
| nīš tuḫrim | 1–5 | Locrian | C D♭ E♭ F G♭ A♭ B♭ |
| išartum | 2–6 | Ionian | C D E F G A B |
| embūbum | 3–7 | Dorian | C D E♭ F G A B♭ |
| nīd qablim | 4–1 | Phrygian | C D♭ E♭ F G A♭ B♭ |
| qablītum | 5–2 | Lydian | C D E F♯ G A B |
| kitmum | 6–3 | Mixolydian | C D E F G A B♭ |
| pītum | 7–4 | Aeolian | C D E♭ F G A♭ B♭ |

The names follow the descending reading of the tuning text accepted since
1990; under the older ascending reading each name denotes the inverse mode
(kitmum and pītum, išartum and nīd qablim, nīš tuḫrim and qablītum exchange;
embūbum is unchanged), which is what older tables and the Wikipedia
heptachord table show. Sources: Kilmer, "Mesopotamian Music Theory Since
1977" (2014), which gives the Greek octave-species names; Gurney, "Babylonian
Music Again" (1994); Krispijn (1990). The tuning text is UET VII 74.

**Period (audio)**
The block of frames the audio thread renders and hands to the device each
callback (`--period-frames`). The device's ring buffer holds a few of them
(`--periods`). A callback that takes longer than the period it has to fit in
is an underrun (xrun): the device ran dry and the listener hears a gap. See
`docs/low-latency.md`.

**Lead (render)**
How far ahead of the playhead the buffered tracks are rendered (`--render-lead`):
the song is heard that much later than it is scheduled, and a track that is
slow to render has that long to catch up before the listener hears a gap.

**Legato**
Going from one note to the next without a new attack: the sounding voice moves to the new pitch. `YGxx` and `-Gxx` write it (`commands.md`).

**Rack, unit, panel**
The effects rack is the view that shows the song's devices as its processing
tree, from the tracks at the top to the master at the bottom. Each device is a
unit: a title row and a panel with its controls.

**Rack unit** (1U, 2U)
The height a panel of the rack comes in, as in 19-inch equipment: 5 rows with
the title for 1U and 10 for 2U, beside a full width of 109 columns. A source's
panel is half as wide, and two of them share a slot.

**Realtime set** (realtime track)
With `--render-threads`, the tracks rendered in the audio callback at the
playhead, because live notes or monitored input reach them: the selected track,
the armed track or the track a take is pinned to, and a sample track that
monitors the input. A track joins when that becomes true and leaves ten seconds
after it stops being so, once none of its live notes sounds. Every other track
is a *buffered track*, rendered a lead ahead by a worker thread into its own
FIFO.

**Real-time heap**
The memory pool the audio thread's `new` and `delete` are served from, so a
callback never waits on malloc's locks or on the kernel. A request it cannot
serve falls back to malloc and is counted as a miss. See `docs/low-latency.md`.

**Phrygian tonos**
The Greek Phrygian key as Athenaeus uses it, diatonic and chromatic mixed: ten
notes of the Pythagorean gamut (53-EDO only), 1/1 256/243 9/8 32/27 4/3 1024/729
3/2 128/81 27/16 243/128 (C C♯↑ D E♭↓ F F♯↑ G A♭↓ A↑ B↑ on C). Chromatic
tetrachords are tuned limma, apotome, minor third, so the chromatic third note is
a 9/8 tone above the tetrachord's base. West's names for each degree are in
`Scale.h`. Not Archytas' septimal chromatic, which has 28/27 as its lowest step.

**Rhythm**
A pre-written drum pattern in the Library, such as Waltz, Funk or Bossa
Nova. It is content (which drum hits fall on which rows), where swing is
feel (when those rows sound), so the same rhythm can be played with or
without swing. A few (Swing, Boogie, Jazz Waltz) carry a swing of their own,
heard when previewed and adopted by the song on Add to Song. Named Rhythm, not Groove, to keep clear of the DAW sense of
groove above.

**Row**
This engine's grid step: one sixteenth note, so a 4/4 bar is 16 rows and a
beat 4 (other time signatures: see time_signatures.md). Notes sit on rows; a note's delay
column shifts it by a fraction of a row.

**Scene**
A row of the clip grid: the clips at one position across every track's clip
list, launched together. It has no object of its own beyond an optional
name, tempo and time signature stored by position. See scenes.md.

**Song notes**
Free text saved with a song as its `<notes>` element: where the music comes
from, what was chosen in realising it. It has no effect on playback.

**Spatial mode**
How a track places its notes around its position: `auto` (the instrument
decides), `ring` (a spiral by note column) or `arc` (by pitch). See spatial.md.

**Standard pitch**
The frequency of A4 that every note is tuned from: 440 Hz unless the song
sets another (`Song::getStandardPitch()`, `<song standardPitch="">`, any
positive value). The song's pitch offset (`YUxx`/`YDxx`, commands.md) moves
it at playback, never the setting itself. Not the tuning (the EDO).
Each sample-track take remembers the standard pitch it was recorded at
(`<sample originalStandardPitch="">`, 440 for older takes) and is
pitch-shifted from it to the song's when it plays.

**Strike point**
Where a hammer or pluck meets the string, as a fraction of its length. Modes
with a node there are not excited: at 1/8, the 8th, 16th and 24th partials.

**Supporting note**
A note of the Extended Diamond that is on a scale's harmonic side and no degree of the scale. The chords of the scale have it as their own,
and no chord is built on it. Each of otonal and utonal has 59 (extended-diamond.md, The two diamonds).

**Superparticular and superpartient**
Two classes of ratio in ancient and medieval theory. A superparticular
ratio (Greek *epimoric*) exceeds the unison by one part, (n+1)/n: 3/2, 5/4,
16/15. A superpartient ratio (*epimeric*) exceeds it by several parts: 5/3,
7/5, 9/7. Every ratio between the unison and the octave is one or the other,
and Pythagorean theory counted only multiple and superparticular ratios as
consonant. The notes of the two cores all stand at a
superparticular ratio from the tonic or from its octave (5/3 lies 6/5 below
the octave).

**Swing**
A timing feel that delays the second note of each eighth-note pair (4 rows),
giving a long-short, lilting feel. Stored as a percentage of the pair taken
by its first note: 50% is no swing (the second note falls exactly halfway
through the pair), about 67% is triplet swing (jazz, shuffle, boogie), and
75% is very heavy. The 50-75% range and what the percentage means follow the
Akai MPC's swing. Only the second note of a pair moves; on-beat notes
never do. A song-level setting (`Song::getSwing()`, `<song swing="">`)
applied at playback time to everything scheduled against it, not baked into
note data.

**Tempo change and signature change**
Arrangement objects, like a clip instance: from their row on, the tempo
(bpm) or the time signature (bars counted from that row) is the change's, until
the next. The song's own tempo and signature hold before the first. A
live recording writes them when a launched scene has either. See
time_signatures.md.

**Track status**
The clip grid's row between the clip slots and the Sends: a button that stops
the track's clips, the input the track monitors, and how far its playing clip
is, a pie for a looping clip and a bar for a one-shot (user-interface.md, Track
status).

**Tuning correction**
A note's pitch offset, stored in its fx as a fine `+hh`/`-hh` (sixteenths of
a cent, up to 15 15/16) or a coarse `>hh`/`<hh` (whole cents, up to 255)
(commands.md). Not the song's tuning, which always means the EDO
(12/24/31/53 steps per octave). It is rounded when written: to the
nearest 1/16 cent where it fits the fine form, otherwise to the nearest cent;
more than 255 cents is not written.

**Unison**
Several sounds at the same pitch at once; as an interval, 1:1. Exactly alike
they would only be louder, so a unison's character comes from small
differences: a few cents of pitch, which beat slowly, and differences in
timing and decay. Here it appears as:
- instruments or tracks playing the same notes;
- an `<oscillator>` with several `voices` at `ratio` 1, spread over `detune`
  cents and each drifting on its own;
- detuned copies of an instrument layered in a `<group>` (the `detune` of
  `<fm>` and `<padsynth>`);
- the strings struck together for one piano key (`unisonVoices` and
  `unisonDetune` of `<additive>`), a cent or so apart on a real piano and
  2.5 cents in the `piano` preset. Their beating and their slightly different
  decay rates give a piano note its shimmer and its double decay; see
  additive.md.

**Velocity**
How hard a note is struck, 0 to 255 (two hex digits, `00` to `ff`; one bit more than a MIDI 1.0 velocity, which is widened on input). One field per
note: on a note-on the strike velocity, on an OFF the *lift*, on aftertouch the
pressure. Velocity 0 is a real note-on that starts from silence; an OFF is its own
kind of cell and is never told by its velocity. 128 is *neutral velocity*, what code
gives a note made without one and what a song file leaves out; the editor and the
pad controllers give a new note-on 200 (the *default note-on velocity*) and a new
OFF the neutral one.

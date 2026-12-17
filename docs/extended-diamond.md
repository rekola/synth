# The extended diamond: scales, chords and gamut

## Overview

Otonal and utonal are the application's two default scales, and each is the
other turned upside down (r → 2/r). They are given here on C and can be built
on any tonic. Each grows from the tonic alone by splitting intervals, in a
ladder of steps that each hold the ones below:

| Round | Notes | Otonal adds | Utonal adds | Seventh chords in each scale |
|---|---|---|---|---|
| 0 | 1 | C | C | |
| 1 | 3 | F G | F G | |
| 2 | 7 | D♯ E A A♯↑ | E𝄫 E♭ A♭ B𝄫 | 2 |
| 3 and 4 | 15 | D𝄫 D♭↓ D F♭ F♯↑ F𝄪 B♭ B | D♭↓ D↓ G𝄫 G♭↓ G♯ B♭↓ B B♯ | 6 |
| extended | 18 | D𝄪 G𝄪 B♯ | D𝄫 F𝄫 A♭↑ | 7 |

Every step is complete: it holds every note of the gamut that splitting the
intervals of the step before produces. From 7 notes on, every note also has
a seventh chord made of the step's own notes. An artist can stay on a small
step, or go up and down the ladder, even within one song: going up adds
chords, going down takes them away, and nothing already played changes. The
application's scale is the full 18 notes; which step a piece uses is the
artist's choice.

Three things set these scales apart from major and minor:

1. **Chords use only the gamut's intervals.** Every interval between two
   notes of a chord is itself a ratio of the gamut, so by definition a chord
   never contains an interval that is merely close to a ratio of the gamut.
   That is the chord's ratio definition; what sounds is that ratio tuned to
   the nearest 1/16 cent where the correction fits (see Tuning).
2. **Every note has a seventh chord.** From 7 notes on, each degree belongs
   to a harmonic seventh, 4:5:6:7, or its subharmonic form, 1/4:1/5:1/6:1/7.
3. **Nothing drifts.** Every note has one fixed ratio to the tonic. D enters
   at 15 notes, and D and A never share a chord, because 40/27 is not a
   ratio of the gamut; so the diatonic wolf fifth and the comma pumps of
   5-limit just intonation cannot occur.

**Notation.** Notes are spelled in the project's Johnston-inspired 53-EDO
notation (README, Scales and Tunings), the default tuning's: the natural
notes are the just major scale, 7/4 is the augmented sixth A♯↑, 7/6 the
augmented second D♯, 8/7 the diminished third E𝄫 and 12/7 the diminished
seventh B𝄫. The arrows and the double accidental of 7 steps (35:32) are
conventions of this project, not Johnston's signs. An arrow raises or lowers
a note by one step of 53-EDO, and a ratio is spelled by the key nearest it: 7/4 is A♯↑ and not A♯, because the
tempered A♯↑ lies 5 cents from it and the tempered A♯ 18. D𝄫, D♭↓, B and
B♯ each name two ratios, one per scale. Degrees are named by letter,
with the note's accidental attached. Chords are written lowest note first; a
proportion in fractions is the same chord as the whole numbers beside it.

## The steps

A round splits intervals between the notes of the step before, the tonic
and its octave C′ included, and keeps the results that are notes of the
scale. For two notes x < y (as ratios in the reference octave 1 ≤ r < 2) it
splits two spans: x up to y, and y up to x′, the lower note raised one
octave (x′ = 2x). No other placement is tried, so every span is at most an
octave. A span from a to b is split at its arithmetic mean (a + b)/2 and its
harmonic mean 2ab/(a + b), and each result is halved or doubled into the
reference octave. In the examples below an endpoint raised an octave is
marked with a prime, as G′ = 3/1 and D♯′ = 7/3. The derivations are for
otonal; utonal has the subharmonic form of each.

**1 note.** The tonic and its octave.

**3 notes: the frame.** Splitting the octave C–C′ gives G (the arithmetic
mean) and F (the harmonic mean). Both scales have all three, and they carry
no chord yet.

**7 notes: the core.** Splitting C–F, C–G, F–C′ and G–C′ gives D♯, E, A and
A♯↑. They make two harmonic seventh chords, C E G A♯↑ on the tonic and
F A C D♯ on the fourth degree, so the scale has two roots a fifth apart. The
seven notes are harmonics 12, 14, 15, 16, 18, 20 and 21 of the F a fifth
below the tonic, so this step is one harmonic series (in utonal, one series
of undertones of the G a fifth above, with the chords E𝄫 F A♭ C and
B𝄫 C E♭ G). It holds the major triads C E G and F A C, the minor A C E and
the narrow major triads C D♯ F and G A♯↑ C.

**15 notes: the full scale.** This step takes two rounds. The first splits
the core and gives six notes:

- D (9/8) divides C–E, and B (15/8) divides A♯↑–C′.
- D♭↓ (15/14) divides A–G′: the harmonic mean of 5/3 and 3/1 is 15/7, which
  reduces to 15/14.
- F♯↑ (7/5) and F𝄪 (35/24) are the two means of D♯–A♯↑.
- D𝄫 (49/48) divides A♯↑–D♯′: the arithmetic mean of 7/4 and 7/3 is 49/24,
  which reduces to 49/48.

That leaves D without a chord. The second round gives the two notes it
needs: F♭ (9/7) divides D♭↓–G (arithmetic mean), and B♭ (9/5) divides G–D′
(harmonic mean of 3/2 and 9/4). The 15 notes are
everything the scale produces from itself, and they bring four more seventh
chords:

- C D♯ F♯↑ A♯↑, with the tritone. It is a subharmonic chord, the first harmonic
  contrast, and holds the minor triad D♯ F♯↑ A♯↑.
- D♭↓ E G B, the first chord without the tonic, so the harmony can move
  away from it. E gains a pure fifth and the minor triad E G B, and B is a
  leading note.
- D F♭ G B♭, with the second degree. G becomes a full degree, with the major
  triad G B D and the minor G B♭ D.
- D♯ F𝄪 A♯↑ D𝄫, a harmonic seventh built on a note that is itself a
  seventh. D𝄫 lies 36 cents above the tonic.

**18 notes: the extended scale.** Three more notes arise only between the two
scales: D𝄪 (49/40) is the arithmetic mean of E♭ and E, G𝄪 (49/30) that of A♭ and
A, and B♯ (49/25) then divides G𝄪–D𝄪′ (harmonic mean of 49/30 and 49/20). B♯ is the mirror of the utonal 50/49
and completes the last pair of the gamut; D𝄪 and G𝄪, a neutral third and
sixth, give it its chord, D𝄪 F♯↑ G𝄪 B♯.

**Smaller complete sets.** A piece may keep to less than a step. The core
with the tritone (8 notes) has three seventh chords, all containing the
tonic, which suits music over a drone. The core with D♭↓ and B (9 notes) has
harmony that leaves the tonic without the small steps around the tritone. A
single seventh chord is complete in itself. None of these is a step,
because splitting produces more notes than they hold.

**Pentatonic subscales.** Each core contains a pentatonic with steps of 7/6,
8/7 and 9/8 and no semitone, useful for melody: C D♯ F G A♯↑, the septimal
minor pentatonic, in otonal, and its mirror C E𝄫 F G B𝄫 in utonal. They are
not complete, and take their chords from the steps above. The ordinary
pentatonic C D E G A is not in the 7-note otonal core, which has no D, but it
is in the 15-note otonal step, where D (9/8) enters; the utonal scale has its
mirror C E♭ F A♭ B♭↓ at that step.

## Chords

A chord is any set of notes in which every interval is a ratio of the gamut.
A degree's chord is a seventh chord it belongs to, read upward from the
degree. A harmonic seventh is built upward from its lowest note, whose
overtones the others are; a subharmonic chord hangs from its top note, and is
entered by it (user-interface.md, Chord entry): the key for A♯↑ in otonal gives
A♯↑ F♯↑ D♯ C, and in utonal the key for C gives C A♭ F E𝄫, falling from the
key's own note. A chord is entered as a stack of four levels, the Bass, Tenor, Alto and Soprano, one to each octave: the Alto is the seventh
chord above, the Soprano its anchor and the one or two notes a larger chord of the library adds to the Alto (a ninth for the harmonic seventh), and the Bass and Tenor are the bass note
with its fifth above or below. In practice the fourth note is often dropped, which also keeps two
degrees of one seventh chord from sounding alike.

### 15 notes

The 7-note core has the rows of its own notes and the chords made of them.
The last column lists the major, minor and narrow triads the degree roots.

| C otonal | Chord | Proportion | Or | Triad |
|---|---|---|---|---|
| C | C E G A♯↑ | 4:5:6:7 | C D♯ F A (6:7:8:10), C D♯ F♯↑ A♯↑ (1/4:1/5:1/6:1/7) | C E G, major; C D♯ F, narrow major |
| D𝄫 | D𝄫 D♯ F𝄪 A♯↑ | 7:8:10:12 | | |
| D♭↓ | D♭↓ E G B | 1/4:1/5:1/6:1/7 | | |
| D | D F♭ G B♭ | 1/5:1/6:1/7:1/8 | | D F♭ G, narrow minor |
| D♯ | D♯ F A C′ | 7:8:10:12 | D♯ F♯↑ A♯↑ C′ (1/7:1/8:1/10:1/12), D♯ F𝄪 A♯↑ D𝄫′ (4:5:6:7) | D♯ F𝄪 A♯↑, major; D♯ F♯↑ A♯↑, minor |
| E | E G A♯↑ C′ | 5:6:7:8 | E G B D♭↓′ (1/7:1/8:1/10:1/12) | E G B, minor; E F𝄪 A, narrow major |
| F♭ | F♭ G B♭ D′ | 1/4:1/5:1/6:1/7 | | |
| F | F A C′ D♯′ | 4:5:6:7 | | F A C, major |
| F♯↑ | F♯↑ A♯↑ C′ D♯′ | 1/6:1/7:1/8:1/10 | | |
| F𝄪 | F𝄪 A♯↑ D𝄫′ D♯′ | 5:6:7:8 | | |
| G | G A♯↑ C′ E′ | 6:7:8:10 | G B D♭↓′ E′ (1/6:1/7:1/8:1/10), G B♭ D′ F♭′ (1/7:1/8:1/10:1/12) | G B D, major; G B♭ D, minor; G A♯↑ C, narrow major |
| A | A C′ D♯′ F′ | 5:6:7:8 | | A C E, minor |
| A♯↑ | A♯↑ C′ E′ G′ | 7:8:10:12 | A♯↑ C′ D♯′ F♯↑′ (1/5:1/6:1/7:1/8), A♯↑ D𝄫′ D♯′ F𝄪′ (6:7:8:10) | A♯↑ D𝄫 D♯, narrow major; A♯↑ C D♯, narrow minor |
| B♭ | B♭ D′ F♭′ G′ | 1/6:1/7:1/8:1/10 | | |
| B | B D♭↓′ E′ G′ | 1/5:1/6:1/7:1/8 | | B D♭↓ E, narrow minor |

| C utonal | Chord | Proportion | Or | Triad |
|---|---|---|---|---|
| C | C E𝄫 F A♭ | 1/5:1/6:1/7:1/8 | C E♭ G B𝄫 (1/7:1/8:1/10:1/12), C E𝄫 G♭↓ B𝄫 (7:8:10:12) | C E♭ G, minor; C E𝄫 F, narrow minor |
| D♭↓ | D♭↓ F A♭ B | 4:5:6:7 | | D♭↓ F A♭, major |
| D↓ | D↓ F G♯ B♭↓ | 5:6:7:8 | | |
| E𝄫 | E𝄫 F A♭ C′ | 1/4:1/5:1/6:1/7 | E𝄫 G♭↓ B𝄫 C′ (4:5:6:7), E𝄫 G𝄫 B𝄫 B♯ (1/7:1/8:1/10:1/12) | E𝄫 G♭↓ B𝄫, major; E𝄫 G𝄫 B𝄫, minor |
| E♭ | E♭ G B𝄫 C′ | 1/6:1/7:1/8:1/10 | | E♭ G𝄫 A♭, narrow minor |
| F | F A♭ C′ E𝄫′ | 1/7:1/8:1/10:1/12 | F A♭ B D♭↓′ (5:6:7:8), F G♯ B♭↓ D↓′ (6:7:8:10) | F A♭ C, minor; F G♯ B♭↓, narrow major |
| G𝄫 | G𝄫 B𝄫 B♯ E𝄫′ | 1/6:1/7:1/8:1/10 | | |
| G♭↓ | G♭↓ B𝄫 C′ E𝄫′ | 5:6:7:8 | | |
| G | G B𝄫 C′ E♭′ | 1/5:1/6:1/7:1/8 | | G B𝄫 C, narrow minor |
| G♯ | G♯ B♭↓ D↓′ F′ | 7:8:10:12 | | |
| A♭ | A♭ C′ E𝄫′ F′ | 1/6:1/7:1/8:1/10 | A♭ B D♭↓′ F′ (6:7:8:10) | A♭ C E♭, major; A♭ B D♭↓, narrow major |
| B𝄫 | B𝄫 C′ E♭′ G′ | 1/4:1/5:1/6:1/7 | B𝄫 C′ E𝄫′ G♭↓′ (6:7:8:10), B𝄫 B♯ E𝄫′ G𝄫′ (1/5:1/6:1/7:1/8) | B𝄫 C E𝄫, narrow major; B𝄫 B♯ E𝄫, narrow minor |
| B♭↓ | B♭↓ D↓′ F′ G♯′ | 4:5:6:7 | | B♭↓ D↓ F, major; B♭↓ D♭↓ F, minor |
| B | B D♭↓′ F′ A♭′ | 7:8:10:12 | | |
| B♯ | B♯ E𝄫′ G𝄫′ B𝄫′ | 1/4:1/5:1/6:1/7 | | |

### 18 notes

The extended step adds one seventh chord to each scale. It serves its four
notes, read upward from any of them, and brings these triads:

| Scale | Seventh chord | Proportion | Triads it brings |
|---|---|---|---|
| otonal | D𝄪 F♯↑ G𝄪 B♯ | 1/5:1/6:1/7:1/8 | G𝄪 D𝄫 D𝄪 major, G𝄪 B♯ D𝄪 minor, D𝄪 F♯↑ G𝄪 narrow minor |
| utonal | A♭↑ D𝄫′ F𝄫′ G♭↓′ | 4:5:6:7 | A♭↑ D𝄫 F𝄫 major, A♭↑ B♯ F𝄫 minor, F𝄫 G♭↓ A♭↑ narrow major |

### Triads and other chords

| Triad | Proportion | Divides |
|---|---|---|
| major | 4:5:6 | the fifth, at its arithmetic mean |
| minor | 10:12:15 = 1/4:1/5:1/6 | the fifth, at its harmonic mean |
| narrow major | 6:7:8 | the fourth, at its arithmetic mean |
| narrow minor | 21:24:28 = 1/6:1/7:1/8 | the fourth, at its harmonic mean |
| septimal diminished | 5:6:7, and its subharmonic form 1/5:1/6:1/7 | |

Each is three notes of a seventh chord of the gamut. For A C E in otonal,
and A♭ C E♭ in utonal, that chord (G♭↓ A C E, A♭ C E♭ F♯↑) also needs the
other scale's tritone, so within its own scale the triad stands alone. The
subminor and supermajor triads
(6:7:9, 14:18:21) hold a 9/7, the ratio of a superpartient note; they are
admitted as dissonant chords.

Beyond the seventh chords, the rule admits chords that contain a semitone.
The otonal scale has the major seventh chord F A C E (8:10:12:15) and, with
B, C E G B as well. Several chords of the otonal core sound D♯ (7/6)
against E (5/4), a 15/14 apart. Two of them are familiar:

- C D♯ E A♯↑ (12:14:15:21) is the harmonic seventh without its fifth, with
  D♯ added: a 7♯9 chord with no fifth. The 7♯9 is nicknamed the Hendrix
  chord, after the E7♯9 of Jimi Hendrix's "Purple Haze", though jazz players
  used it earlier. Its sound is the major third held against the blue third,
  and convention spells that sharp ninth D♯, as this notation spells 7/6. So
  the chord appears here with its blue note at the pure septimal third that
  blues players bend towards.
- C D♯ E A (12:14:15:20) is the minor triad A C E with D♯, a 7/5 above the
  A: A minor with its augmented fourth sounding as well.

The minor seventh A C E G (10:12:15:18) is a chord of the library too, its own mirror (1/10:1/12:1/15:1/18 is the same set of notes
read downward), so it has no subharmonic form. It is last in the list of each of its notes, so it gives no key a different
first chord.

### Five-note chords

The chord palette at a size of five offers these, and a chord key with Shift looks among them for the Soprano of its
Alto (user-interface.md, Chord entry). Each kind has a subharmonic form, and a downward chord is named by the note it hangs from, the one that corresponds to the root of its upward form.

| Kind | Proportion | Notes above the lowest |
|---|---|---|
| harmonic ninth | 4:5:6:7:9 | 5/4, 3/2, 7/4, 9/4 |
| subharmonic ninth | 1/4:1/5:1/6:1/7:1/9 | 9/8, 9/7, 3/2, 9/5 |
| major ninth | 8:10:12:15:18 | 5/4, 3/2, 15/8, 9/4 |
| subharmonic major ninth | 1/8:1/10:1/12:1/15:1/18 | 6/5, 3/2, 9/5, 9/4 |
| 7♯9 with fifth | 12:14:15:18:21 | 7/6, 5/4, 3/2, 7/4 |
| subharmonic 7♯9 with fifth | 1/12:1/14:1/15:1/18:1/21 | 7/6, 7/5, 3/2, 7/4 |
| minor ninth | 20:24:30:36:45 | 9/8, 6/5, 3/2, 9/5 |
| subharmonic minor ninth | 1/20:1/24:1/30:1/36:1/45 | 9/8, 5/4, 3/2, 15/8 |
| septimal minor ninth | 20:24:30:35:45 | 9/8, 6/5, 3/2, 7/4 |
| subharmonic septimal minor ninth | 1/20:1/24:1/30:1/35:1/45 | 9/8, 9/7, 3/2, 15/8 |

The minor ninth and the septimal minor ninth (a 7sus2 with its minor third added) have the same notes as the subharmonic major
ninth and the subharmonic 7sus2 with a fifth, read upward from their lowest note instead of downward from their top.
They come after the older kinds in every list, so no key's first chord changes.

The nine older kinds are the harmonic ninth, the subharmonic ninth, the major ninth, the subharmonic major ninth, the 7♯9 with fifth and
its subharmonic form, and the three more that only otonal or only utonal has. A degree's list is every chord of these kinds that contains it,
read upward from it: chords from a lower step first, then harmonic ninths and their subharmonic forms, major ninths and theirs, 7♯9 chords and
theirs, then the chord named after the degree itself. Degrees with none (D𝄫, for one) have only their four-note chords.

Otonal, on C (transpose with the tonic):

| Degree | Five-note chords |
|---|---|
| C | F harmonic ninth from C, F major ninth from C, C 7♯9 with fifth, C harmonic ninth, D subharmonic ninth from C, C major ninth, B subharmonic major ninth from C, A♯↑ subharmonic 7♯9 with fifth from C, A minor ninth from C, D subharmonic minor ninth from C, G subharmonic minor ninth from C, A septimal minor ninth from C, D subharmonic septimal minor ninth from C |
| D♭↓ | B subharmonic ninth from D♭↓ |
| D | C harmonic ninth from D, D subharmonic ninth, C major ninth from D, D subharmonic minor ninth, D subharmonic septimal minor ninth |
| D♯ | F harmonic ninth from D♯, C 7♯9 with fifth from D♯, A♯↑ subharmonic 7♯9 with fifth from D♯ |
| E | F major ninth from E, C 7♯9 with fifth from E, C harmonic ninth from E, B subharmonic ninth from E, C major ninth from E, B subharmonic major ninth from E, A minor ninth from E, D subharmonic minor ninth from E, G subharmonic minor ninth from E, A septimal minor ninth from E |
| F♭ | D subharmonic ninth from F♭, D subharmonic septimal minor ninth from F♭ |
| F | F harmonic ninth, F major ninth, G subharmonic minor ninth from F |
| F♯↑ | A♯↑ subharmonic 7♯9 with fifth from F♯↑ |
| G | F harmonic ninth from G, F major ninth from G, C 7♯9 with fifth from G, C harmonic ninth from G, B subharmonic ninth from G, D subharmonic ninth from G, C major ninth from G, B subharmonic major ninth from G, A♯↑ subharmonic 7♯9 with fifth from G, A minor ninth from G, D subharmonic minor ninth from G, G subharmonic minor ninth, D subharmonic septimal minor ninth from G |
| A | F harmonic ninth from A, F major ninth from A, B subharmonic ninth from A, B subharmonic major ninth from A, A minor ninth, G subharmonic minor ninth from A, A septimal minor ninth |
| A♯↑ | C 7♯9 with fifth from A♯↑, C harmonic ninth from A♯↑, A♯↑ subharmonic 7♯9 with fifth |
| B♭ | D subharmonic ninth from B♭ |
| B | B subharmonic ninth, C major ninth from B, B subharmonic major ninth, A minor ninth from B, D subharmonic minor ninth from B, A septimal minor ninth from B, D subharmonic septimal minor ninth from B |

Utonal, on C:

| Degree | Five-note chords |
|---|---|
| C | G subharmonic ninth from C, G subharmonic major ninth from C, C subharmonic 7♯9 with fifth, B♭↓ harmonic ninth from C, C subharmonic ninth, D♭↓ major ninth from C, C subharmonic major ninth, E𝄫 7♯9 with fifth from C, F minor ninth from C, B♭↓ minor ninth from C, E♭ subharmonic minor ninth from C, B♭↓ septimal minor ninth from C, E♭ subharmonic septimal minor ninth from C |
| D♭↓ | D♭↓ harmonic ninth, D♭↓ major ninth, C subharmonic major ninth from D♭↓, B♭↓ minor ninth from D♭↓, E♭ subharmonic minor ninth from D♭↓, B♭↓ septimal minor ninth from D♭↓, E♭ subharmonic septimal minor ninth from D♭↓ |
| D↓ | B♭↓ harmonic ninth from D↓ |
| E𝄫 | C subharmonic 7♯9 with fifth from E𝄫, C subharmonic ninth from E𝄫, E𝄫 7♯9 with fifth |
| E♭ | G subharmonic ninth from E♭, G subharmonic major ninth from E♭, D♭↓ harmonic ninth from E♭, D♭↓ major ninth from E♭, F minor ninth from E♭, E♭ subharmonic minor ninth, E♭ subharmonic septimal minor ninth |
| F | G subharmonic ninth from F, G subharmonic major ninth from F, C subharmonic 7♯9 with fifth from F, D♭↓ harmonic ninth from F, B♭↓ harmonic ninth from F, C subharmonic ninth from F, D♭↓ major ninth from F, C subharmonic major ninth from F, E𝄫 7♯9 with fifth from F, F minor ninth, B♭↓ minor ninth from F, E♭ subharmonic minor ninth from F, B♭↓ septimal minor ninth from F |
| G♭↓ | E𝄫 7♯9 with fifth from G♭↓ |
| G | G subharmonic ninth, G subharmonic major ninth, F minor ninth from G |
| G♯ | B♭↓ harmonic ninth from G♯, B♭↓ septimal minor ninth from G♯ |
| A♭ | G subharmonic major ninth from A♭, C subharmonic 7♯9 with fifth from A♭, D♭↓ harmonic ninth from A♭, C subharmonic ninth from A♭, D♭↓ major ninth from A♭, C subharmonic major ninth from A♭, F minor ninth from A♭, B♭↓ minor ninth from A♭, E♭ subharmonic minor ninth from A♭, E♭ subharmonic septimal minor ninth from A♭ |
| B𝄫 | G subharmonic ninth from B𝄫, C subharmonic 7♯9 with fifth from B𝄫, E𝄫 7♯9 with fifth from B𝄫 |
| B♭↓ | B♭↓ harmonic ninth, C subharmonic ninth from B♭↓, C subharmonic major ninth from B♭↓, B♭↓ minor ninth, B♭↓ septimal minor ninth |
| B | D♭↓ harmonic ninth from B |

### Six-note chords

The harmonic fifteenth is the harmonic seventh with the two notes the next octave of the series adds, the 9th and the 15th harmonic, and
the subharmonic fifteenth is its mirror, hanging from its first note. A chord key with Shift looks for one last (user-interface.md,
Chord entry), after the Alto's own ninth and the five-note chords, so Shift never gives it; it is in the chord palette at a size of six,
where it writes the Soprano's anchor, the ninth and the fifteenth, and the closing note.

| Kind | Proportion | Notes above the lowest |
|---|---|---|
| harmonic fifteenth | 8:9:10:12:14:15 | 9/8, 5/4, 3/2, 7/4, 15/8 |
| subharmonic fifteenth | 1/8:1/9:1/10:1/12:1/14:1/15 | 15/14, 5/4, 3/2, 5/3, 15/8 |

On C otonal: C D E G A♯↑ B ("C harmonic fifteenth"), F G A C D♯ E ("F harmonic fifteenth") and, downward, B A G E D♭↓ C
("B subharmonic fifteenth"). A key whose scale has the ninth but not the fifteenth gets the ninth chord; a chord of the seventh with only
the fifteenth is not in the library.

### The 7sus2 and the subharmonic 7♯9

Two kinds of four-note chord are not in the lists of seventh chords above, and
are offered after them: the **7sus2**, a seventh chord with its ninth in place
of its third (4:6:7:9, subharmonic 1/4:1/6:1/7:1/9), and the subharmonic form of
the 7♯9 (1/12:1/14:1/15:1/21). Each is built from every note that has the other
three in the scale. Chord entry gives a note its own such chord first when the
note has no run (user-interface.md, Chord entry): the 7sus2 to a note that has
the 6, the 7 and the 9 and lacks the 5, and the 7♯9 chords to the notes that
are their roots or top notes.

## Names

A harmonic seventh (4:5:6:7) is named by its root, the lowest note; a subharmonic
seventh (1/4:1/5:1/6:1/7) is named by its top note, its root too. Every downward chord of the library, of any size, is named the same way,
by the note it hangs from (D B♭ G F♭ C is "D subharmonic ninth"), and "from X" is added only
where it is read from another note. The status
line and the chord palette use it: C E G A♯↑ is "C harmonic seventh", and C D♯
F♯↑ A♯↑ is "A♯↑ subharmonic seventh" ("A♯↑ subharmonic seventh from C" read upward from C).

## Borrowed chords

The gamut has twenty seventh chords. Each scale has seven made of its own notes,
and six more take notes from both scales. `model/Division.h` is the one table that
gives each scale three of the six, which it may borrow: the notes of such a chord
that the scale lacks are its borrowed notes. Brackets mark them; notes are
identified by their ratios.

| Otonal may borrow | Utonal may borrow |
|---|---|
| E subharmonic seventh: [G♭↓] A C E | A♭ harmonic seventh: A♭ C E♭ [F♯↑] |
| D♭↓ subharmonic seventh: [F𝄫] [G♭↓] [B𝄫] D♭↓ | B harmonic seventh: B [D♯] [F♯↑] [G𝄪] |
| B𝄫 harmonic seventh: [B𝄫] D♭↓ F♭ G | D♯ subharmonic seventh: F G♯ B [D♯] |

So otonal borrows F𝄫 60/49, G♭↓ 10/7 and B𝄫 12/7, and utonal borrows D♯ 7/6,
F♯↑ 7/5 and G𝄪 49/30. In 53-EDO none of them shares a key with a note of the
borrowing scale. The scales themselves do not change (18 notes, the same layouts and
step view): a borrowed note has no key of its own and appears only as a note of a
chord, tuned to its ratio like any note of the gamut. Chord entry offers these chords
while the song's "borrowed chords" setting is on, which a new song has (user-interface.md, Chord palette).
In 31-EDO a borrowed note never takes the key of a note of the scale, and a chord is
offered only if every note it needs is available there: otonal keeps G♭↓ and B𝄫 but
not F𝄫, utonal keeps D♯ and F♯↑ but not G𝄪.

## The diamond scale

**Diamond** is the 7-limit tonality diamond itself, every ratio between two of
1, 3, 5 and 7: the two 7-note cores and the two tritones, 13 notes.

| Note | C | E𝄫 | D♯ | E♭ | E | F | F♯↑ | G♭↓ | G | A♭ | A | B𝄫 | A♯↑ |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Ratio | 1/1 | 8/7 | 7/6 | 6/5 | 5/4 | 4/3 | 7/5 | 10/7 | 3/2 | 8/5 | 5/3 | 12/7 | 7/4 |

Each note has a key of its own in 53-EDO and in 31-EDO, and the Launchpad's
step view steps through its 13 keys. A note's chords are those of otonal, then
those of utonal, then the chords that take notes from both, and a chord is
offered only if all its notes are notes of the diamond, so it has eight seventh
chords: C E G A♯↑, F A C D♯ and C D♯ F♯↑ A♯↑ from otonal, E𝄫 F A♭ C, B𝄫 C E♭
G and E𝄫 G♭↓ B𝄫 C from utonal, and two that take notes from both scales and
need none outside the 13: G♭↓ A C E (E subharmonic seventh) and A♭ C E♭ F♯↑ (A♭
harmonic seventh).

**A key with two ratios.** In 53-EDO four keys of the gamut carry one ratio
of each scale. The scale decides which one a song has, and no scale holds both:

| Key | Name | Otonal ratio | Utonal ratio |
|---|---|---|---|
| 2 | D𝄫 | 49/48 | 50/49 |
| 5 | D♭↓ | 15/14 | 16/15 |
| 48 | B | 15/8 | 28/15 |
| 51 | B♯ | 49/25 | 96/49 |

## The gamut

The gamut has 33 ratios: the tonic, F and G, which both scales share, and
fifteen notes of each scale, every otonal note the mirror of a utonal one.
The number after a ratio is its key in 53-EDO.

| Notes | Otonal | | Utonal | |
|---|---|---|---|---|
| 7 | E | 5/4, 17 | A♭ | 8/5, 36 |
| 7 | A♯↑ | 7/4, 43 | E𝄫 | 8/7, 10 |
| 7 | D♯ | 7/6, 12 | B𝄫 | 12/7, 41 |
| 7 | A | 5/3, 39 | E♭ | 6/5, 14 |
| 15 | D | 9/8, 9 | B♭↓ | 16/9, 44 |
| 15 | B | 15/8, 48 | D♭↓ | 16/15, 5 |
| 15 | D♭↓ | 15/14, 5 | B | 28/15, 48 |
| 15 | F♯↑ | 7/5, 26 | G♭↓ | 10/7, 27 |
| 15 | F𝄪 | 35/24, 29 | G𝄫 | 48/35, 24 |
| 15 | D𝄫 | 49/48, 2 | B♯ | 96/49, 51 |
| 15 | F♭ | 9/7, 19 | G♯ | 14/9, 34 |
| 15 | B♭ | 9/5, 45 | D↓ | 10/9, 8 |
| 18 | D𝄪 | 49/40, 16 | A♭↑ | 80/49, 37 |
| 18 | G𝄪 | 49/30, 38 | F𝄫 | 60/49, 15 |
| 18 | B♯ | 49/25, 51 | D𝄫 | 50/49, 2 |

C is key 0, F (4/3) key 22 and G (3/2) key 31; they are in both scales from
the 3-note step.

**Pairs and superpartient notes.** Dividing an interval at its arithmetic
and harmonic means gives a pair of ratios, the larger otonal and the smaller
utonal. Starting from the octave and dividing toward the tonic gives the
pairs (3/2, 4/3), (5/4, 6/5), (7/6, 8/7), (9/8, 10/9), (15/14, 16/15) and
(49/48, 50/49), the only six with no prime above 7. Each is in the gamut
with its mirror. The other ten notes are superpartient: they stand at a
superparticular ratio from neither the tonic nor its octave, and are
dissonant by design. They are the tritones 7/5 and 10/7, then 9/7 and 14/9,
35/24 and 48/35, 49/40 and 60/49, 49/30 and 80/49, and each gives a pair
note its seventh chord. The thirteen ratios between two of 1, 3, 5 and 7,
the 7-limit tonality diamond, are the two cores and the tritones.

## Tuning

53-EDO is the default tuning, and every note of a scale has a key of its own
in it. Four keys carry two ratios, one of each scale (keys 2, 5, 48 and 51);
the song's scale decides which.

**Ratio and sounding pitch.** A chord's ratio definition is exact: the
intervals are the gamut's whole-number ratios. What sounds is the tuning's
step moved by a stored correction, and a correction is rounded: to the
nearest 1/16 cent where it fits (up to 15 15/16 cents), otherwise to the
nearest cent (up to 255), and a correction needing more is not written and
leaves the note tempered ([user-interface.md](user-interface.md#just-intonation)).
So a note is within 1/32 cent of its ratio where the fine correction fits,
within half a cent where only the coarse one does, and a key with no gamut
note stays tempered. After `apply-just-intonation-region` this is the
pitch of a typed or recorded note. A note played live is given the same rounded
correction, so the same bound applies to the correction it receives; how
exactly an instrument then renders that pitch is not specified here, and a
sampled instrument's partials need not be whole multiples of it (README,
Pianos and Just Intervals). A note
borrowed from the other scale is tuned the same way. Without correction
53-EDO is within 5 cents of every ratio of the core, 10 cents at 15 notes
and 11 cents at 18.

**31-EDO.** The ratio-based lookup works for all 18 notes of either scale:
their 18 ratios fall on 18 distinct nearest steps, so each note has a key of
its own there, within 6 cents of its ratio for the core and about 11 beyond.
Utonal A♭↑ (80/49) has step 22, while plain A♭ (8/5) has step 21. The
ratio-keyed parts follow: the correction a key gets, the note keyboard
(`q`, number row), and chord availability, which counts a chord when every
note it needs has its own step (borrowed notes aside, above). What 31-EDO does
not have is the 53-EDO arrow, so the limitations that remain are about names
and layouts:

- A typed or spelled name ignores `↑` and `↓`, so utonal `A♭↑` is step 21,
  the same as `A♭`; step 22 is typed as `G𝄪`, which in an otonal song is
  49/30 and in a utonal song plays 80/49. The scale's list of degree names
  (used by the Launchpad's step view) is built from spellings, so in utonal
  it names step 21 twice and has no name for step 22.
- The Launchpad's lattice layout of the gamut is 53-EDO only; other tunings
  have the whole-tone/semitone keyboard ([launchpad.md](launchpad.md)).

12, 19 and 24-EDO are much coarser: the septimal ratios lie 19 to 35 cents
from their keys and those of 5 about 15, and many gamut notes share a key.

## Technical details

**The diamond.** The 7-limit tonality diamond was first set out by Max Meyer
(1929); Harry Partch's diamond is its 11-limit form. Its thirteen notes are
the notes of the eight seventh chords that contain the tonic: the two cores
and the two tritones. Two of the eight, G♭↓ A C E and A♭ C E♭ F♯↑, take
notes from both scales and belong to neither.

**The pairs converge.** The two members of a pair lie ever closer: 204, 71,
36, 22, 7.7 and 0.7 cents apart. Four pairs of the gamut are 2401/2400, about
0.72 cents, apart: otonal 49/48 and utonal 50/49, the neutral thirds 49/40
and 60/49, the neutral sixths 49/30 and 80/49, and 49/25 and 96/49. Each is
too close to hear as two pitches in most musical contexts. That is the
reason the 18-note step is the last: within the prime limit 7 there are no
further pairs. It is a claim about those pairs only; the otonal and utonal
scales as wholes stay distinct, since their other notes lie a great deal
farther apart.

**Series.** Every note of the 7-note otonal core is a harmonic of the F a
fifth below the tonic, and the tonic is harmonic 12, identity 3, not the
fundamental. D (9/8) and B (15/8) are harmonics 27 and 45 of that F; the
other later notes are not in the series. In Partch's terms the core is the
Otonalities on 1/1 and 4/3 put together; his own Otonalities and
Utonalities are chords.

**Sources.** The arithmetic and harmonic means go back to Archytas; Zarlino
(1558) applied them to the fifth to get the major and minor triads, as told
for the present day in Kyle Gann's *The Arithmetic of Listening* (2019); the
diamond is Meyer's (*The Musician's Arithmetic*, 1929) and otonality and utonality are Partch's
(*Genesis of a Music*, 1949); the mirror is the harmonic dualism of
Hauptmann, von Oettingen and Riemann. The scales, the extension of the
diamond, the chord rule and the narrow triads with their names are the
author's own.

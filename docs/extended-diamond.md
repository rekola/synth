# The Extended Diamond: gamut, scales and chords

**Otonal** and **utonal** are the application's two default scales. Each has 17
notes in 7-limit just intonation, and each is the other turned upside down
(r → 2/r). Both are drawn from one gamut of 27 ratios, the **Extended Diamond**.
Everything here is given on C and can be built on any tonic.

The scales are made for three things:

- **Chords.** Each scale grows from a core of seven notes that holds its simplest
  chords. Every one of its notes carries at least a power chord, and most a triad or a
  seventh chord, in pure intervals.
- **Character.** Otonal and utonal sound different. They are not two spellings of
  one collection, and neither is a completed version of the other.
- **Melody.** The notes lie widest apart towards the middle of the octave and closest near the
  tonic and its octave, where a line needs small steps to arrive and leave. Both
  tritones are there. This is an aim and not a rule: the steps do not
  shrink one by one towards the ends.

It is not an aim that every note has a seventh chord, that the gamut is closed under
some operation, or that no two of its ratios fall on one key of a tuning.

**Notation.** Notes have the names of the project's Johnston-inspired 53-EDO notation (README,
Scales and Tunings): the natural notes are the just major scale, and an
arrow raises or lowers a note by one step of 53-EDO. A ratio has the name of the
key nearest to it: 7/4 is A♯↑, 7/6 is D♯, 8/7 is E𝄫 and 12/7 is B𝄫. D♭↓ and B
each name two ratios, one in each scale (see
[Two ratios on a key](#two-ratios-on-a-key)). A prime marks a note an octave up.

## Construction

### Two means

An interval from x to y can be divided in two ways that give simple ratios:

- the **arithmetic mean** (x + y)/2, which puts the larger part below. The mean of
  C and C′ is G (3/2), and that of C and G is E (5/4), a major triad.
- the **harmonic mean** 2xy/(x + y), which puts the larger part above. The mean of
  C and C′ is F (4/3), and that of C and G is E♭ (6/5), a minor triad.

Arithmetic means lead towards the overtone series (4:5:6:7), harmonic means
towards its mirror, the undertones (1/4:1/5:1/6:1/7). Turning an interval upside down
turns one mean into the other. That is why the two scales are mirrors.

### The cores

The octave divided both ways gives F and G, the frame of both scales. The four
spans that the frame makes are then divided once more, by the arithmetic mean for
otonal and by the harmonic mean for utonal:

| Span | Otonal Core | Utonal Core |
|---|---|---|
| C – F | D♯ 7/6 | E𝄫 8/7 |
| C – G | E 5/4 | E♭ 6/5 |
| F – C′ | A 5/3 | A♭ 8/5 |
| G – C′ | A♯↑ 7/4 | B𝄫 12/7 |

The **Otonal Core** is C D♯ E F G A A♯↑ and the **Utonal Core** is C E𝄫 E♭ F G A♭ B𝄫. The
otonal one is the two harmonic sevenths C E G A♯↑ and F A C D♯ put together, all
harmonics (12, 14, 15, 16, 18, 20 and 21) of the F a fifth below the tonic; the
utonal one is C A♭ F E𝄫 and G E♭ C B𝄫, undertones of the G a fifth above. The
cores are the foundation of the scales and not scales of their own in the
application.

### Superparticular families

A superparticular ratio is (n + 1)/n. The odd numbers 5, 7, 9 and 15 each give
two of them, one for each scale, and the ratios as far below the octave as those
are above the tonic:

| n | Otonal: n/(n − 1) | Otonal: 2n/(n + 1) | Utonal: (n + 1)/n | Utonal: 2(n − 1)/n |
|---|---|---|---|---|
| 5 | E 5/4 | A 5/3 | E♭ 6/5 | A♭ 8/5 |
| 7 | D♯ 7/6 | A♯↑ 7/4 | E𝄫 8/7 | B𝄫 12/7 |
| 9 | D 9/8 | B♭ 9/5 | D↓ 10/9 | B♭↓ 16/9 |
| 15 | D♭↓ 15/14 | B 15/8 | D♭↓ 16/15 | B 28/15 |

The families of 5 and 7 are the cores. Those of 9 and 15 bring the notes nearer the
tonic and its octave: the larger n is, the closer the pair lies to them.

### Tritones and shared superpartients

Four notes are at no superparticular ratio from the tonic or its octave. They are
means between notes of the families, and both scales have all four:

| Note | Ratio | Mean |
|---|---|---|
| F♭ | 9/7 | harmonic, of D (9/8) and G (3/2) |
| F♯↑ | 7/5 | harmonic, of D♯ (7/6) and A♯↑ (7/4) |
| G♭↓ | 10/7 | harmonic, of E (5/4) and A (5/3) |
| G♯ | 14/9 | harmonic, of F♯↑ (7/5) and A♯↑ (7/4) |

F♯↑ and G♭↓, the two tritones, mirror each other, and so do F♭ and G♯. F♯↑ is the
*principal tritone* of otonal, the one that makes a seventh chord with its core
(C D♯ F♯↑ A♯↑), and G♭↓ that of utonal (E𝄫 G♭↓ B𝄫 C).

### Edge pitches

One more note on each side of the tonic closes the approach to it. All four come
from one construction, the two means of a span that crosses the octave:

| Span | Arithmetic mean (otonal) | Harmonic mean (utonal) |
|---|---|---|
| B𝄫 12/7 – D♭↓′ 15/7 | B♯↓ 27/14 | B↑ 40/21 |
| B 28/15 – D♯′ 7/3 | C♯↑ 21/10 = 21/20 | C♯ 56/27 = 28/27 |

The two spans mirror each other. The four ratios belong to the superparticular families of 21 and 27,
which are not complete in the gamut: their other members (22/21, 21/11, 27/26 and
52/27) need the primes 11 and 13.

The gamut stops here. Dividing further goes on giving 7-limit ratios; that
these 27 are enough is a musical choice, not a proof.

## The scales

| Otonal | Ratio | 53-EDO | | Utonal | Ratio | 53-EDO |
|---|---|---|---|---|---|---|
| **C** | 1/1 | 0 | | **C** | 1/1 | 0 |
| C♯↑ | 21/20 | 4 | | C♯ | 28/27 | 3 |
| D♭↓ | 15/14 | 5 | | D♭↓ | 16/15 | 5 |
| D | 9/8 | 9 | | D↓ | 10/9 | 8 |
| **D♯** | 7/6 | 12 | | **E𝄫** | 8/7 | 10 |
| **E** | 5/4 | 17 | | **E♭** | 6/5 | 14 |
| F♭ | 9/7 | 19 | | F♭ | 9/7 | 19 |
| **F** | 4/3 | 22 | | **F** | 4/3 | 22 |
| F♯↑ | 7/5 | 26 | | F♯↑ | 7/5 | 26 |
| G♭↓ | 10/7 | 27 | | G♭↓ | 10/7 | 27 |
| **G** | 3/2 | 31 | | **G** | 3/2 | 31 |
| G♯ | 14/9 | 34 | | G♯ | 14/9 | 34 |
| **A** | 5/3 | 39 | | **A♭** | 8/5 | 36 |
| **A♯↑** | 7/4 | 43 | | **B𝄫** | 12/7 | 41 |
| B♭ | 9/5 | 45 | | B♭↓ | 16/9 | 44 |
| B | 15/8 | 48 | | B | 28/15 | 48 |
| B♯↓ | 27/14 | 50 | | B↑ | 40/21 | 49 |

The core of each scale is in bold. Read one column down and the other up to see the
mirror: C♯↑ 21/20 and B↑ 40/21, D♭↓ 15/14 and B 28/15, and so on.

**Gamut and scale.** The Extended Diamond has 27 ratios: the seven that both scales
have (C F♭ F F♯↑ G♭↓ G G♯) and ten of each scale's own. Every note of the gamut is a
note of a scale. The three things of this document are different in kind:

- The **gamut** is every pitch there is.
- A **scale** is a choice of roots from it and the direction that harmony leans in. It is a
  frame to compose in, and forbids no note.
- A **chord** is a structure built on one root.

A song in either scale is tuned with the whole gamut, so every note of the other scale is at hand at its exact ratio.

**Diamond and Extended Diamond.** The **Diamond** is the 7-limit tonality diamond, every
ratio between two of 1, 3, 5 and 7: 13 notes, the two cores and the two tritones. It is a
scale of the application too ([below](#the-diamond-scale)). The Extended Diamond holds
all of it and adds seven mirrored pairs: 28/27 and 27/14, 21/20 and 40/21, 16/15 and 15/8,
15/14 and 28/15, 10/9 and 9/5, 9/8 and 16/9, 9/7 and 14/9.

## Chords

### Anchored chords

A chord is built from one note, its **anchor**, in one of two directions. A
**harmonic** chord rises from its anchor and a **subharmonic** one hangs from it,
the first with the ratios of the overtones 4:5:6:7, the second with those of the
undertones 1/4:1/5:1/6:1/7. It is built in steps, each on top of the one before:

| Member | Harmonic | Subharmonic | Chord so far | Register |
|---|---|---|---|---|
| anchor | 1/1 | 1/1 | a single note | Bass |
| fifth | × 3/2 | ÷ 3/2 | power chord | Tenor |
| third | × 5/4 | ÷ 5/4 | triad | Alto |
| seventh | × 7/4 | ÷ 7/4 | seventh chord | Alto |

A step is there only if its exact ratio is in the gamut, and building stops at the first
that is not. No other interval ever takes its place. A direction without a fifth
has no chord. One with a fifth and no third is a power chord, which is a complete
Tenor and no Alto. A triad without a seventh is a complete Alto.

A subharmonic triad is what is usually called a minor triad: C F A♭, hanging from C,
is F minor. The chord is named after its anchor ("C subharmonic triad").

### Native roots and borrowed notes

The notes of the song's own scale are its *native roots*, and the scale says which chord each prefers.
The other members of a chord may be **borrowed** from the other scale: otonal G has the subharmonic seventh G C [E♭] [B𝄫],
where the brackets mark borrowed notes. Borrowing is always on, and changes nothing about the scale. Chord entry and the chord
palette say "(borrowed)" of such a chord.

A **borrowed root** is another thing: a chord built on a note that only the other scale has. It is that scale's chord,
in the direction that scale prefers, and the name says which: "E𝄫 harmonic seventh (utonal)" in an otonal song. It is played by
choosing the root, and the song's scale stays what it was.

| | Computer keyboard | Launchpad (53-EDO) |
|---|---|---|
| Keys or pads | the 17 notes of the song's scale | those, and the other scale's: every note of the gamut |
| Roots | native ones | native and borrowed ones |
| Two ratios on a key | the scale's own | the scale's own |

A note that both scales have takes the chord it has in the song's scale.

### The preferred direction

Many notes have a chord in both directions. The one a key plays is its **preferred**
chord, and one rule finds it:

1. Only a direction with a fifth counts.
2. The one with more notes of the scale itself, the anchor not counted, comes first.
3. If they are equal, the one with more notes in all.
4. If they are still equal, the harmonic one in otonal and the subharmonic one in utonal.

"The scale" is the one the root is a note of, which for a borrowed root is not the song's.

A note has the same preferred chord in every register, so its Tenor is always the
beginning of its Alto. The other direction stays available in the chord
palette.

### The chords of otonal

The members are in the order fifth, third, seventh.

| Anchor | Preferred chord | Other direction |
|---|---|---|
| C | harmonic seventh: G E A♯↑ | subharmonic seventh: F [A♭] [E𝄫] |
| C♯↑ | subharmonic fifth: F♯↑ | |
| D♭↓ | subharmonic triad: G♭↓ [B𝄫] | |
| D | subharmonic seventh: G B♭ F♭ | |
| D♯ | subharmonic seventh: G♯ [B] F | harmonic fifth: A♯↑ |
| E | subharmonic seventh: A C G♭↓ | harmonic fifth: B |
| F♭ | harmonic fifth: B♯↓ | subharmonic fifth: [B𝄫] |
| F | harmonic seventh: C A D♯ | subharmonic triad: [B♭↓] [D♭↓] |
| F♯↑ | harmonic triad: C♯↑ A♯↑ | subharmonic fifth: [B] |
| G♭↓ | harmonic fifth: D♭↓ | subharmonic triad: [B↑] [E𝄫] |
| G | harmonic triad: D B | subharmonic seventh: C [E♭] [B𝄫] |
| G♯ | harmonic fifth: D♯ | subharmonic fifth: [C♯] |
| A | subharmonic seventh: [D↓] F [B↑] | harmonic fifth: E |
| A♯↑ | subharmonic seventh: D♯ F♯↑ C | |
| B♭ | subharmonic fifth: [E♭] | |
| B | subharmonic seventh: E G D♭↓ | |
| B♯↓ | subharmonic fifth: F♭ | |

[B] and [D♭↓] are the utonal 28/15 and 16/15, not the otonal notes of the same names.

### The chords of utonal

These are the mirror of the table above, note for note, with harmonic and subharmonic
exchanged.

| Anchor | Preferred chord | Other direction |
|---|---|---|
| C | subharmonic seventh: F A♭ E𝄫 | harmonic seventh: G [E] [A♯↑] |
| C♯ | harmonic fifth: G♯ | |
| D♭↓ | harmonic seventh: A♭ F B | |
| D↓ | harmonic fifth: [A] | |
| E𝄫 | harmonic seventh: B𝄫 G♭↓ C | |
| E♭ | harmonic seventh: [B♭] G [C♯↑] | subharmonic fifth: A♭ |
| F♭ | subharmonic fifth: B𝄫 | harmonic fifth: [B♯↓] |
| F | subharmonic triad: B♭↓ D♭↓ | harmonic seventh: C [A] [D♯] |
| F♯↑ | subharmonic fifth: B | harmonic triad: [C♯↑] [A♯↑] |
| G♭↓ | subharmonic triad: B↑ E𝄫 | harmonic fifth: [D♭↓] |
| G | subharmonic seventh: C E♭ B𝄫 | harmonic triad: [D] [B] |
| G♯ | subharmonic fifth: C♯ | harmonic fifth: [D♯] |
| A♭ | harmonic seventh: E♭ C F♯↑ | subharmonic fifth: D♭↓ |
| B𝄫 | harmonic seventh: F♭ [D♭↓] G | subharmonic fifth: E𝄫 |
| B♭↓ | harmonic seventh: F D↓ G♯ | |
| B | harmonic triad: F♯↑ [D♯] | |
| B↑ | harmonic fifth: G♭↓ | |

[B] and [D♭↓] are the otonal 15/8 and 15/14 here.

In each scale all 17 notes have a power chord. Eleven have an Alto: eight a seventh chord and three a
triad. The chords of the other six end at the Tenor. Four preferred chords need a borrowed
note.

### The register model

The four registers each ask something different of the scale:

| Register | What it plays |
|---|---|
| Bass | a single note |
| Tenor | the power chord of a note's preferred chord |
| Alto | the triad or seventh chord of a note's preferred chord |
| Soprano | not settled |

The Bass and the Tenor are there for every note of the gamut. An Alto is there only
where the third is: a power chord is a Tenor and is never written as an Alto, so a note without a third has
an Alto only where one of its other chords is chosen in the palette.

The registers are independent. A bass is a note of its own that decides no chord and is stopped by none; under a chord it only
adds to the name ("C harmonic seventh / F"). What the Bass may come to decide is open, and so is the Soprano:
the larger chords of the library can be chosen, but none is taken to be what follows an Alto. [Chord entry](user-interface.md#chord-entry) says
which keys play which register.

## The chord library

The anchored chords are what a key plays. The chord palette also
*recognizes and offers* chords of other forms, and any notes can be written by hand. A chord is in the
library of a scale if it has one of the forms below, its notes are all ratios
of the gamut, and the note it is named after is a note of the scale. Its other
notes may be borrowed; chords without a borrowed note are listed first.

| Notes | Kind | Proportion |
|---|---|---|
| 4 | harmonic seventh | 4:5:6:7 |
| 4 | subharmonic seventh | 1/4:1/5:1/6:1/7 |
| 3 | major | 4:5:6 |
| 3 | minor | 10:12:15 |
| 4 | major seventh | 8:10:12:15 |
| 4 | 7♯9 | 12:14:15:21 |
| 4 | 7sus2 | 4:6:7:9 |
| 4 | subharmonic 7sus2 | 1/4:1/6:1/7:1/9 |
| 4 | subharmonic 7♯9 | 1/12:1/14:1/15:1/21 |
| 4 | minor seventh | 10:12:15:18 |
| 5 | harmonic ninth | 4:5:6:7:9 |
| 5 | subharmonic ninth | 1/4:1/5:1/6:1/7:1/9 |
| 5 | major ninth | 8:10:12:15:18 |
| 5 | subharmonic major ninth | 1/8:1/10:1/12:1/15:1/18 |
| 5 | 7♯9 with fifth | 12:14:15:18:21 |
| 5 | subharmonic 7♯9 with fifth | 1/12:1/14:1/15:1/18:1/21 |
| 5 | minor ninth | 20:24:30:36:45 |
| 5 | subharmonic minor ninth | 1/20:1/24:1/30:1/36:1/45 |
| 5 | septimal minor ninth | 20:24:30:35:45 |
| 5 | subharmonic septimal minor ninth | 1/20:1/24:1/30:1/35:1/45 |
| 6 | harmonic fifteenth | 8:9:10:12:14:15 |
| 6 | subharmonic fifteenth | 1/8:1/9:1/10:1/12:1/14:1/15 |

The minor seventh is its own mirror. A subharmonic chord of the library is
named after the note it hangs from. A chord read from another of its notes says so:
"F harmonic seventh from C".

Three notes of a chord take the name of their triad where they have one: major and minor,
**narrow major** (6:7:8) and **narrow minor** (21:24:28), which divide a fourth
as major and minor divide a fifth, and the septimal diminished (5:6:7) and
subharmonic diminished (1/5:1/6:1/7) triads.

The 7♯9 of otonal, C D♯ E A♯↑, holds the major third 5/4 against the
"blue" third 7/6, which conventional spelling writes as a sharp ninth, D♯, as this
notation does.

## The Diamond scale

The 13 notes of the Diamond are C E𝄫 D♯ E♭ E F F♯↑ G♭↓ G A♭ A B𝄫 A♯↑:

| Note | C | E𝄫 | D♯ | E♭ | E | F | F♯↑ | G♭↓ | G | A♭ | A | B𝄫 | A♯↑ |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Ratio | 1/1 | 8/7 | 7/6 | 6/5 | 5/4 | 4/3 | 7/5 | 10/7 | 3/2 | 8/5 | 5/3 | 12/7 | 7/4 |

Its chords are built by the same rule from its own 13 notes. It borrows nothing. A tie goes
to the harmonic direction, and only the tonic has a seventh chord in both.

| Anchor | Chord |
|---|---|
| C | harmonic seventh: G E A♯↑; also subharmonic seventh: F A♭ E𝄫 |
| E𝄫 | harmonic seventh: B𝄫 G♭↓ C |
| E | subharmonic seventh: A C G♭↓ |
| F | harmonic seventh: C A D♯ |
| G | subharmonic seventh: C E♭ B𝄫 |
| A♭ | harmonic seventh: E♭ C F♯↑ |
| A♯↑ | subharmonic seventh: D♯ F♯↑ C |

The other six notes have no third to build an Alto from, so they have none. The [library](#the-chord-library) has larger chords
that hold them. Each is a chord *of another note* and extends no Tenor of this one, so no key plays it: it is in the
chord palette, to be chosen there. The first of them:

| Note | Tenor | A chord of another note that holds it |
|---|---|---|
| D♯ | harmonic fifth: A♯↑ | C 7♯9 |
| E♭ | subharmonic fifth: A♭ | A♭ major seventh |
| A | harmonic fifth: E | F major seventh |
| B𝄫 | subharmonic fifth: E𝄫 | C subharmonic 7♯9 |
| F♯↑ | none: the note alone | A♯↑ subharmonic 7♯9 |
| G♭↓ | none: the note alone | E𝄫 7♯9 |

An Alto is thus always built on the Tenor of the same note, in the Diamond as in otonal and utonal, and a note may lack either.

The eight seventh chords of the first table are all those that hold the tonic.

## Tuning

The scales are just, and an equal temperament is only the keyboard they are played on.
A note is stored as a key of the song's tuning and a **tuning correction**,
the cents from the key to the ratio ([user-interface.md](user-interface.md#just-intonation)).
With the correction a note sounds at its ratio to within 1/32 cent, or half a
cent where the correction is stored in whole cents.

| Tuning | Keys of each scale | Keys of the gamut | Farthest ratio of a core | Farthest of the gamut |
|---|---|---|---|---|
| 53-EDO | 17 | 25 | 4.8 cents | 6.2 cents |
| 31-EDO | 17 | 21 | 6.0 cents | 14.5 cents |
| 24-EDO | 15 | 18 | 18.8 cents | 19.4 cents |
| 19-EDO | 17 | 19 | 21.5 cents | 21.5 cents |
| 12-EDO | 12 | 12 | 33.1 cents | 37.0 cents |

In 53, 31 and 19-EDO every note of a scale has a key of its own. In 24 and 12-EDO
some notes of one scale share a key, and the note keyboard then gives each its own ratio.

### Two ratios on a key

Where two ratios of the gamut are nearest to the same key, the key carries both.
In 53-EDO that happens twice, each time with one ratio of each scale, 225/224
(7.7 cents) apart:

| Key | Name | Otonal | Utonal |
|---|---|---|---|
| 5 | D♭↓ | 15/14, 6.2 cents above the key | 16/15, 1.5 cents below |
| 48 | B | 15/8, 1.5 cents above | 28/15, 6.2 cents below |

In 31-EDO there are six such keys: 28/27 and 21/20, 16/15 and 15/14, 10/9 and 9/8,
16/9 and 9/5, 28/15 and 15/8, 40/21 and 27/14. 19-EDO has two more: 8/7 and 7/6, 12/7 and
7/4.

One rule decides which ratio sounds:

- A note played by itself, on the computer keyboard, a pad or a MIDI key, is the ratio of the song's scale.
- A note of a chord is the ratio of the chord. In otonal the key B plays 15/8, but the
  seventh chord on D♯ holds D♯ G♯ [B] F with B at 28/15, a pure 5/4 below D♯.
- The ratio is kept in the note's correction, which stays as it is written through playback, recording, transposing and a change of
  scale or key. *Apply Just Intonation* keeps a note that sounds at a ratio of the gamut.

So 28/15 cannot be chosen as a *root* in an otonal 53-EDO song, nor 16/15, 15/8 in a utonal one or 15/14: their pads
play the song's own ratio. To enter one, choose the other scale, play it and choose the scale back; the notes keep their pitches.

## Background

The arithmetic and harmonic means go back to Archytas; Zarlino (1558) applied them to the
fifth to get the major and minor triads, as Kyle Gann tells in *The Arithmetic of
Listening* (2019). The tonality diamond is Max Meyer's (*The Musician's Arithmetic*, 1929), and Harry
Partch's is its 11-limit form. The words otonality and utonality are Partch's (*Genesis of a Music*, 1949),
who used them for chords, not for scales. The mirror between major and minor is the
harmonic dualism of Hauptmann, von Oettingen and Riemann. The Extended Diamond, the two scales
drawn from it, the rule for their chords and the names of the narrow triads are the author's own.

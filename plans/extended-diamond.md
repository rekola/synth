# Extended Diamond: implementation plan

The 27-ratio Extended Diamond with two reciprocal 17-note scales, chords built from
one rule instead of tables, and borrowing that is always on. The system itself is
described in `docs/extended-diamond.md`; this file has the implementation, the
decisions made on the way and what is left to decide. Delete it when the
open questions are settled.

## Implementation

| Part | Where | State |
|---|---|---|
| Gamut, sides, mirrors, cores | `model/Gamut.h`, `Ratio.h`, `Scale.h` | done |
| Anchored chords, preferred direction, library, completion | `model/Chords.{h,cpp}` | done |
| Always-on borrowing: setting, palette check box, file attribute and `Division.h` removed | `Song`, `SongSchema.h`, `PatternEditor`, `ChordPlayer`, the graph | done |
| Keyboard layouts | `playback/KeyboardNotes.h` | done |
| Launchpad colours, membership, chord entry | `launchpad/LaunchpadLayout.{h,cpp}`, `LaunchpadManager.cpp` | done |
| Exact ratio of a chord note through entry, playback, recording, editing and files | `JustIntonation`, `PatternBlockOps`, `InstrumentTrackState`, `SharedOvertones.h` | done |
| Degree graph (`plans/degree-graph.md`) | `model/DegreeGraph.{h,cpp}`, `ui/DegreeGraphDialog.{h,cpp}` | done |
| Chords of roots of the other scale, on the Launchpad | `chords::scaleOfRoot()` | done |
| Registers: a power chord is a Tenor only | `chords::complete()`, `ChordPalette::tenor` | done |
| Tests, documentation | `tests/`, `docs/`, `CLAUDE.md` files | done |

There is one definition of each thing. The gamut table gives each ratio and the side it is on; the scales are
selections by side; the cores are computed from the means and checked against the table at
compile time; every chord table in the documentation comes from `anchoredChords()`, and the tests hold the expected
otonal table and derive the utonal one from it by mirroring.

## Keyboard assignment

The `q` row has the core and the principal tritone, the number row the rest. Both scales have the same
shape, and the note a key has in one is the nearest in pitch to the one it has in the other.

| Key | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 0 | + |
|---|---|---|---|---|---|---|---|---|---|---|---|
| otonal | C♯↑ | D♭↓ | D | F♭ | – | G♭↓ | G♯ | B♭ | B | B♯↓ | C♯↑′ |
| utonal | C♯ | D♭↓ | D↓ | F♭ | – | F♯↑ | G♯ | B♭↓ | B | B↑ | C♯′ |

| Key | q | w | e | r | t | y | u | i | o | p |
|---|---|---|---|---|---|---|---|---|---|---|
| otonal | C | D♯ | E | F | F♯↑ | G | A | A♯↑ | C′ | D♯′ |
| utonal | C | E𝄫 | E♭ | F | G♭↓ | G | A♭ | B𝄫 | C′ | E𝄫′ |

- `t` is always the principal tritone, so the seventh chords of the core are on one row. The other tritone is on
  `6`, beside it.
- Seventeen notes on 18 keys leave one free. It is `5`, because no note lies between F♭ and the
  tritones, so every other key stays at or beside its place in pitch.
- The two lower rows play the same notes as roots.

## Launchpad

The lattice (5 steps right, 12 steps up, 53-EDO) is unchanged: with the tonic at column 4 of the bottom row in
otonal and column 3 of row 3 in utonal, the four playing rows hold all 17 notes of the scale. The hue of a pad says which
scale has its note, which separates the three cases that matter: a shared pitch (yellow to
orange), a key with a ratio of each scale (the song's own hue) and a root that only the other scale has (the
other scale's hue), which plays the chord it has there.

## Exact ratios

The model keeps a tempered key and a correction. A correction within 1 cent of a gamut ratio on that key names
the ratio, which is unambiguous, since the closest two ratios on one key are 7.7 cents apart. Everything
that used to look up the ratio from the key alone now takes the correction as well.

- Transposing moves the key and leaves the correction as written, so a block moved up and down again is what it was. Where a note
  came from cannot be read off its correction: 28/15 and 7/5 are stored 1/16 cent apart in 53-EDO.
- Changing the scale or the key changes no note.
- *Apply Just Intonation* leaves a note that is already at a ratio of the gamut, and is the only one of these that retunes.

A note moved by steps of the tuning may sound a few cents from the ratio of its new key, and then no longer names a ratio of the gamut. The ratio modulation command takes
such a note at its key's own ratio.

## Decisions within the specification

- **The bass and the chord are independent** in both directions, and no bass stops a chord.
- **The Diamond** follows the same rule on its own 13 notes, with a tie going to the harmonic direction. Its six notes without a third keep the
  Altos they had: the first major seventh or 7♯9 of the library that holds the note, one rule that gives the former table. Such an Alto is not
  built on the note's Tenor.
- **The library is unchanged in its forms** and is generated from them over the gamut. A chord of the library must be named after a native note.
- **`choir1.xml` is not rewritten.** It has notes at 49/40, 49/30 and other ratios that are not in the gamut. Each carries
  its own correction, so the song sounds as it did.

## Open musical questions

1. **The Bass.** What, if anything, it is to decide besides the name.
2. **The Soprano.** Undetermined. The library's larger chords are in the palette. Over a triad the
   first larger chord is often one that is anchored elsewhere (F♯↑ gives a subharmonic minor ninth), which is no
   continuation of the Alto.
3. **Key `5`** is free.
4. **The Diamond's tritones** have an Alto and no Tenor, and its shared Altos are chords of another note. Is that what the Diamond should do?
5. **Two ratios on a pad.** In 53-EDO the pads of steps 5 and 48 play the ratio of the song's scale, so the other one is no root there. A second pad for it, a
   modifier or a palette entry would each do; none is designed.
6. **Notes without a pad.** The 8 by 8 pads of the lattice leave out C♯, D↓, B♭↓ and B↑ in otonal and C♯↑ and B♭ in utonal. No octave shift brings them in; another
   anchor or a sideways shift would.
7. **Modulation between the scales**, and how it meets the degree graph.
8. **The structural model of the degree graph** (`plans/degree-graph.md`).

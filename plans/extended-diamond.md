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
| Always-on borrowing: setting, palette check box, file attribute and `Division.h` removed | `Song`, `SongSchema.h`, `PatternEditor`, `ChordPlayer`, `ChordGraphDialog` | done |
| Keyboard layouts | `playback/KeyboardNotes.h` | done |
| Launchpad colours, membership, chord entry | `launchpad/LaunchpadLayout.{h,cpp}`, `LaunchpadManager.cpp` | done |
| Exact ratio of a chord note through entry, playback, recording, editing and files | `JustIntonation`, `PatternBlockOps`, `InstrumentTrackState`, `SharedOvertones.h` | done |
| Chord graph on the new catalogue | `model/ChordMovement.{h,cpp}` | done |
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
orange), a key with a ratio of each scale (the song's own hue) and a note that chords can only borrow (the
other scale's hue).

## Exact ratios

The model keeps a tempered key and a correction. A correction within 1 cent of a gamut ratio on that key names
the ratio, which is unambiguous, since the closest two ratios on one key are 7.7 cents apart. Everything
that used to look up the ratio from the key alone now takes the correction as well.

- Transposing gives a note tuned to its scale the correction for its new key; a note with another ratio keeps its
  own correction, so a block moved up and down again is what it was.
- *Apply Just Intonation* leaves a note that is already at a ratio of the gamut.
- Changing the scale or the key of the song retunes every tuned note to the new scale. A borrowed 28/15 in otonal
  becomes the 15/8 of its key if the scale is chosen again. That is deliberate: the notes no
  longer say which chord they were part of.

## Decisions within the specification

- **The bass and the chord are independent.** A chord key used to choose its chord by the bass held under it. With one
  preferred chord for each root that is a silent change of direction, so it is gone in both directions.
- **The Diamond follows the same rule** on its own 13 notes, with a tie going to the harmonic direction. D♯, A, E♭ and B𝄫 then end at
  the Tenor and the tritones anchor nothing; before, they gave a chord of the library.
- **The chord graph shows chords of three notes and more.** The six notes whose chord ends at the Tenor have no node; their keys sound.
- **The library is unchanged in its forms** and is generated from them over the gamut. A chord of the library must be named after a native note.
- **`choir1.xml` is not rewritten.** It has notes at 49/40, 49/30 and other ratios that are not in the gamut. Each carries
  its own correction, so the song sounds as it did.

## Open musical questions

1. **The bass condition.** A chord key over a held bass still makes no chord unless the bass and the key's note are at an
   interval of the gamut. It stops 114 of the 289 pairs of a scale. Now that the bass does not choose
   the chord, is the condition wanted?
2. **The Soprano.** Undetermined. The library's larger chords are in the palette. Over a triad the
   first larger chord is often one that is anchored elsewhere (F♯↑ gives a subharmonic minor ninth), which is no
   continuation of the Alto.
3. **Key `5`** is free.
4. **The Diamond's tritones** anchor no chord. Should they?
5. **A borrowed pad on a group** plays its note alone and the status line says why. It could play a library chord that borrows it.
6. **Recording against a scale change.** See Exact ratios: should a scale change keep corrections that name a gamut ratio?

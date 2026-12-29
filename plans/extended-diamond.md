# Extended Diamond: implementation plan

The 147-ratio Extended Diamond, the 55-ratio reference diamond within it, two reciprocal 16-note scales, and chords built from
one rule with notes of one harmonic side. The system itself is
described in `docs/extended-diamond.md`; this file has the implementation, the
decisions made on the way and what is left to decide. Delete it when the
open questions are settled.

## Implementation

| Part | Where | State |
|---|---|---|
| Gamut, sides, mirrors, cores | `model/Gamut.h`, `Ratio.h`, `Scale.h` | done |
| Anchored chords, preferred direction, library, completion | `model/Chords.{h,cpp}` | done |
| Chords of one harmonic side only | `chords::isNative()` in `anchoredChords()` and `buildTable()`, `collectionOf()` for a completion | done |
| Keyboard layouts | `playback/KeyboardNotes.h` | done |
| Launchpad colours, membership, chord entry | `launchpad/LaunchpadLayout.{h,cpp}`, `LaunchpadManager.cpp` | done |
| Exact ratio of a chord note through entry, playback, recording, editing and files | `JustIntonation`, `PatternBlockOps`, `InstrumentTrackState`, `SharedOvertones.h` | done |
| Degree graph (`plans/degree-graph.md`) | `model/DegreeGraph.{h,cpp}`, `ui/DegreeGraphDialog.{h,cpp}` | done |
| Chords of roots of the other scale, on the Launchpad | `chords::scaleOfRoot()` | done |
| Registers: a power chord is a Tenor only | `chords::complete()`, `ChordPalette::tenor` | done |
| Tests, documentation | `tests/`, `docs/`, `CLAUDE.md` files | done |

There is one definition of each thing. The identities are generated from 3, 5 and 7 by order (`gamut::identities<Order>()`), the gamut is every quotient of the twenty of order three, generated at compile time, with the side of each ratio
and whether it is in the reference diamond; the cores are computed from the means, and the degrees are the means of the two cores together that the reference diamond has; every capacity follows from the size of the generated table;
every chord table in the documentation comes from `anchoredChords()`, and the tests hold the expected
otonal table and derive the utonal one from it by mirroring.

## Keyboard assignment

The `q` row has the core and the principal tritone, the number row the rest. Provisional. Both scales have the same
shape, and the number row is in order of pitch.

| Key | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
|---|---|---|---|---|---|---|---|---|
| otonal | D♭↓ | D | D𝄪 | F↓ | F𝄪 | G𝄪 | B♭ | B |
| utonal | D♭↓ | D↓ | F𝄫 | G𝄫 | A𝄫 | A♭↑ | B♭↓ | B |

| Key | q | w | e | r | t | y | u | i | o | p |
|---|---|---|---|---|---|---|---|---|---|---|
| otonal | C | D♯ | E | F | F♯↑ | G | A | A♯↑ | C′ | D♯′ |
| utonal | C | E𝄫 | E♭ | F | G♭↓ | G | A♭ | B𝄫 | C′ | E𝄫′ |

- `t` is always the principal tritone, so the seventh chords of the core are on one row.
- The `q` row goes on into the next octave on `o p`. `9`, `0` and `+` are free.
- The two lower rows play the same notes as roots.

## Launchpad

Provisional. One lattice for both scales: 5 steps right, 9 up, the tonic at column 4 of row 2 (`docs/drums-and-sequencer.md` has the table). What was compared:

| Lattice | Gamut keys (of 53) | Root keys (of 27) | Reach from the tonic, in steps |
|---|---|---|---|
| 4 and 9, tonic at (3, 1), an earlier one | 46 | 25 | −21 to 70 |
| 5 and 9, tonic at (3, 0) | 52 | 27 | −15 to 83 |
| 5 and 9, tonic at (4, 2), chosen | 52 | 27 | −38 to 60 |

The one key the chosen lattice lacks is 11 steps above the tonic, a supporting note's. It is no reason to move the lattice. 21 of the 27 root keys are in the octave above the tonic and six only in the octave below. Three things are kept apart in the code, so that each can change alone: which
pitch a pad has (`kGamutLattice`), which way its chord goes (`scaleOfRoot()` and the preferred direction) and which
register a device plays (`LaunchpadManager::chordRegister()`, the Tenor). A degree without a structure at the register does not change the
register. A MIDI keyboard's chord keys still play the Alto.

The hue of a pad says which side has its note and the saturation what it is: a root of the song's scale, a root that only the other scale has (paler), which plays the chord it has
there, or a supporting note (palest), which plays alone. A key with several ratios takes a root first, the song's before the other scale's.

## Exact ratios

The model keeps a tempered key and a correction. A correction within 1 cent of a gamut ratio on that key names
the ratio, the nearest one (`CorrectedNote`). 34 pairs are 2401/2400 (0.72 cents) apart. In 53, 31 and 24-EDO every ratio is written differently from the others on its key. A correction above 15.9 cents is in whole cents, and there
eight pairs in 19-EDO and four in 12-EDO are written alike: then the one the key has by itself is read (`docs/extended-diamond.md` lists them). To tell them apart a stored note would need finer large corrections or its ratio. Everything
that used to look up the ratio from the key alone now takes the correction as well.

- Transposing moves the key and leaves the correction as written, so a block moved up and down again is what it was. Where a note
  came from cannot be read off its correction: 28/15 and 7/5 are stored 1/16 cent apart in 53-EDO.
- Changing the scale or the key changes no note.
- *Apply Just Intonation* leaves a note that is already at a ratio of the gamut, and is the only one of these that retunes.

### Telling 2401/2400 apart in 19-EDO

Undecided. What is lost now is in `docs/extended-diamond.md` ("What a correction can tell apart"): the other scale's chords in 19-EDO, and some of the song's own after a conversion from it. A coarse unit of half a cent or
less writes all 147 ratios differently in every tuning, and with a quarter of a cent every chord also survives a conversion between any two. The ways to get there:

1. **A third range of correction**, a sign of its own with two digits of a quarter cent (up to 63 3/4 cents, where no tuning needs more than 50). Old files read as they did; a file with the new sign loses that correction in an older
   version. The change is in `Note`'s reading and writing of the fx, the typing of the cell and the documentation. The whole-cent form stays for what is typed by hand. Notes already written in whole cents stay ambiguous.
2. **A quarter cent for the coarse form itself.** No new sign, but `>15` in an old file means another pitch, so the file needs a version and a conversion, and corrections above 63 3/4 cents have no form.
3. **The ratio stored with the note.** Exact in any tuning. Every edit that changes a pitch or a correction has to keep it right or drop it (typing in the cell, transposing, converting, retuning, copying between songs), the note grows, the file gets an attribute,
   and it has to say what a ratio means after the key or the scale changes.
4. **Reading the ratio from the notes around it.** No change of the format, and a guess: the same notes would be read differently in different company, where a note is now read alike everywhere.

The first is the smallest that mends both. It moves a new correction in 19-EDO by up to half a cent, so golden renders in that tuning change.

A note moved by steps of the tuning may sound a few cents from the ratio of its new key, and then no longer names a ratio of the gamut. The ratio modulation command takes
such a note at its key's own ratio.

## Decisions within the specification

- **The bass and the chord are independent** in both directions, and no bass stops a chord.
- **The Diamond** follows the same rule on its own 13 notes, with a tie going to the harmonic direction. Its six notes without a third have
  no Alto. The major sevenths and 7♯9s that hold them are chords of another note, extend no Tenor of theirs and are the palette's.
- **The library is unchanged in its forms** and is generated from them over the gamut. A chord of the library must be named after a native note.
- **`choir1.xml` is not rewritten.** It has notes at ratios that were not in the gamut when it was written. Each carries
  its own correction, so the song sounds as it did.

## Open musical questions

1. **The Bass.** What, if anything, it is to decide besides the name.
2. **The Soprano.** Undetermined. The library's larger chords are in the palette. Over a triad the
   first larger chord is often one that is anchored elsewhere (F♯↑ gives a subharmonic minor ninth), which is no
   continuation of the Alto.
3. **The Diamond** has notes without an Alto and two without a Tenor. Nothing is invented for them; whether its key layout should show it is open.
4. **Several ratios on a pad.** In 53-EDO the pads of steps 5 and 48 play the ratio of the song's scale, so the other one is no root there. Accepted for now: a chord that
   holds the other ratio has it exactly.
5. **The Launchpad.** Whether the lattice suits the hands, and which registers a Launchpad plays: one device to a register, a grid split between
   registers, a register selector, or something else. A pad always plays the Tenor's closing note, which is the Alto's anchor, a boundary the two
   registers share; it sounds on the Alto's track. Which instrument a shared note should finally have is open.
   Who owns it is open too. An Alto held under a bass key's Tenor supplies the Tenor's closing note where its anchor is that very note, and the
   note stays the Alto's: let go of the Alto first and the held Tenor goes on without its closing note. No shared ownership is built for this;
   the exception for a matching Alto may instead be removed after musical testing, so that every Tenor replaces every Alto.
6. **Modulation between the scales**, and how it meets the degree graph.
7. **The structural model of the degree graph** (`plans/degree-graph.md`).
8. **Generating the degrees octave-invariantly**, with the means of intervals that cross the octave as well. Not implemented.
9. **More identities** of the fourth order (81 and on) and other primes. Not implemented.
10. **The supporting notes** on the keyboard, which has no keys for them, and as roots, which they are not.

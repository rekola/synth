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

Provisional. One lattice for both scales: 4 steps right, 9 up, the tonic at column 3 of row 1 (`docs/drums-and-sequencer.md` has the table). All 25 keys
of the gamut are within the octave above the tonic. Three things are kept apart in the code, so that each can change alone: which
pitch a pad has (`kGamutLattice`), which way its chord goes (`scaleOfRoot()` and the preferred direction) and which
register a device plays (`LaunchpadManager::chordRegister()`, the Tenor). A degree without a structure at the register does not change the
register. A MIDI keyboard's chord keys still play the Alto.

The hue of a pad says which scale has its note, which separates the three cases that matter: a shared pitch (yellow to
orange), a key with a ratio of each scale (the song's own hue) and a root that only the other scale has (the
other scale's hue, pale), which plays the chord it has there.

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
- **The Diamond** follows the same rule on its own 13 notes, with a tie going to the harmonic direction. Its six notes without a third have
  no Alto. The major sevenths and 7♯9s that hold them are chords of another note, extend no Tenor of theirs and are the palette's.
- **The library is unchanged in its forms** and is generated from them over the gamut. A chord of the library must be named after a native note.
- **`choir1.xml` is not rewritten.** It has notes at 49/40, 49/30 and other ratios that are not in the gamut. Each carries
  its own correction, so the song sounds as it did.

## Open musical questions

1. **The Bass.** What, if anything, it is to decide besides the name.
2. **The Soprano.** Undetermined. The library's larger chords are in the palette. Over a triad the
   first larger chord is often one that is anchored elsewhere (F♯↑ gives a subharmonic minor ninth), which is no
   continuation of the Alto.
3. **Key `5`** is free.
4. **The Diamond** has notes without an Alto and two without a Tenor. Nothing is invented for them; whether its key layout should show it is open.
5. **Two ratios on a pad.** In 53-EDO the pads of steps 5 and 48 play the ratio of the song's scale, so the other one is no root there. Accepted for now: a chord that
   holds the other ratio has it exactly.
6. **The Launchpad.** Whether the lattice suits the hands, and which registers a Launchpad plays: one device to a register, a grid split between
   registers, a register selector, or something else. A pad always plays the Tenor's closing note, which is the Alto's anchor, a boundary the two
   registers share; it sounds on the Alto's track. Which instrument a shared note should finally have is open.
   Who owns it is open too. An Alto held under a bass key's Tenor supplies the Tenor's closing note where its anchor is that very note, and the
   note stays the Alto's: let go of the Alto first and the held Tenor goes on without its closing note. No shared ownership is built for this;
   the exception for a matching Alto may instead be removed after musical testing, so that every Tenor replaces every Alto.
7. **Modulation between the scales**, and how it meets the degree graph.
8. **The structural model of the degree graph** (`plans/degree-graph.md`).

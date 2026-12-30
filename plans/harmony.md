# Harmony and Launchpad decisions

See [Extended Diamond](../docs/extended-diamond.md) for the current system.

## Registers and keyboard

- **The Bass.** What, if anything, it is to decide besides the name.
- **The Soprano.** Undetermined. The library's larger chords are in the palette. Over a triad the
   first larger chord is often one that is anchored elsewhere (F♯↑ gives a subharmonic minor ninth), which is no
   continuation of the Alto.
- **The Diamond** has notes without an Alto and two without a Tenor. Nothing is invented for them; whether its key layout should show it is open.
- **The Launchpad.** Whether the lattice suits the hands, and which registers a Launchpad plays: one device to a register, a grid split between
   registers, a register selector, or something else. A pad always plays the Tenor's closing note, which is the Alto's anchor, a boundary the two
   registers share; it sounds on the Alto's track. Which instrument a shared note should finally have is open.
   Who owns it is open too. An Alto held under a bass key's Tenor supplies the Tenor's closing note where its anchor is that very note, and the
   note stays the Alto's: let go of the Alto first and the held Tenor goes on without its closing note. No shared ownership is built for this;
   the exception for a matching Alto may instead be removed after musical testing, so that every Tenor replaces every Alto.
- **Modulation between the scales**, and how it meets the degree graph.
- **Generating the degrees octave-invariantly**, with the means of intervals that cross the octave as well. Not implemented.
- **More identities** of the fourth order (81 and on) and other primes. Not implemented.
- **The supporting notes** on the keyboard, which has no keys for them, and as roots, which they are not.

## Degree graph

- **The ideal structural model.** Whether the means or the identities should show in the graph as something else than a score: as kinds of edges, say, or as places.
- **Direction.** Which degree wants to go to which would need evidence that geometry does not give.
- Whether the comparison of the chords is worth showing.

## In-key layout

Decide whether repeated Note (CC96) toggles a per-device in-key layout, including for the two Diamond scales. Compare reach and chord shapes against the lattice. Preserve Shift+Note for clips.

- For Scale::NONE, decide between a major layout and disabling the toggle with a status message.
- Whether the toggle also applies in the step view's bottom rows.
- The in-key LED colour for CC96.

# UI follow-ups

## Commands that still need a screen

The dumb and line prompts run every command `M-x` lists. These do not yet have
a meaningful textual form:

- `set-tempo-change`, `set-signature-change`, `clear-arrangement-changes`: act at the
  arrangement grid's cursor bar. Needs an explicit bar argument
  (`set-tempo-change BAR BPM`), then they can be defined in `UI::initializeCommands()`.
- `set-quality`, `set-cadence-divisor`: properties of the display; there is none without a display.
- `song-settings`: a form. Each field has its own command (`set-song-key`,
  `set-song-scale`, `set-song-tuning`, `set-time-signature`,
  `set-launch-quantization`); the prompt says so.
- `rename`, `rename-track`, `rename-clip`: edit in place at the cursor. They answer `ok`
  without renaming. They should take the new name as an argument and name the current
  track or clip.
- Pattern editing (notes, selection, regions, chords) and the clip and arrangement
  grids' cursor movement are presentation-bound.
- `about` and the outline's details put their text on the status line only.

## Other UI follow-ups

- Explore editing an instrument inside its rack unit.
- Review tracker separators and icons, high-contrast theme support and reduced-motion behavior for flag, panel and undo transitions.
- Check modifier reporting across focus and modal changes, especially with both Shift keys held. Decide whether cellui needs to advertise standalone modifier support for the degree graph hint.

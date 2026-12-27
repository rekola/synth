# Plan: the effects rack as the processing tree

Status: a proposal, nothing is built. It replaces the rack's flat columns, one for each track. The panels, their sizes
(rack units, 109 columns) and the edits behind them stay.

## 1. What the tree is

The nodes are the song's own: `Track::getChildren()` from the master down. A leaf (instrument, percussion, sample track)
makes sound. An effect processes the sum of its children. A group only sums them. The master is the root.

The rack draws this tree with its root at the bottom: a node stands under what it processes.

What is not in the tree:

- **The send bus.** Its returns are added to the mix after the tree, so an effect around everything does not process
  them. The master's row says so: "+ returns of A Reverb, B Delay".
- **Sources (LFOs).** They reach a parameter, not the audio.
- **Pool instruments.** Two tracks may play one definition, each with voices of its own.

## 2. Layout

Each node becomes a block. A block has a size and one output, at its left edge.

    block(node):
      upstream = nothing                          for a leaf
               = block(child)                     for one child
               = blocks of the children in a row  for several, in the song's order,
                 one column apart, their tops level, with a join bar under them
      own      = the node's unit: a panel, or one row for a group and the master
      width    = max(width(upstream), width(own))
      height   = height(upstream) + height(own)

1. A unit is as wide and high as its panel says, never stretched to its subtree.
2. One child: the units stand directly on each other. This is today's column.
3. Several children: the tops are level, so every track begins on one row. From the end of a shorter branch a wire
   runs down to the join bar.
4. The **join bar** is one row, as wide as the subtree. It shows where the signals meet, and its extent is the containment
   boundary: what is above it, between its ends, goes into the unit below. It has the name of the node and its number of
   tracks.
5. A shared unit rests at the left edge of its join bar. When that edge is scrolled out of view the unit slides along
   the bar, just as far as needed to stay in view, never past the bar's end. So it is one device, drawn once, and is
   under whichever of its branches is looked at. It does not move while one of its controls is dragged.
6. The whole tree scrolls both ways as one surface. Scrolling each column up and down by itself, as now, would tear the
   wires.
7. The send bus and the sources stand to the right of the tree, behind a rule, with no wires. Routings stay listed in
   the unit they reach.

An effect that is off keeps its place. The wires of a muted track are dim.

## 3. Folding

Two states, independent of each other, kept for the view and not in the song.

**Controls of a device.** Folded, a unit is its title row: power, name, preset. It needs 22 columns. A chain is as wide as
its widest open unit, so a branch with all its devices folded is a column of titles 22 wide. "Fold the branch" is thus a
command that folds every device in it, not a third state.

**Upstream of a node.** Collapsed, the branches above it are not drawn, and its join bar lists them instead. Its own
device stays, with working controls.

**The current path** is the selected track and everything downstream of it to the master.

- A collapsed join that the path goes through draws the one branch on the path; the bar lists the others. When
  another track is selected it is collapsed again. Selecting never changes what the person collapsed.
- A device that was never folded or opened by hand is open on the current path and folded elsewhere. One that was, stays
  as it was put. So a song of thirty tracks opens as one readable path among narrow branches.
- When the layout changes around the focused title, that title keeps its place on the screen.

## 4. Navigation

| Move | Does |
| --- | --- |
| Up, Down | the previous or next unit along the signal. Down from the end of a branch is the shared device; Up from a shared device goes back into the branch of the current track |
| Left, Right | between the controls of a panel, as now |
| Ctrl+Left, Ctrl+Right | the neighbouring branch of the nearest join; past the last one, that of the next join downstream; after the tree, the send bus and the sources |
| fold the device, fold the branch, collapse upstream | commands on the unit with the focus, also on its title and its menu |

- Entering a branch selects its track. Focus on a shared device keeps the current track where the device processes it,
  else takes the first track it processes.
- Selecting a track in another view reveals its path here and puts the focus on its instrument.
- A click on a name in a join bar opens that branch.
- Add Effect puts the new one directly downstream of the focused unit. On a branch that is the branch alone; on a shared
  device it is all that the device processes.
- A device moves only between two joins, as `effectedit::canMove()` already has it. Across a join it would process
  other tracks, which is another edit and not a change of order.
- For assistive tools a unit says where it is: "Compressor, processes Bass and Piano, goes to Master".

## 5. Narrow terminals

There is no second layout. Under 132 columns (a panel, a gap and a folded branch) every join is treated as collapsed.
What is left is one vertical chain, the current path, and each join bar names the branches beside it. Ctrl+Left and
Ctrl+Right change the branch in place.

Under 109 columns a panel is not made smaller. It scrolls sideways to the focused control, and titles and join bars stay
in view.

## 6. Shared definitions and shared processing

| | Shared effect | Shared instrument |
| --- | --- | --- |
| In the song | one node with several children | one definition, several tracks refer to it |
| Sounds | once, on the sum | separately on each track |
| In the rack | one unit under a join bar | a unit at the top of each track |
| Mark | wires and the bar | "definition shared with T1, T4" in the title, no wire |
| An edit changes | the processing of the sum | every track that plays it |

## 7. Examples

Not to scale. A box is a unit, `┴` a join.

### A chain

    T3 Bass
    ┌─────────────────────┐
    │ FM Bass             │  sound source
    ├─────────────────────┤
    │ Low-pass filter     │
    ├─────────────────────┤
    │ Compressor          │
    └┬────────────────────┘
     └ Master   + returns of A Reverb, B Delay

### One compressor around two tracks

    T1 Drums                T2 Bass
    ┌─────────────────────┐ ┌─────────────────────┐
    │ Drum kit            │ │ FM Bass             │
    └┬────────────────────┘ ├─────────────────────┤
     │                      │ Low-pass filter     │
     │                      └┬────────────────────┘
     └───────────┬───────────┘  2 tracks
    ┌────────────┴────────┐
    │ Compressor          │
    └┬────────────────────┘
     └ Master

### Nested

The equalizer is around the group Strings, the compressor around the group and the piano, the tape around everything.

    T1 Violin       T2 Cello        T3 Piano        T4 Drums
    ┌─────────────┐ ┌─────────────┐ ┌─────────────┐ ┌─────────────┐
    │ Strings   ◇ │ │ Strings   ◇ │ │ Piano       │ │ Drum kit    │
    ├─────────────┤ └┬────────────┘ └┬────────────┘ └┬────────────┘
    │ Chorus      │  │               │               │
    └┬────────────┘  │               │               │
     └──────┬────────┘  Strings      │               │
    ┌───────┴─────┐                  │               │
    │ Equalizer   │                  │               │
    └┬────────────┘                  │               │
     └──────┬────────────────────────┘  3 tracks     │
    ┌───────┴─────┐                                  │
    │ Compressor  │                                  │
    └┬────────────┘                                  │
     └──────┬────────────────────────────────────────┘  4 tracks
    ┌───────┴─────┐
    │ Tape        │
    └┬────────────┘
     └ Master

`◇`: the violin and the cello play one definition. It is in both, since each makes sound of its own.

The same song on 80 columns with the cello selected:

    T2 Cello
    ┌──────────────────────────────┐
    │ Strings  ◇ shared with T1    │
    └┬─────────────────────────────┘
     ┴ Strings:  Violin  [Cello]
    ┌──────────────────────────────┐
    │ Equalizer                    │
    └┬─────────────────────────────┘
     ┴ 3 tracks:  [Strings]  Piano
    ┌──────────────────────────────┐
    │ Compressor                   │
    └┬─────────────────────────────┘
     ┴ 4 tracks:  [Compressor]  Drums
    ┌──────────────────────────────┐
    │ Tape                         │
    └┬─────────────────────────────┘
     └ Master

## 8. Steps

1. The block layout as a pure function of the tree, the folds and the width of the view, tested without a screen.
2. The rack on it: one scrolled surface, wires and join bars, shared units that slide.
3. Folding, the current path and navigation.
4. The narrow form, accessibility and the documentation.

## 9. To decide

1. Shared units slide along their bar (section 2, rule 5). The other choice is a fixed place, which is simpler but takes
   the device out of view whenever another branch is looked at.
2. The tree scrolls as one surface (rule 6), so branches no longer scroll up and down by themselves.
3. Devices off the current path are folded until opened by hand (section 3). The other choice is all open, which for
   thirty tracks is about 3300 columns.

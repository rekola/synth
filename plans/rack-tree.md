# Plan: the effects rack as the processing tree

Status: approved; built in the steps of section 8. It replaces the rack's flat columns, one for each track. The panels
and the edits behind them stay. Rack units are no longer a goal of the panels' proportions, but no panel changes here.

## 1. What the tree is

The nodes are the song's own: `Track::getChildren()` from the master down. A leaf (instrument, percussion, sample track)
makes sound. An effect processes the sum of its children. A group only sums them. The master is the root, drawn at the
bottom: a node stands under what it processes.

Not in the tree, and drawn apart from it with no wires across:

- **The send bus.** Checked in `SongState::render()`: the tree is rendered first, effects around everything included, and
  the returns are added to its output. So no effect in the tree processes them; a performance effect held on the master
  processes both. The master's row says "+ returns of A Reverb, B Delay", under every effect. The audio is not changed.
- **Sources (LFOs).** They reach a parameter, not the audio. Routings are listed in the unit they reach.
- **Pool instruments.** Two tracks may play one definition, each with voices of its own.

## 2. Layout

`RackLayout` (no widgets, no song) places a tree of sizes, in cells of the content:

    block(node):
      upstream = the blocks of the children in a row, tops level, in the song's order
      own      = the node's units, one below another
      width    = max(width(upstream), width(own)), height = the sum

- **Unit**: a title, or a title and a panel. It has the size it asks for, whatever its subtree or the view is.
- **Segment**: a run of units with one input, from a leaf or a join down to the next join. One child: the units go on in
  the segment of the child.
- **Join**: where a node has several children, or is a group. Its bar is the first unit of a new segment, and a line on
  its row reaches the wire of every branch.
- The bus and the sources are roots of their own to the right, behind a rule, laid out by the same function.

There is one layout. Its input is the tree, what is folded and the sizes of the units; never the size of the view.

### Logical and displayed places

A segment has a logical place and the extent of its subtree. Where it is displayed is a function of that and the
view: `stand()`. In a view it fits, it stays at the view's left edge as long as its subtree reaches. One wider than the
view keeps its place until the view would leave it, so all of it can be scrolled to. Scrolling only runs `stand()` and moves
planes: nothing is laid out. The wires follow the displayed places. While a control is dragged neither the view nor any
segment moves, and a press never scrolls what is pressed.

### One surface

A `cellui::Viewport` scrolls the tree both ways, by whole cells: the toolkit's parts of a cell shift the cells of one
plane, not the planes in it. The compositor skips planes out of view; the rack also leaves devices out of view behind
the song, and brings each up when it comes into view. They keep their widgets, and so their state.

## 3. Folding

Kept in the rack, not in the song, by the identity of the device or the branch; so undo, resizing and scrolling leave it.

- **A device** is open, or its title row alone. Its controls have one arrangement.
- **A branch** of a join is shown or hidden. Collapsing the upstream of a join hides all its branches; the bar names the
  hidden ones.

| Event | Folding |
| --- | --- |
| The song is first shown | the devices on the current path are open, those on others folded |
| A device is added | open |
| The focus moves in the rack | nothing |
| A track is selected elsewhere | its path is revealed: hidden branches on it are shown, and devices open that were folded only by the first rule. Nothing is folded, and what was folded by hand stays folded |
| Focus the path (command) | the other branches of its joins are hidden, its devices opened |
| Expand all, collapse all (commands) | every branch shown and device open; every device folded |

**Follow mode**, off by default: only the current track's path is shown and it changes with the selection. It is a filter
over the folding, which is there again when the mode is turned off.

When the layout changes, the unit with the focus keeps its place on the screen.

## 4. Navigation

| Move | Does |
| --- | --- |
| Up, Down | on a title: the unit before or after along the signal. Down from a branch is the join, Up from a join the branch of the current track |
| Left, Right | the controls of a unit, then those of the next unit |
| Ctrl+Left, Ctrl+Right | the neighbouring branch of the nearest join that has one; after the tree the bus and the sources |
| Alt+Up, Alt+Down | fold, open: a device, all devices of a branch (on the track), the upstream (on a join) |
| Shift+F10 | the menu of the unit |

- The focus in a branch makes its track the current one. On a unit of several tracks the current track stays if it is one
  of them.
- Add Effect puts the new one directly downstream of the unit with the focus. On the bar of an effect, between
  the join and the effect. Each branch also ends in a row that adds there.
- A device moves only within its segment: across a join it would process other tracks.

A join bar is a unit like any other: it has the focus, a name, its state and Expand and Collapse for assistive tools, and
a menu: its branches to go to, folding, adding an effect.

## 5. Narrow terminals

Nothing depends on a width in columns. Whether a segment fits is its own size against the view. "Focus the path" and the
follow mode leave one vertical chain, which is what fits best; the rest is scrolled to.

## 6. Shared definitions and shared processing

| | Shared effect | Shared instrument |
| --- | --- | --- |
| In the song | one node with several children | one definition, several tracks refer to it |
| Sounds | once, on the sum | separately on each track |
| In the rack | one unit under a join | a unit at the top of each track, "shared with ..." |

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

`◇` stands for "shared with": the violin and the cello play one definition. It is in both, since each makes sound of
its own.

The same song with the cello's path focused:

    T2 Cello
    ┌──────────────────────────────┐
    │ Strings     shared with T1   │
    └┬─────────────────────────────┘
     ┴ ▸ Strings              + T1 Violin
    ┌──────────────────────────────┐
    │ Equalizer                    │
    └┬─────────────────────────────┘
     ┴ ▸ Compressor input     + T3 Piano
    ┌──────────────────────────────┐
    │ Compressor                   │
    └┬─────────────────────────────┘
     ┴ ▸ Tape input           + T4 Drums
    ┌──────────────────────────────┐
    │ Tape                         │
    └┬─────────────────────────────┘
     └ Master

## 8. Steps

1. `RackLayout` and its tests: no display, no song.
2. The rack on it: units, wires, the view, joins.
3. Folding, revealing, follow mode, navigation, menus, commands.
4. Tests on the driver, documentation.

Later: the editor of an instrument in its unit.

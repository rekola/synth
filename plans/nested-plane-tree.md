# Nested plane tree

Spans cellui (the tree, `Application`, its widgets) and synth (the editors).
Replaces the flat plane tree `Application` builds today with a nested one, and
makes a plane's place its own: relative to its parent, one value.

## Why

- A flat tree makes every plane a child of the root, so "child" means "made
  from": a plane's position is in screen cells, a container that moves has to
  move each plane made from it, and two planes made from one widget cannot
  be moved together. A nested tree moves a container with one store.
- Concurrent plane writes (a meter or waveform drawn from the audio side,
  never from the UI thread) are the real goal, and are not part of this plan.
  They need a plane that can be moved, by one thread, without the writer
  knowing where it is: the writer's coordinates are the plane's own and its
  position is one value relative to its parent. That is this plan; see
  "What it leaves for concurrent writes".
- The flat model's costs already show: a plane made from a raised plane could
  sit lower than it (fixed by adding heights along the made-from link, which
  this plan makes unnecessary), and four widgets carry `childOrigin()`
  arithmetic to be right in both models.

## Where things stand

- `Application` is the only place that turns flat on
  (`root_plane_.setFlatChildren(true)`); synth and stocks both run through it.
  cellui's tests turn it on on their own roots in five places.
- `BufferPlane::createChild()` in a flat tree makes the plane under the root;
  `flat_parent_` remembers what it was made from (for height only).
  `collect()` already composes a nested tree correctly (positions accumulate,
  children clip to their parent, hit areas come out in screen cells), and
  `BufferPlane::screenPosition()` already sums the chain, right in both models.
  `Plane` itself has no `screenPosition()`, so a widget cannot ask for it.
- Pointer events carry screen cells (`MouseDown::row/col`, `x/y`). Every
  widget that maps one to its own cells subtracts `getPosition()`, which is
  its screen position only because the tree is flat.
- Four cellui widgets already write the two-model arithmetic with
  `childOrigin()`: `Table`, `TagBar`, `PopupMenu`, `Tooltip` (and synth's
  chord palette check box, `PatternEditor`).
- Reader planes (`showReader()`) place themselves in both models
  (`readerIsFlat()`, `readerOrigin()`).

## Measured: what reads or writes a screen position

Counts are grep hits on `getPosition()`, `childOrigin()`, `createChild()` and
event rows/columns, so a lower bound.

cellui, screen to local (a mouse position turned into the widget's cells):
`Table` (6 in the mouse and thumb paths, 3 more placing its rows and heading),
`TagBar` (1), `Button` (1), `Dial::contains()` and its fractional `y` (2),
`MenuBar` (2), `SpinBox` (2), `TreeView::rowAt()` and `CardView::cardAt()`,
`onBar()`, `press/drag/release()`, which keep a screen `area_y_/area_x_` given by
the caller through `setArea()`.

cellui, placing a child plane: `Table` body, `TagBar` chips (both use
`childOrigin()`), `PopupMenu`, `Tooltip` (also `childOrigin()`), `TreeView` and
`CardView` (`plane_->move(area_y_, area_x_)`, screen).

synth, screen to local (all in a few helpers, not in the ~35 mouse and wheel
handlers; those pass `e.row, e.col` on):

| Widget | Helpers that subtract the position |
|---|---|
| `PatternEditor` | `handleMouse()`, `mouseDown()` (context menu) |
| `ArrangementGrid` | `pick()`, `cellAt()`, `trackRowAt()`, the name-column test in the press handler |
| `ClipGrid` | `hitTest()` (and `clipSlotAt()` through it), the `contentCell()` callers in the two drag starts, the pressed-target test in `handleMouse()` |
| `OutlineView` | `hitTest()`, `tree_.rowAt()`, via `handleClick()` |

The fractional grab offsets (`e.y - e.row`) are a difference of two screen
values and need nothing.

synth, placing a child plane: `PatternEditor` 7 `move()` calls (rows plane, the
column planes, the cursor planes, palette plane, palette list plane, palette
check box), `ArrangementGrid` bars plane (1), `ClipGrid` body and header planes
(2, from `getPosition()` plus 1), `OutlineView` (`tree_.setArea(pos_y + ...)`).
`InteractiveUI` lays its widgets out on its own screen-sized plane at the
origin, so a widget's position there is the same in both models.

Planes that must stay clear of their parent's rectangle once nested, so
need the root as their parent rather than the widget's plane: the four
`DragGhost`s (`ArrangementGrid` 2, `ClipGrid` 2) and `OutlineView`'s
info popup. The modals and the popup menu are made from `InteractiveUI`'s
own plane, which is screen-sized, so they do not clip.

stocks: no plane code of its own (`Table`, `TagBar`, `StatusLine`, `Label`, `Layout`
on `app.root()`), so it changes only through cellui.

## The plan

Each step leaves every test green in the current (flat) model.

1. **cellui: one API that means the same in both models.** Done (rekola/cellui
   branch `claude/plane-screen-position`, with stocks' follow-up on the same
   branch name).
   - `Plane::screenPosition()`, `Widget::screenPosition()`: a pointer position
     becomes a widget's own cells with it, never with `getPosition()`.
   - `Plane::placeChild(child, row, col)` (what `childOrigin()` + `move()` was),
     `Widget::placeChild()` for a plane made from the widget's, and
     `Widget::placeIn(parent, row, col)` for the widget itself: `move()` is
     only the same where the parent is the screen's size at the origin.
     `childOrigin()` stays until synth stops using it (step 4).
   - Converted: `Table`, `TagBar`, `Button`, `Dial`, `MenuBar`, `SpinBox`,
     `PopupMenu`, `Tooltip`, `TreeView`, `CardView`. `TreeView` and `CardView`
     keep the plane they were made on and take `setArea()` in its cells, so
     stocks' `TopPage` and `Browser` changed with it (merge cellui, then
     stocks at once: stocks follows cellui's main).
2. **cellui: both models under test.** Most widget tests already build a nested
   root (the default); only the five that set `setFlatChildren(true)` and the
   `Application` tests are flat. `PlanePositionTests.cpp` runs the converted
   widgets in a container that is off the origin on both. What is left of this
   step: the `Application` tests, which cannot choose a model until step 4
   removes the flat one.
3. **synth: the same conversion.** The helpers in the table use
   `screenPosition()`, the child-plane `move()` calls use `placeChild()`, the
   four `DragGhost`s and the outline popup are made from `Application::root()`.
   The chord palette check box goes back to a plain child of the palette.
4. **Flip.** `Application` stops calling `setFlatChildren(true)`; then remove
   `flat_`, `flat_parent_`, `flatLift()`, `childOrigin()`, `readerIsFlat()`,
   `readerOrigin()`, `makeReaderChild()` and the flat tests.
5. **Update the docs that describe the model**: cellui's `CLAUDE.md` (Planes,
   `childOrigin()`, `Application`), synth's `src/ui/CLAUDE.md`.

Steps 1 and 2 are one cellui PR, 3 one synth PR (after cellui is pinned),
4 and 5 a last cellui PR plus a synth bump.

## Risks and how they show

- A child that draws outside its parent's rectangle is clipped once nested.
  The planes in synth and cellui are sized to their widget, but the ones that
  shift by a fraction of a cell (smooth scroll: a plane draws one row more and
  is shifted) and the drag ghost's one-cell margin are the ones to look at in
  the window, not only in tests.
- `moveToTop()` raises among siblings, which are now a widget's own planes
  and not every plane on the screen; heights still sort across the whole tree,
  so only planes of equal height can change order.
- Pop-ups from a widget need a parent that does not clip them. A new caller
  that passes its own plane gets a clipped dialog and nothing says so:
  `ModalDialog`/`DragGhost` should take the root plane (or say in their doc
  comment that the parent is the clip).
- Win32 is compiled in CI and never run; the nested compose path is the one
  `collect()` has always had, but nothing proves the window's shadow and scroll
  layers on it.
- Click tests are the safety net for the synth conversion (`InteractiveUITests`,
  `InteractiveUIViewTests`, `ChordEntryTests`); run those in both models in
  step 3 before flipping. The pty e2e scripts (`tools/e2e/`) click too.

## What it leaves for concurrent writes

Not done here, written down so this plan does not rule it out.

- Relative coordinates are necessary and not enough. They make a move one
  value (pack the pair into one atomic word, read by `refresh()`), so a thread
  that moves a meter needs no ancestor's position and a container's move cannot
  tear its children. A writer's coordinates are the plane's own already.
- Writing cells from another thread needs the cell storage to be safe to
  write while `refresh()` composes it, and size and erase changes to be
  published, not applied in place. `putstr()` and the chart painters allocate
  (strings, text runs, canvas), so none of them can run on the audio thread
  as they are; what an audio thread can do is publish values to the plane's
  owner (`RealtimeRing`, `ThreadInbox` already exist) and a non-realtime thread
  draws.
- Plane-tree changes (`createChild`, destroy, `attach`) stay on the UI thread.

## Open questions

- Should `DragGhost` and the modals take `Application::root()` in their
  signature (so a caller cannot pass a clipping plane), or keep a parent
  argument and document it?
- Is a one-model-at-a-time switch in `TestBackend`'s root enough for step 2, or
  does the gallery's golden file need a nested copy to compare?

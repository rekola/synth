# Concurrent plane writes: notes toward a plan

Notes, not the plan: they record how cellui is built today, the direction the
author wants, and where it meets the code, so whoever writes the plan starts
from the facts. Spans cellui, `rekola/canvas` and synth.

## Goal

A thread other than the UI thread draws into something that is on screen,
without a hop through the UI thread: the visualization thread, with the FFT
result in hand, draws the spectrum or a level meter itself; another thread may
move that plane meanwhile. Not the audio thread: nothing here allocates or
blocks, so the audio side keeps handing numbers over with the rings it has.

The author's picture of the end state:

- a **thread-safe concrete representation of the screen and its layers**
  (what gets composed and shown), and
- above it a **document model** (widgets, focus, layout, commands) that is
  *not* thread-safe and is only ever touched by the UI thread;
- a layer whose content is a **pixel buffer** can be drawn into from any one
  writer thread (polygons, lines, text through canvas) and published; the
  canvases get thread-safe pixel buffers for that.

The nested tree (done) was the precondition: a plane's place is one value
relative to its parent, so a thread can move a plane without knowing where
its parent is.

## How it is built today

### The planes

`BufferPlane` (cellui `BufferPlane.h`, one class, ~330 lines of header) is at
once:

- **document-ish state**: parent and children, name, visible, elevation, mouse
  cursor, owner widget (`Plane::owner()`, which hit areas come from), the
  reader (a text field), corner radius, border, scrim, band, blend;
- **drawing state**: the pen (`style_`: fg, bg, weight, lift, zoom, ...), the
  `putstr()`/`putText()`/`fill()` API that writes through it;
- **content**: `CellBuffer local_` (a grid of `Cell`), `images_` (pictures
  placed over cells), `texts_` (proportional text runs);
- **compositor state, on the root**: `layers_`, `elevations_`, `placements_`,
  `text_runs_`, `hit_areas_`, `mouse_cursors_`, `borders_` — `mutable`,
  rebuilt by every `refresh()`.

`Plane` is the abstract face widgets draw on. It has a second implementation,
`HeadlessPlane` in synth's `HeadlessUI.cpp`, which draws nothing and only
carries the controller. A `Widget` owns a `unique_ptr<Plane>`
(`Widget(Plane& parent)` makes `parent.createChild()`), so widgets and the
concrete layer are one object graph, both UI-thread-only.

A `Cell` is a large struct and holds a `std::string text`, so it is not trivially
copyable; copying a grid allocates for anything past the small-string size.

### The frame

`BufferPlane::refresh()` (root, UI thread) does everything:
`collect()` walks the tree to `Paint`s (position, clip, height) and sorts by
height; `compose()` writes each plane's cells into the root's `CellBuffer`,
setting aside a `BackdropLayer` for every backdrop (blur, dim) and every plane
that scrolls by a fraction of a cell; it also builds `ElevatedArea`s (shadows),
`CellBorder`s, `TextRun`s, mouse cursor areas and hit areas.

What goes to the display is plain data: the composed `CellBuffer`, the
`ImagePlacement`s (`shared_ptr<const Image>` each) and a `FrameInfo` of
vectors. `Backend::present()` / `presentTaking()` take them, **on the UI
thread**; `Backend::requestFrame()` is documented UI-thread-only. The terminal
encoder, the GTK window and Win32 only read what they are given.

So the system *already* has the shape the author describes in one respect:
between "what the widgets draw" and "what the backend shows" there is a
concrete, value-like frame. What is missing is that the thing before the
compositor (the plane tree with its cells) is owned by the UI thread, and that
the compositor is one UI-thread pass over it.

### Pictures

A chart is rendered on the UI thread: `trace_image::renderPicture()` makes a
canvas context (`nativeLinearContext()`), draws, copies the pixels out as a
`Picture` (8-bit `pixels` or float `hdr` with `hdr_scale`/`hdr_peak`), and
`Plane::drawImageAt()` / `drawHdrImageAt()` wraps them in an `Image` with a
new version. Backends upload on a version change. So a picture is already a
`shared_ptr<const Image>` that nothing mutates afterwards: the right shape to
hand across threads. What is wrong is only who makes it and how it gets from
one thread to the other.

`drawSharedImageAt()` keeps a registry of pictures by key in the root
(`shared_images_`, an unguarded `std::map`): UI-thread only, and meters would
not use it anyway (each frame is new).

The visualization thread today sends `VisualizationResultEvent`s through
`ThreadInbox`; `InteractiveUI::handleVisualizationResultEvent()` copies the
FFT bins, compares with the last, and feeds `LineChart`, the heatmap and the
level meter on the UI thread, which render pictures there. That is the
hop the goal removes. (It also does throttling and blanking by link class; see
`PerformanceProfile.h`.)

### What is already thread-safe

`ThreadInbox` (a mutex-guarded queue, drained on the UI thread, wakes the
loop), `RealtimeRing` (lock-free, trivially copyable payloads of up to 64
bytes), `Wakeup`, `StageStats`' atomics, `NativeContext`: Quartz's font cache
is `thread_local`, GDI+ is initialised once. Nothing in the planes, `Image` or
the backends is.

## Direction

### Three layers instead of two

1. **Scene** (thread-safe, concrete): a tree of layer records. Each has a
   place relative to its parent, a size, visible, elevation, band and blend,
   and a **content slot**. This is what the compositor reads.
2. **Content** (what a slot holds), of two kinds:
   - *cells*: the `CellBuffer` plus runs and placed images, as now;
   - *pixels*: a `shared_ptr<const Image>` (8-bit or float) with its pixel
     size, scale and peak.
3. **Document** (UI thread only): widgets, focus, layout, commands. Owns
   handles to scene layers; does everything it does today.

`Plane` keeps being what widgets draw on, so no widget changes. Underneath,
`BufferPlane` becomes a UI-thread wrapper that owns a scene layer and writes
into its cell content; the pen state and the `putstr()` family stay on the
wrapper, since they are drawing-API, not scene. The compositor then walks the
scene, not the widgets' planes. The split is also what a later compositor
thread would need, but that is not a goal here.

### Rule for who may do what

- UI thread: create and destroy layers, reparent, resize, change content kind,
  change anything that affects hit testing or focus.
- A layer's **place** (row, col in the parent) and **visible**: any thread, as
  one atomic value each (row and column packed in a 64-bit word so a move is
  never half seen). The compositor loads them once per frame.
- A **pixel layer's content**: one writer thread at a time (the thread that
  owns the handle). It draws into a back buffer and `publish()`es: the
  compositor sees the previous complete picture or the new one, never a
  mixture. Triple buffering or an atomic `shared_ptr<const Image>` swap; the
  writer never waits for the UI thread and the UI thread never waits for the
  writer.
- A **cell layer's content**: UI thread only, as now. Concurrent writes to
  cells are not needed for meters (they are pictures, or one-row sparklines
  that can be pictures) and would force `Cell` to become trivially copyable
  (interned or inline text). Left out on purpose; revisit only if a use shows.
- Lifetime: the writer's handle is to the content slot, not to the tree node.
  When the UI thread destroys the layer the slot is closed and a later
  `publish()` does nothing. The writer never keeps a plane alive and never
  touches the tree.

### Asking for a frame from another thread

`Backend::requestFrame()` is UI-thread only. A publish has to cause a frame,
coalesced: an atomic "frame wanted" flag plus the loop's `wake()` (as
`ThreadInbox` already wakes), checked where the loop turn starts. Frame
pacing (`FramePacer`, the app's link-class cap in `frameDue()`) stays the
UI thread's: a writer that publishes at 200 Hz still yields frames at the
pacer's rate, and the compositor reads only the latest picture. A writer
should be able to ask whether it is worth drawing (`wanted()`: the layer is
visible, on screen, and the link class allows scopes), so a hidden scope costs
nothing; today that decision is `scopes_on_screen_` and `profile_.scopes` in
`InteractiveUI`.

### Canvases (`rekola/canvas`)

The author expects canvas can have thread-safe pixel buffers.
What is needed from canvas:

- a drawing target a writer thread owns, whose pixels can be handed over
  without a copy where the backend allows (Cairo image surfaces share their
  data; Quartz and GDI+ may need a copy), and a way to make it a
  `cellui::Image` / `Picture` (8-bit, or float with scale and peak);
- two or three of them cycled, so drawing the next frame never touches the
  published one;
- the guarantee that independent contexts on different threads do not share
  state: fonts and glyph caches (Quartz has a per-thread cache already; Cairo's
  and Pango's font maps, and GDI+'s global state, need checking), colour-space
  conversion tables, and `startNativeLibrary()`;
- text, lines and polygons through the same context, so a meter draws its
  scale labels without touching the UI thread. (Today text for charts is laid
  out by the display from cell text runs; a pixel layer's text is canvas',
  which means a font the display has and a size that follows the display
  scale, both of which the writer must be told: `displayScale()`, cell pixel
  size.)

The painters in cellui (`TraceImage`, `SparklineImage`, `WaveformImage`,
`HeatmapImage`, `DialImage`) take values and a look and return a picture;
they would run on the writer's thread unchanged as long as they only use their
own context.

### The document side

Nothing in widgets needs to become thread-safe. A widget that shows a
concurrently drawn thing (say the arrangement view's scope row) owns a
`PixelLayer` handle; the app hands the writer thread the *other* end (the
writer handle, plus a way to read the current size in pixels and the display
scale). Layout still decides rows and columns on the UI thread, and the size
reaches the writer as a message; the writer redraws at the new size on its
next publish (until then the compositor scales or clips the old picture).

## What to check before writing the plan

- Does anything in the compositor depend on a plane's cells being stable
  across the pass in a way a pixel layer would break? (Bands, scroll layers,
  backdrops under a pixel layer: a pixel layer should be allowed anywhere a
  placed image is.)
- Window backends: the GTK window uploads a texture per `Image` version and
  keeps the stack cache keyed on prints of everything composed. A layer that
  publishes every frame invalidates the stack under it every frame; measure
  with a dialog open over a live scope.
- The terminal: a picture that changes every frame costs link bytes. The link
  class already limits scopes; a writer must still be told to stop.
- Where `Image` is built from a writer's buffer, the `version` must come from
  an atomic counter, not the root's.
- `shared_images_` and the stage statistics must stay off the writer path.
- A thread-sanitizer build (`-DSYNTH_ENABLE_SANITIZERS` is ASan and UBSan
  only) and a test that publishes from a thread while the UI composes. That
  test is what proves the claim; without it the design is a wish.
- `HeadlessUI`: pixel layers need a no-op writer there, since the
  visualization results are used for the status output.

## Order, if it holds up

1. Atomic place and visible; a frame request from any thread. Small, and
   already useful: a thread can move a plane.
2. The scene/content split inside `BufferPlane`, with cell content as it is
   and no change to widgets. The compositor reads the scene.
3. Pixel content and `publish()`; a test with a writer thread under TSan.
4. canvas: owned, cycled targets and the thread-safety audit.
5. Move one scope (the level meter is the simplest: a bar and a lamp) off the
   UI thread end to end, then the spectrum and the heatmap.

Steps 1 and 2 change no behaviour and can be tested with what exists.

## Open questions

- Is a pixel layer a kind of plane (`Plane::createPixelChild()`), or a
  separate handle that is attached to a plane's rectangle? The second keeps
  `Plane`'s API as it is and puts the cells and the picture in the same cells
  region, like `drawImageAt()` does today.
- One writer per layer, or may a layer be written from a pool? One writer per
  layer is much simpler and is all the use case needs.
- Should `Image` pixel buffers be pooled, so a 60 Hz meter does not allocate
  per frame? Probably yes (the cycled targets above are that pool).
- Does a pixel layer have its own pixel size (and so need to be told the
  display's), or is it always the layer's cells times the cell size? The
  first lets the writer draw at the display scale and be sharp.
- Cells on another thread: truly never, or only for a one-row sparkline on
  displays with no pictures (the terminal without a graphics protocol)? Those
  displays have the cell versions in `term/CellCharts.h`, which are text. That
  case may force the cell question after all.

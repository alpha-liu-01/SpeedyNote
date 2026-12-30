# The canvas: how the viewport is put together

This is for contributors who need to change how the canvas draws or how a tool
behaves. It explains where each piece lives and the rules the pieces follow. The
code comments carry the detail; this page is the map.

The canvas used to be one class, `DocumentViewport`, of about 20,000 lines. The R1
rework (2.0) split it into the parts below without changing what users see. It is
now a thin object that owns the parts and connects them. It is not a widget: it lives in
a **host**, either a widget or a Qt Quick item.

---

## The parts

```
 Qt events ──► InputRouter ──► DocumentViewport::handlePointerEvent ──► ToolController
                                     (in a CanvasHost)                 (one per tool)
                                          │
                     ViewportCamera ◄─────┤ owns ──► ObjectLocator, ContentResidency,
                     (pan, zoom, layout)  │          undo/redo
                                          │
                     host draws ──► buildScene ──► CanvasScene ──► CanvasRenderer
                                    (each frame)   (plain data)    (QPainter or GPU)
```

| Piece | Files | Does |
|---|---|---|
| **DocumentViewport** | `source/core/DocumentViewport.{h,cpp}`, `DocumentViewportScene.cpp` | Owns everything below, the public API for the UI, undo/redo, navigation, search highlights, and what the context menus hold. Implements `ViewportServices`, `UndoSink` and `ObjectHost` privately |
| **CanvasHost** | `source/viewport/CanvasHost.h` | What the canvas needs from around it: size, scale, repaints, cursor, focus, menus, the text editor, choosing a picture. `source/quick/CanvasItem` is the one of the app; `TestCanvas` is a plain widget for tests, benchmarks and the recorder of gestures, and draws with the CPU |
| **InputRouter** | `source/viewport/InputRouter.{h,cpp}` | Turns mouse, tablet and touch events into `PointerEvent`s; tracks the pointer sequence, the stylus eraser end and the off-page pan |
| **Fingers** | `FingerTracker`, `TouchGestures`, `PenNearby` (in `source/viewport/`) | `FingerTracker` works out which fingers are really down, with every correction for Android and iPadOS. `TouchGestures` makes pan, flick and pinch of them, and knows no platform |
| **ViewportCamera** | `source/viewport/ViewportCamera.{h,cpp}` | Zoom, pan and page layout: document ↔ viewport ↔ page conversions, which pages are visible, binary-searched page lookups |
| **PageTurner** | `source/viewport/PageTurner.{h,cpp}` | One page at a time: what a finger, a touchpad, a wheel or a key does to the page. Plain logic without a clock |
| **Tool controllers** | `source/viewport/tools/` | Everything a tool does (table below) |
| **CanvasScene** | `source/viewport/CanvasScene.h`, `CanvasContainer.h`, `CanvasOverlay.h` | What one frame shows, as plain data: the visible pages or tiles, their layers and objects, the live stroke, overlays, or a snapshot to blit |
| **CanvasRenderer** | `source/viewport/CanvasRenderer.h`, `QPainterCanvasRenderer.{h,cpp}` | Draws a `CanvasScene`. The QPainter renderer is the CPU canvas; `gpu/GpuCanvasRenderer` is the GPU one |
| **Caches and services** | `OverlayCaches`, `ContentResidency`, `ObjectLocator` (in `source/viewport/`), `PdfTileCache` (in `source/pdf/`) | Incremental live-stroke and lasso-path pixmaps; which pages and tiles keep stroke caches; which loaded page or tile holds an object; PDF tiles |

### Page layouts

`PageLayout` (`source/core/PageLayout.h`) says how the pages are arranged: down, sideways or one at a
time, one or two side by side, the first one alone or not. The device remembers it for each notebook.
Whether a notebook is read from right to left is in the notebook (`Document::rightToLeft`).

- **Groups:** pages side by side are a group. The camera keeps where each group starts *along the
  flow* and finds pages by halving. Code outside the camera must not assume that the next page is
  below: ask `flowAxis()`, `groupRect()`, `pageRect()`.
- **From right to left** the same layout is mirrored at x = 0, so pages have a negative x. The content
  doesn't begin at 0: use `contentRect()`.
- **One page at a time** the others don't exist for queries, except while a page is turned
  (`setTurning()`). The gap between pages depends on the zoom, so document coordinates change with
  it. Keep a point relative to its page if the zoom may change in between.
- **A turning page** is a pan gesture. The GPU canvas draws both pages; the CPU canvas moves two
  snapshots.
- **`PageFit`** is a zoom that follows the size of the view until the user zooms by hand.

### Tool controllers

| Controller | Tool | Owns |
|---|---|---|
| `PenController` | Pen, Marker | Strokes, straight lines, the live stroke, pen and marker settings |
| `EraserController` | Eraser (and the stylus eraser end) | The four erase modes, one undo entry per pass, the eraser cursor |
| `PanController` | Pan | The drag (also used by the off-page pan) |
| `LaserController` | Laser | The trail that glows and fades. Its lines are `VectorStroke`s, drawn like the pen's (`Overlay::lines()`), but never in the notebook or the undo history |
| `LassoController` | Lasso | Selecting ink, moving/rotating/scaling it, recolour, the stroke clipboard |
| `ObjectSelectController` | ObjectSelect | The object selection (shared by all tools), drag and resize, insert, delete, z-order, the object clipboard |
| `HighlighterController` | Highlighter | Text selection over PDF and OCR text, highlight annotations, Adjust |
| `TextBoxController` | (none) | Creating text boxes, writing in them, how a whole box looks |
| `LinkController` | (none) | Link objects, their slots and position links, PDF links |

Text boxes and links are objects, not tools. Their controllers serve
ObjectSelect and the Highlighter, and are plain classes rather than
`ToolController`s.

### The Qt Quick host

What the UI is made of. Without it (`-DSPEEDYNOTE_QUICK=OFF`) only the command line is built, and
the tests of everything below the UI.

| Piece (in `source/quick/`) | Does |
|---|---|
| `CanvasItem`, `CanvasView.qml` | The host, and its menu and question |
| `QuickFrames` | One per window: when it draws. `CanvasPacer` decides that, not Qt, or the pen lags behind. The canvas is drawn in Qt Quick's own pass, below all items |
| `QuickInput` | Decides what goes to a canvas and what to the UI on top of it, for the mouse, the pen and each finger on its own. Takes the pen's place from the screen, as Windows rounds the one in the window to whole pixels |
| `QuickWindow` | The window. On Wayland there is a plain one behind it, which passes on keys, focus and closing |

An item on top of a canvas takes the input if it accepts mouse buttons or touch, has a
pointer handler, or sets `property bool solid: true`. Everything else lets it through.

---

## How input flows

1. `InputRouter` receives the Qt event and builds a `PointerEvent`.
2. On a **press**, the viewport gives the sequence to the controller of the
   current tool. The stylus eraser end selects the eraser, whatever the tool, and
   shows its circle while it hovers.
3. **Moves and the release go to that same controller**, even if the tool
   changes in between. The exception: once the stylus reports its eraser end,
   moves erase.
4. **Commands** (copy, cut, paste, delete, Escape), the cursor, hover, the
   right-button rules and the context menu go to the current tool's controller
   through `ToolController` virtuals. Switching tools calls `deactivate()` on
   the controller being left.
5. **Fingers** move the view (`TouchGestures`), unless the current tool takes them
   (`ToolController::takesFinger()`, the laser pointer): then one finger is its
   pointer. A second finger, or the pen, ends that with `abandon()`, and two fingers
   move the page as always.

The **cursor** of a tool that draws is a dot of its colour and size (`DotCursor`), which
the system moves, so that the canvas has nothing to repaint. It is hidden while the pen
is down. Qt sets no cursors on Android: there `PlatformServices::setPointer()` does.

A controller sees the viewport only through **`ViewportServices`**: the document,
a read-only camera, repaint requests, undo (`UndoSink`), navigation, and
`notify()` for the viewport's signals. The object controllers also use
**`ObjectHost`**, which lists what they need from each other and from the
viewport. To change the view, a controller asks the viewport (pan gestures,
`navigateToPosition`); it never moves the camera itself.

## How a frame is built

The host asks for a frame, and `buildScene()` fills a `CanvasScene` in one of three
ways:
- **A snapshot frame** during a view gesture, a lasso transform or an object
  drag: a pixmap of the canvas, moved or scaled, with the moving thing drawn
  over it.
- **The containers:** the visible pages (paged) or tiles (edgeless) with their
  layers, objects, PDF tiles and per-page overlays (text selection, search).
- **Tool overlays**, collected from the controllers slot by slot
  (`BelowSelection`, `Selection`, `Cursor`) in a fixed order, so the draw order
  never depends on which tool is current.

The **button for a new page** is drawn here too, below the tools' overlays, so that it
stays with the pages in every frame of a gesture. `addPageButtonRect()` says where it
is, and `InputRouter` handles its presses.

The renderer then draws the scene. Nothing in the scene build paints, and nothing
in the renderer decides what to show.

---

## The page-count rule

Interactive operations must cost the same in a 10-page and a 5,000-page
document. Code on a frame or pointer-event path must not:
- loop over `pageCount()`, `allLoadedTileCoords()` or `loadedPageIndices()`, or
- load or parse pages outside the visible set and its eviction window.

Use instead:
- the camera's binary-searched layout (`pageAtPoint`, `visiblePages`, …);
- the visible containers of the frame;
- `ObjectLocator` to find which page or tile holds an object.

`--bench-scaling` measures this at 10, 1,000 and 5,000 pages, in the layout of
`SPEEDYNOTE_SCALING_LAYOUT` (such as `sideways` or `single two cover right`). A change that
makes a viewport row grow with the page count is a regression.

## Testing

| Suite | Covers |
|---|---|
| `--test-viewport-golden` | 31 reference frames, compared pixel for pixel (`tests/viewport/golden/`) |
| `--test-tool-controllers` | Sequence ownership, command routing, overlay order, each controller's wiring |
| `--test-viewport-camera`, `--test-input-router`, `--test-canvas-scene`, `--test-object-locator` | One component each |
| `--test-page-layouts` | Layouts in the viewport: turning pages by finger, wheel and key, fitting, right to left |
| `--test-viewport-unit` | The viewport as a whole, driven by synthetic pointer events |
| `--test-gpu-golden`, `--test-gpu-host` | The GPU canvas: the same frames, and in a real window. `tools/cross/cross.sh gpu-test` runs them in a container |
| `--test-quick-host` | The Qt Quick host in a real window: pictures, frames, input, menus, text editor |
| `--test-app-window`, `-shell`, `-launcher`, `-notebook`, `-panes`, `-duties` | The app, by clicking, writing and typing in its windows |
| `--test-input-recordings` | Gestures recorded on real devices do what they did before (`tests/input/`) |
| `--test-random-edits` | Notebooks changed at random by two devices, through the tools; each can be repeated by its number |
| `--test-merge` | Merging two copies of a notebook: each rule by itself |
| `--test-merge-random` | Copies changed at random by up to three devices, merged in every order: nothing lost, and the same result |
| `--test-sync` | Conflict files of sync programs, the lock of a notebook |
| `--test-server-sync` | Several devices and a server that breaks off, is slow or doesn't check versions. With `SPEEDYNOTE_TEST_SERVER`, a real one. |

Run them with `QT_QPA_PLATFORM=offscreen ./speedynote --test-<name>`, once more
with `QT_SCALE_FACTOR=2`. Tests reach private state as `friend`s of the
viewport and the controllers.

## Where to put a change

- **A tool's behaviour:** its controller. If it needs something new from the
  viewport, add a method to `ViewportServices` (any tool) or `ObjectHost` (the
  object tools), not a back door.
- **Something every tool draws the same way:** the scene build
  (`DocumentViewportScene.cpp`), or the renderer if it is about *how* things are
  drawn.
- **Something from the window system or the UI** (a menu, a dialog, a cursor): a
  method in `CanvasHost`, and both hosts. The canvas never opens a widget itself.
- **A new tool:** a `ToolController` subclass, a case in
  `DocumentViewport::controllerFor()`, and its place in
  `overlayControllers()` if it draws overlays. If the user can choose its colours, a
  `Kit` in `ToolState` that `followTools()` passes on; and an action in `Actions.cpp`.
- **A new signal from a controller:** a `ViewportEvent`. The viewport emits the
  signal, with any value read back from the controller.

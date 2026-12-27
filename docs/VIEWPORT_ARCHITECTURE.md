# The canvas: how the viewport is put together

This is for contributors who need to change how the canvas draws or how a tool
behaves. It explains where each piece lives and the rules the pieces follow. The
code comments carry the detail; this page is the map.

The canvas used to be one class, `DocumentViewport`, of about 20,000 lines. The R1
rework (2.0) split it into the parts below without changing what users see. It is
now a thin host that owns the parts and connects them.

---

## The parts

```
 Qt events ──► InputRouter ──► DocumentViewport::handlePointerEvent ──► ToolController
                                     (host QWidget)                    (one per tool)
                                          │
                     ViewportCamera ◄─────┤ owns ──► ObjectLocator, ContentResidency,
                     (pan, zoom, layout)  │          the child widgets, undo/redo
                                          │
                     paintEvent ──► buildScene ──► CanvasScene ──► CanvasRenderer
                                    (each frame)   (plain data)    (QPainter today)
```

| Piece | Files | Does |
|---|---|---|
| **DocumentViewport** | `source/core/DocumentViewport.{h,cpp}`, `DocumentViewportScene.cpp` | The `QWidget`. Owns everything below, the public API MainWindow uses, undo/redo, navigation, search highlights, context menus, child widgets (inline text editor, format bar, link bar, banners). Implements `ViewportServices`, `UndoSink` and `ObjectHost` privately |
| **InputRouter** | `source/viewport/InputRouter.{h,cpp}` | Turns mouse, tablet and touch events into `PointerEvent`s; tracks the pointer sequence, the stylus eraser end and the off-page pan |
| **Fingers** | `FingerTracker`, `TouchGestures`, `PenNearby` (in `source/viewport/`) | `FingerTracker` works out which fingers are really down, with every correction for Android and iPadOS. `TouchGestures` makes pan, flick and pinch of them, and knows no platform |
| **ViewportCamera** | `source/viewport/ViewportCamera.{h,cpp}` | Zoom, pan and page layout: document ↔ viewport ↔ page conversions, which pages are visible, binary-searched page lookups |
| **Tool controllers** | `source/viewport/tools/` | Everything a tool does (table below) |
| **CanvasScene** | `source/viewport/CanvasScene.h`, `CanvasContainer.h`, `CanvasOverlay.h` | What one frame shows, as plain data: the visible pages or tiles, their layers and objects, the live stroke, overlays, or a snapshot to blit |
| **CanvasRenderer** | `source/viewport/CanvasRenderer.h`, `QPainterCanvasRenderer.{h,cpp}` | Draws a `CanvasScene`. The QPainter renderer is the CPU canvas; `gpu/GpuCanvasRenderer` is the GPU one |
| **Caches and services** | `OverlayCaches`, `ContentResidency`, `ObjectLocator` (in `source/viewport/`), `PdfTileCache` (in `source/pdf/`) | Incremental live-stroke and lasso-path pixmaps; which pages and tiles keep stroke caches; which loaded page or tile holds an object; PDF tiles |

### Tool controllers

| Controller | Tool | Owns |
|---|---|---|
| `PenController` | Pen, Marker | Strokes, straight lines, the live stroke, pen and marker settings |
| `EraserController` | Eraser (and the stylus eraser end) | The four erase modes, one undo entry per pass, the eraser cursor |
| `PanController` | Pan | The drag (also used by the off-page pan) |
| `LassoController` | Lasso | Selecting ink, moving/rotating/scaling it, recolour, the stroke clipboard |
| `ObjectSelectController` | ObjectSelect | The object selection (shared by all tools), drag and resize, insert, delete, z-order, the object clipboard |
| `HighlighterController` | Highlighter | Text selection over PDF and OCR text, highlight annotations, Adjust |
| `TextBoxController` | (none) | Creating text boxes, the inline editor session, the format bar |
| `LinkController` | (none) | Link objects, the link bar, link slots and position links, PDF links |

Text boxes and links are objects, not tools. Their controllers serve
ObjectSelect and the Highlighter, and are plain classes rather than
`ToolController`s.

---

## How input flows

1. `InputRouter` receives the Qt event and builds a `PointerEvent`.
2. On a **press**, the viewport gives the sequence to the controller of the
   current tool. The stylus eraser end selects the eraser, whatever the tool.
3. **Moves and the release go to that same controller**, even if the tool
   changes in between. The exception: once the stylus reports its eraser end,
   moves erase.
4. **Commands** (copy, cut, paste, delete, Escape), the cursor, hover, the
   right-button rules and the context menu go to the current tool's controller
   through `ToolController` virtuals. Switching tools calls `deactivate()` on
   the controller being left.

A controller sees the viewport only through **`ViewportServices`**: the document,
a read-only camera, repaint requests, undo (`UndoSink`), navigation, and
`notify()` for the viewport's signals. The object controllers also use
**`ObjectHost`**, which lists what they need from each other and from the
viewport. To change the view, a controller asks the viewport (pan gestures,
`navigateToPosition`); it never moves the camera itself.

## How a frame is built

`paintEvent` calls `buildScene()`, which fills a `CanvasScene` in one of three
ways:
- **A snapshot frame** during a view gesture, a lasso transform or an object
  drag: a pixmap of the canvas, moved or scaled, with the moving thing drawn
  over it.
- **The containers:** the visible pages (paged) or tiles (edgeless) with their
  layers, objects, PDF tiles and per-page overlays (text selection, search).
- **Tool overlays**, collected from the controllers slot by slot
  (`BelowSelection`, `Selection`, `Cursor`) in a fixed order, so the draw order
  never depends on which tool is current.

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

`--bench-scaling` measures this at 10, 1,000 and 5,000 pages. A change that
makes a viewport row grow with the page count is a regression.

## Testing

| Suite | Covers |
|---|---|
| `--test-viewport-golden` | 22 reference frames, compared pixel for pixel (`tests/viewport/golden/`) |
| `--test-tool-controllers` | Sequence ownership, command routing, overlay order, each controller's wiring |
| `--test-viewport-camera`, `--test-input-router`, `--test-canvas-scene`, `--test-object-locator` | One component each |
| `--test-viewport-unit` | The viewport as a whole, driven by synthetic pointer events |
| `--test-input-recordings` | Gestures recorded on real devices do what they did before (`tests/input/`) |
| `--test-random-edits` | Notebooks changed at random by two devices, through the tools; each can be repeated by its number |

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
- **A new tool:** a `ToolController` subclass, a case in
  `DocumentViewport::controllerFor()`, and its place in
  `overlayControllers()` if it draws overlays.
- **A new signal from a controller:** a `ViewportEvent`. The viewport emits the
  signal, with any value read back from the controller.

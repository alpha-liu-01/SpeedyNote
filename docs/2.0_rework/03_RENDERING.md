# Workstream R: Rendering 2.0 (GPU canvas, vector-first ink, tiled PDF)

> Part of the [2.0 rework docs](README.md). The diagnosis is in
> [01_OVERVIEW.md §4](01_OVERVIEW.md#4-rendering-pipeline-the-root-of-complaint-1).
> Each sub-phase below gets its own detailed `*_SUBPLAN.md` before implementation.

---

## 1. Goals and non-goals

**Goals**
- A steady **120 fps pan, zoom and inertia** on 2560×1600 or larger tablets, measured
  with `ViewportPerfMonitor` p95 frame time.
- **Ink sharp at any zoom**, with no 4096 px cap and no blurry cache tiers.
- **PDF sharp at any zoom**, with memory bounded by *screen size*, not by DPI. The
  300 DPI cap goes away.
- **No synchronous PDF rendering on the GUI thread**, and no blank areas or full-cache
  rebuild hitch after a gesture.
- **No regression on the reference low-end devices** (Celeron N4000, Z3735F, EMR pen).

**Non-goals**
- Rendering PDF content as vectors on the GPU. That would mean writing a second PDF
  renderer. MuPDF stays the rasterizer; only *how much* it rasterizes and *when*
  changes.
- Front-buffer or low-latency ink rendering. This is a possible later item; see §8.

## 2. The key idea: "skip rasterization" correctly stated

Everything ends up as pixels. The real question is **when, how often, and at what
resolution** that happens.

| | 1.x (today) | 2.0 |
|---|---|---|
| Ink | Rasterized **once** into per-layer pixmaps at zoom × DPR, then blitted. Memory grows with page area × zoom². Sharpness breaks at the cap. | Kept as **GPU geometry** (triangle ribbons), rasterized **every frame** by the GPU at native resolution. Memory grows with stroke count and is independent of zoom. |
| PDF | Rasterized per page at zoom-dependent DPI, capped at 300 DPI. | Rasterized as a **tile pyramid**: a cheap low-res whole page plus high-res tiles **only for the visible region**. Memory is bounded by viewport size × a small factor. |
| Paper and grid | Lines redrawn with QPainter on every paint. | Drawn by a shader or as cheap geometry. |
| Text boxes, markdown, images | Drawn with QPainter on every paint (`QTextDocument::drawContents`). | Rasterized once per object at screen resolution into a texture, and rebuilt only when the object or zoom bucket changes. |

So the answer to "a true vector canvas that skips rasterization": **yes for ink,
which is most of the content, and no for PDF, which gets tiles instead**. Together
these remove both the DPI cap and the RAM explosion.

## 3. Target architecture

```
                  ┌──────────────────────────── DocumentViewport (thin host QWidget) ─┐
 input ──────────►│ InputRouter ─► ToolControllers (Pen, Eraser, Lasso, Object, Text…)│
                  │ FingerTracker ─► TouchGestures (vsync-paced)                      │
                  │ ViewportCamera (pan, zoom, page layout, visible set)              │
                  └───────────────────────────────┬───────────────────────────────────┘
                                                  │ builds
                                                  ▼
                                   CanvasScene (per frame, pure data):
                                   visible pages/tiles, layers, stroke refs,
                                   object refs, overlays, camera transform
                                                  │
                          ┌───────────────────────┴───────────────────────┐
                          ▼                                               ▼
              QPainterCanvasRenderer                          GpuCanvasRenderer
              (CPU fallback; today's code,                    (QRhiWidget;
               moved behind the interface)                     stroke meshes, tile textures)
                          ▲                                               ▲
                          └────────────── shared services ────────────────┘
                              PdfTileCache (async, byte budget, LRU, pyramid)
                              StrokeGeometryCache (ribbon meshes per stroke, LOD)
                              ObjectTextureCache (text boxes, images)
```

The interface is deliberately **narrow**: `beginFrame(scene)`, `drawPage`, `drawTile`,
`drawLiveStroke`, `drawOverlays` and `endFrame`. Hit-testing, tools and undo never
touch the renderer.

**Status (Dec 2026): the CPU half of this diagram is built (R1).** The contributor
map is [`VIEWPORT_ARCHITECTURE.md`](../VIEWPORT_ARCHITECTURE.md). As built:
- **Host:** `DocumentViewport` is the thin host (about 5.5k lines, from 20k).
- **Input and camera:** `InputRouter` and `ViewportCamera` live in
  `source/viewport/`. The touch gesture handler is unchanged and still drives
  the camera through the viewport; vsync pacing is R5.
- **Tools:** one controller per tool (Pen/Marker, Eraser, Pan, Lasso,
  ObjectSelect, Highlighter), plus text box and link controllers that the
  object tools share.
- **Scene and renderer:** `CanvasScene` and `QPainterCanvasRenderer` are built.
  The renderer's calls are `beginFrame`, `drawContainers` (all visible pages or
  tiles at once, since edgeless z-order runs across tiles), `drawLiveStroke`,
  `drawOverlays` and `endFrame`, plus `drawCachedFrame` for the snapshot paths a
  CPU renderer needs.
- **Services:** `PdfTileCache` is built (R2). The stroke-geometry and
  object-texture caches belong to the GPU renderer (R3/R4).

## 4. GPU technology choice

**Decided (R3, December 2026): raw QRhi in a `QRhiWidget`.** Needs Qt 6.9 or newer; on
older Qt only the CPU renderer is built.

The read-only canvas (paper, PDF tiles, ink, edgeless tiles) was built on both
candidates and measured on an Acer Chromebook Tab 10 (Mali-T860, 2048 × 1536) and a
Celeron N4000:

| | Raw QRhi | Qt Canvas Painter |
|---|---|---|
| Cost per stroke on screen, Acer / N4000 | 7-15 µs / 3 µs | 38-56 µs / 16 µs |
| Acer targets met, clocks fixed (p95 ≤ 16.7 ms; dense ink ≥ 50 fps) | 14 of 24 measurements; 22 after tuning the chosen path | none |
| Golden pictures | all pass | thin ink slightly off at low pixel ratios |
| Code | about 1,000 lines and its own shaders | about 650 lines, plus workarounds |

- **Why Canvas Painter lost:** each stroke is a draw call of its own with a stencil fill,
  and its general-purpose fragment shader is too slow for this GPU even for one
  full-screen fill.
- **What raw QRhi costs us:** shaders, pipelines and resource lifetimes are ours, and
  `qrhi.h` is semi-public, so a binary only runs with the Qt minor version it was built
  with. All of it stays behind `GpuCanvasRenderer`.
- **Not considered further:** QOpenGLWidget (GL only, deprecated on Apple) and the Qt
  Quick scene graph (would force the canvas into QML).

### Ink on the GPU: specifics to decide in the subplan
- **Geometry (built in R3).** Each stroke's ribbon becomes one triangle strip, the round
  caps included, in a static vertex buffer per layer. Pan and zoom only change uniforms.
  Rebuilding the whole layer after an edit is too slow; R4 rebuilds in pieces.
- **Detail (built in R3).** Vertices are most of what ink costs a slow GPU, so points that
  make less than about a tenth of a pixel of difference are left out, depending on the
  zoom. A layer gets a finer mesh once the user has stopped zooming in.
- **Old GPUs (R6).** Vertices hold half floats. Some drivers with only OpenGL ES 2.0
  (Mali-400) don't take those, and Qt reports no error; they get full floats, 28 instead
  of 20 bytes per vertex.
- **Antialiasing (built in R3).** Analytic, from the distance to the centreline; no MSAA.
- **Translucent markers and highlighters (built in R3).** A stencil reference per stroke,
  so each pixel is blended at most once per stroke.
- **Layer opacity (built in R4).** A layer below 100% is drawn to an offscreen target and
  composited with alpha. The CPU canvas still ignores the stored value, and no UI sets it.
- **Live stroke (built in R4).** A new point only changes the end of a stroke. The settled
  part is in a buffer that is only appended to; each frame writes the last points, up to
  about 64. It is the same mesh as that of the finished stroke, so nothing moves when the
  pen is lifted. The viewport-sized pixmap is only made for the CPU canvas.

## 5. Tiled PDF pyramid (renderer-independent, do this first)

This gives the biggest PDF-quality win, and it **also works on the QPainter backend**.
It can ship before any GPU work.

- **Levels.** Each page has a **base level**: a small whole-page image, always resident
  for visible ±N pages, so a page is never blank. On top of it are **detail tiles**:
  512 px squares rendered only where they are visible.
  - Detail tiles can be either a power-of-two pyramid or exact on-screen scale, with
    old-scale tiles as placeholders. The R2 design Q&A recommends **exact scale** for
    the CPU renderer, because a 1:1 blit is both the sharpest and the cheapest QPainter
    draw.
  - The tile key carries the scale, so the GPU renderer can switch to a pyramid later.
  - The base level is *not* the old 300 DPI whole-page cache. It is about 1024 px on
    the long side.
- **Budget.** Set a byte budget (for example 3× the viewport RGBA size: about 50 MB on
  a 2560×1600 tablet, 12 MB on 1280×800) and evict LRU by bytes. Today's cache counts
  entries, not bytes.
- **Never render on the GUI thread.** On a miss, draw the best available coarser
  level, scaled, and request the tile asynchronously; it fills in when ready. This
  replaces `getCachedPdfPage`'s synchronous path at `DocumentViewport.cpp:5210`.
- **Zoom changes do not clear the cache.** Old levels stay displayable until the new
  tiles arrive. This fixes the zoom-end hitch at `DocumentViewport.cpp:1246` and `:4883`.
- **MuPDF.** Render tiles with `fz_new_pixmap_from_page_number` plus a clip, or with a
  display list per page so each tile only replays it. Cache the
  `fz_display_list` per page: it is built once and tiles replay it cheaply.
- **Dark-mode inversion** happens on the worker thread, for both renderers.
- **On the GPU (built in R4).** A texture lives as long as the tile cache keeps its image,
  so there is one budget. Uploading is slow on weak GPUs (~7 ms per MB on a Mali-T860), so
  the next page's image and the tiles around the view go up ahead of a pan, at most 512 KB
  per frame.
- **Objects on the GPU (built in R4)** follow the same rules, with a budget of their own (96 MB). Text is drawn by
  QPainter in the background, at the exact scale of the screen once the zoom rests. Images are uploaded at the halved
  size that is just larger than on the screen, not with mipmaps: Mesa's driver for the Mali-T860 copies a mipmapped
  texture when it is first drawn (80-100 ms for 2000 × 1500 pixels).
- **Overlays on the GPU (built in R4)** are geometry: boxes, circles and dashed lines share one shader and are
  sent again with each frame, and selected strokes are meshed once and then moved by a matrix. A GPU renderer asks for
  them that way (`CanvasRenderer::wantsOverlayPixmaps`); the CPU keeps its pixmap caches.
- **Dragging on the GPU (built in R4)** takes no snapshot of the canvas. Selected strokes are drawn with a transform.
  Objects leave their page as soon as they have moved, and are drawn over the canvas until they are put down, so they can
  go to another page or out of the view of their own. A text box that is resized is laid out anew once per frame; where
  painting it takes more than 4 ms, it is painted smaller and stretched until the pen rests.
- **Zooming out (built in R4).** The GPU canvas shows at most 5 edgeless tiles along the longer side of the view, 36
  in all; the CPU canvas, which keeps a picture of each, 2. No more than 100 tiles stay loaded. The budget is
  200,000 ink vertices on the screen (a Mali-T860 is below 60 fps from about there); the debug overlay tells when a view
  has more.
- **Tabs (built in R4).** Every tab has a renderer with caches of its own. One that is hidden keeps only what its last
  frame showed, so that it is there at once when the tab comes back.
- **Reading strokes (built in R4).** Points are nearly all of a page's or tile's JSON, and are read directly from the
  text; Qt's parser gets the rest, and any list of points not written the usual way.
- **No instanced draws.** Mesa's driver for the Mali-T860 takes about 15 µs per instance, so rectangles, images and
  shapes are sent as indexed triangles.
- **Export is unaffected.** `MuPdfExporter` keeps its own path.

## 6. Frame pacing and gestures

- **Animation follows the display (built in R5).** A flicked page coasts by the time that
  passed since the last frame (`PanMomentum`), so it goes the same way at 60, 90, 120 and
  144 Hz and when frames are missed. On the GPU canvas each frame asks for the next. Qt does
  not pace a raster window, so the CPU canvas asks once per refresh of the screen.
- **Real-time gestures.** With geometry and tiles on the GPU, panning and zooming
  only changes the camera transform. The snapshot bitmap trick
  (`grabOpaqueViewport`), the blank revealed areas and the blurry pinch all go away.
  The CPU backend keeps the snapshot approach.
- **Input.** Keep `requestUnbufferedDispatch` on Android, which was the BUG-A004 fix.
  Coalesce input per frame for rendering, but feed every sample to the stroke model.
- **Since beta1** the app has only the Qt Quick host: `CanvasPacer` paces the whole window (`QuickFrames`),
  and the canvas is drawn in the same pass, below all items. The next two points tell how it was with widgets;
  that code is deleted.
- **`FramePacer` (built in R3).** Qt paints as soon as something changes and then waits in
  the buffer swap, so every frame shows input a refresh old. On Wayland the pacer paints
  when the compositor asks for a frame instead. It also renders the canvas separately from
  other widgets: together, Qt would repaint and upload the whole canvas area on the CPU.
  Where frames are ready early, it also waits up to 5 ms before painting, so that the frame
  shows newer input (`LateStart`, R5). The wait grows slowly and ends with any missed refresh.
- **A surface of its own on Wayland (R5).** Inside a window, Qt draws the canvas into the window
  once more, which on a slow GPU takes longer than the canvas itself (6 ms against 4 on a
  Mali-T860). So on Wayland the canvas is a subsurface in front of the window, which stays an
  ordinary opaque one (`GpuCanvasWindow`). It covers the widgets that lie on it, so it draws them
  too (`CanvasWidgets`): from a picture taken whenever Qt paints one, or as shapes for a widget
  that implements `CanvasItems`. **A widget of ours on the canvas that changes many times a second
  calls `CanvasWidgets::changed(this)` instead of `update()`.** Input is not affected.
  `CanvasPacer` paces all canvases of a window together. Without OpenGL, or with
  `SPEEDYNOTE_CANVAS_WINDOW=0`, the canvas is part of the window as elsewhere
  (`GpuCanvasSurface`); `=1` turns it on for other platforms, for tests.
- **The same on Android (R6).** There the canvas is a `TextureView` in the window, so Android draws the
  window from it and Qt's own drawing of the window falls away. On a Mali-400 at 800x1280 that shows
  57-60 fps instead of 45-49, and the page trails a finger by 31 ms instead of 39 (CPU canvas: 51).
  Qt's view would keep all input to itself; `CanvasInput.java` hands it to the window below.
- **Windows (R5).** With Direct3D 12 a new frame replaces the one waiting to be shown, so painting more
  often than the screen refreshes makes input newer: twice the refresh rate, or the same from 120 Hz up
  (`FrameCap`). Where Direct3D 12 can't draw a frame the canvas uses Direct3D 11, one frame per refresh, painted late.
  That includes Windows 10 1809 (LTSC 2019): Qt needs a newer Direct3D 12 than it has.
- **Once or twice per refresh (R6, `CanvasChoice::Rate`).** Painting twice per refresh makes input
  newer, but only where the GPU has the time: on an N4000 the pen lags 22 ms instead of 33, while a
  Mali-T860 loses frames and lags 13-34 ms more. So on Wayland, Automatic starts with one frame per
  refresh and tries two after 120 without a miss. Three misses close together end it, and each
  new try waits four times as long (`DoubleRate`). On Windows, Automatic is what the paragraph above
  says; on Android it is twice below 120 Hz; on X11 and macOS once, until someone measures it
  there. The user can set either in Settings → Tools; `SPEEDYNOTE_FRAME_RATE=auto|once|twice` goes first. Once on Windows
  means Direct3D 11, because Direct3D 12 queues frames then (55 ms of lag instead of 33). Twice does
  nothing with Direct3D 11, and iPadOS can't do it at all: Metal shows every frame there.
  Android never tells Qt when it wants a frame (`requestUpdate()` is a 5 ms timer there), so
  `CanvasPacer` keeps the rate by the clock. On the Mali-400 twice shows 57 fps instead of 55 and
  takes 28% of the GPU instead of 15; the lag is the same.

## 7. Backend selection and fallback

| Platform | Default in 2.0 | Fallback |
|---|---|---|
| Android, iOS | GPU (GLES or Vulkan on Android, Metal on iOS) | CPU, via a settings toggle |
| macOS | GPU (Metal) | CPU |
| Windows 10/11 | GPU (D3D12, else D3D11) | CPU |
| Linux | Wayland: GPU (GL). X11: CPU, the GPU can be chosen | CPU |
| HarmonyOS | Decide after testing the Qt 6.12 LTS HarmonyOS port | CPU |
| Software GL, VMs, Remote Desktop | CPU, by the driver's name (below) | |

At build time, `SPEEDYNOTE_GPU_CANVAS=AUTO` builds the GPU canvas when Qt is 6.9 or newer
and has ShaderTools and the private Gui headers. That keeps distro builds on older Qt
compiling. The Android script and the Windows installers ask for it with `ON`, so missing
ShaderTools are an error and not an app without the canvas. The macOS and iPadOS builds
stay on Qt 6.9.3 for macOS 12 and iPadOS 16; Qt 6.12 needs macOS 14.4 and iPadOS 18.

At run time, `CanvasChoice` decides once, before the first window with a canvas:

1. `SPEEDYNOTE_RENDERER=cpu|gpu`, if set, decides alone.
2. Else the user's choice in Settings → Tools: Automatic, GPU or CPU. A change takes
   effect after a restart. **Automatic is the GPU on Android, Windows, macOS, iPadOS and
   Linux with Wayland** (`CanvasChoice::gpuByDefault()`). On X11 it is the CPU: the canvas is a
   `QRhiWidget` there, which has only run on software drivers.
3. If the GPU canvas crashed while starting, the CPU, until the user asks for the GPU again.
4. Automatic also takes the CPU where the driver is no real GPU (llvmpipe, SwiftShader,
   Microsoft Basic Render, VMware, VirtualBox; the list is `CanvasChoice::notAGpu()`).

Two things can still go wrong after that:
- **The GPU can't be started**: the viewport goes on with the CPU renderer and logs why.
  The next start tries the GPU again.
- **The driver crashes**: `GpuStartGuard` leaves a mark in the settings before the GPU is
  touched, and removes it after 60 frames, after 5 s without a crash, on a normal exit, or
  when the app goes into the background. A start that finds the mark uses the CPU and tells
  the user once, with a button to try again.

Settings and the DebugOverlay (F10) show the renderer in use, and why it is the CPU if it
should have been the GPU. In debug and benchmark builds, `SPEEDYNOTE_GPU_FAULT=create` or
`first-frame` causes the two failures; `--test-canvas-choice` runs through them.

**Windows on ARM:** the x64 build gets no GPU under emulation on a Snapdragon 850, only
Microsoft's software renderer, so Automatic is the CPU there. Those devices need the
ARM64 installer.

## 8. Later and optional
- **Pen motion prediction.** On Android, `androidx.input.motionprediction`; on
  iPadOS, `UITouch` predicted touches. This hides 1–2 frames of latency.
- **Front-buffered ink on Android** (`androidx.graphics` low-latency APIs). This needs a
  native surface outside Qt's swapchain. It is high effort; do it only if latency
  complaints persist.
- **Instanced page backgrounds**, such as paper textures and shader patterns.

## 9. Sub-phases

| ID | Sub-phase | Size | Gate / exit criteria |
|---|---|---|---|
| R0 | **Device benchmark matrix.** Use DebugOverlay on a 120 Hz Android tablet, an iPad, a Celeron N4000, a Z3735F, an M-series Mac and a mid-range Windows laptop. Use three fixed test notebooks: dense ink, a 300-page PDF, and edgeless. | S | A baseline table is committed. Confirm PAINT-BOUND vs PRESENT-BOUND on Android. |
| R2 | **PdfTileCache** (§5) on the CPU renderer. **Goes first** (Dec 2026): it is a standalone app-wide module in `source/pdf/`, so it doesn't depend on R1. The provider region render (`5c836bc`, from PR #385) has landed; the design Q&A is answered and the plan is ready. | M | No GUI-thread PDF renders. Text is sharp at 400% zoom on a DPR-2 screen. Memory stays within budget. No page is ever blank (the base level is always drawn). |
| R1 | **Split DocumentViewport** into InputRouter, ToolControllers, ViewportCamera and CanvasScene behind a `CanvasRenderer` interface, with the CPU renderer as the only implementation. No visual change. **Done (Dec 2026).** | L | All `DocumentViewportTests` pass. Frame times are within ±5% of R0. |
| R3 | **GPU spike**, read-only, on Canvas Painter and on raw QRhi. **Done (Dec 2026): raw QRhi.** | M | See §4. |
| R4 | **GpuCanvasRenderer, full feature parity**: ink, layers, objects, overlays, live stroke, edgeless tiles, dark mode, selection transforms. **Done (Dec 2026).** | XL | Feature checklist complete. Golden-image comparison against the CPU renderer within tolerance. |
| R5 | **Vsync-paced gestures and inertia**, with snapshot paths removed on the GPU backend. **Done (Dec 2026)**; no 120 Hz tablet to check on yet. | S | p95 under 8.3 ms during pan and pinch on the 120 Hz tablet. |
| R6 | **Defaults and fallback** wiring (§7), plus a crash-safe automatic fallback. **Done (Dec 2026).** | S | GPU on by default on mobile and macOS. |

**Risks**
- `qrhi.h` is semi-public. *Mitigation:* keep it isolated behind `GpuCanvasRenderer`, and
  pin the Qt version per release.
- Bay Trail-class iGPUs could be *slower* on the GPU path than today's tuned CPU path.
  *Mitigation:* the CPU renderer stays and remains the default on those devices if R3
  shows a regression.

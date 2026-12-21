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
                  │ GestureController (existing TouchGestureHandler, vsync-paced)     │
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
              (CPU fallback; today's code,                    (QRhiWidget / QCanvasPainterWidget;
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

| Option | What it is | Pros | Cons |
|---|---|---|---|
| **Qt Canvas Painter** (`QCanvasPainterWidget`) | An HTML Canvas-2D-like API on QRhi, descended from NanoVG/QNanoPainter. Tech preview in 6.11; **the core API left preview in Qt 6.12 LTS** (released 30 Sep 2026). | Stays Qt Widgets. One API across Vulkan, Metal, D3D and GL. Fast to prototype, with familiar path, fill and stroke calls. SDF text. GPLv3 or commercial, which is compatible with SpeedyNote's GPLv3. | **Immediate mode**: paths are submitted every frame, so dense pages may be CPU-bound on tessellation. Rectangular clipping only. No dashes yet. Qt says there is still **no source or binary compatibility guarantee** even in 6.12. Requires Qt 6.11 or later. |
| **Raw QRhi** (`QRhiWidget`, Qt 6.7+) | Low-level cross-API GPU abstraction. | Full control: **retained vertex buffers per stroke**, instancing, stencil, custom shaders. Stroke ribbons are already a triangle strip (the left and right edges from `buildStrokePolygon`), so no general tessellation is needed. | More code: shaders (`.qsb` via `qsb`), pipelines and resource lifetimes. QRhi's API is also only "semi-public", with limited compatibility promises. |
| QOpenGLWidget | Plain GL. | Well known. | GL only. This means Metal through MoltenVK or a deprecated path on Apple, and it duplicates what QRhi already abstracts. |
| Qt Quick scene graph | A QML or QQuickItem canvas. | GPU by default, with good animation timing. | Forces a QML migration of the canvas host. See the UI doc for why that is not the 2.0 path. |

**Recommendation: a hybrid decided by a measured spike (sub-phase R3).**

1. Host the canvas in **`QCanvasPainterWidget`**, which is a `QRhiWidget`.
2. Use Canvas Painter for everything that is cheap and changes often: selection
   handles, lasso, cursors, page shadows, rulers, overlays and search highlights.
3. Prototype **ink** with Canvas Painter first. If a dense benchmark page (about
   3,000 strokes) cannot hold 120 Hz on the reference tablet because path submission
   is CPU-bound, move ink to a **retained-mesh QRhi pass**. This needs Canvas Painter
   to allow custom QRhi passes in the same frame; check that in the spike, and if it
   cannot, host on a plain `QRhiWidget` and draw the overlays with our own code.
4. Hide all of it behind `GpuCanvasRenderer` so Canvas Painter API churn stays in one
   file.

### Ink on the GPU: specifics to decide in the subplan
- **Geometry.** Build each stroke's ribbon (left and right edges plus round-cap fans)
  once, when the stroke is committed or loaded. Store it in a per-page or per-tile
  vertex buffer arena. Erasing splits a stroke into new strokes, so it maps to
  delete plus add and needs no mesh patching.
- **LOD.** Use subdivision levels ×1, ×2 and ×4 chosen by on-screen size. At low zoom,
  with many pages visible, fall back to a **cached texture per page** (the CPU cache
  idea, moved to the GPU and only used when zoomed out).
- **Antialiasing.** 4× MSAA is close to free on mobile tile-based GPUs. Alternatively
  use a one-pixel fringe with analytic alpha, NanoVG-style. Pick one in the spike by
  quality and performance on the Intel iGPU and Adreno/Mali.
- **Translucent markers and highlighters.** To match today's "no self-overlap
  darkening within a stroke", use a **per-stroke stencil**: draw the stroke so each
  pixel is written at most once per stroke. This replaces the temporary
  `QPixmap`-per-stroke at `VectorLayer.h:472`.
- **Layer opacity**, which is stored but currently ignored, becomes cheap: render the
  layer to an offscreen target and composite it with alpha.
- **Live stroke.** Append vertices to a dynamic buffer as points arrive. The
  viewport-sized `m_currentStrokeCache` pixmap is no longer needed.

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
- **Dark-mode inversion** moves to the worker thread (CPU path) or to a shader (GPU
  path).
- **Export is unaffected.** `MuPdfExporter` keeps its own path.

## 6. Frame pacing and gestures

- **Drive animation from the display, not a 16 ms QTimer.** On the GPU path,
  `QRhiWidget` frames follow the swapchain. Drive inertia and animated zoom from frame
  timestamps (`QWidget::update()` → `UpdateRequest` → measure Δt), not a fixed tick.
  This fixes judder on 90, 120 and 144 Hz panels. The `INERTIA_INTERVAL_MS = 16`
  constant goes away.
- **Real-time gestures.** With geometry and tiles on the GPU, panning and zooming
  only changes the camera transform. The snapshot bitmap trick
  (`grabOpaqueViewport`), the blank revealed areas and the blurry pinch all go away.
  The CPU backend keeps the snapshot approach.
- **Input.** Keep `requestUnbufferedDispatch` on Android, which was the BUG-A004 fix.
  Coalesce input per frame for rendering, but feed every sample to the stroke model.

## 7. Backend selection and fallback

| Platform | Default in 2.0 | Fallback |
|---|---|---|
| Android, iOS | GPU (GLES or Vulkan on Android, Metal on iOS) | CPU, via a settings toggle |
| macOS | GPU (Metal) | CPU |
| Windows 10/11 | GPU (D3D11 or D3D12), **opt-in until the beta gate is passed** | CPU |
| Linux | GPU (GL or Vulkan), opt-in until the beta gate is passed | CPU |
| HarmonyOS | Decide after testing the Qt 6.12 LTS HarmonyOS port | CPU |
| Software GL, VMs, Remote Desktop | CPU, picked automatically when QRhi creation fails | |

At build time, `SPEEDYNOTE_GPU_CANVAS` is ON when Qt is 6.11 or newer and OFF
otherwise. That keeps distro builds on older Qt compiling.

At run time, the renderer is chosen at viewport creation. If `QRhi` creation fails,
the CPU renderer is used and the reason is logged, and the DebugOverlay shows the
active backend.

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
| R3 | **GPU spike.** Use a `QCanvasPainterWidget` host to render the dense-ink and PDF notebooks read-only, with pan and zoom. | M | **Decision:** Canvas Painter for ink, or a retained QRhi mesh pass. Record p95 frame times on the 120 Hz tablet and the N4000. |
| R4 | **GpuCanvasRenderer, full feature parity**: ink, layers, objects, overlays, live stroke, edgeless tiles, dark mode, selection transforms. | XL | Feature checklist complete. Golden-image comparison against the CPU renderer within tolerance. |
| R5 | **Vsync-paced gestures and inertia**, with snapshot paths removed on the GPU backend. | S | p95 under 8.3 ms during pan and pinch on the 120 Hz tablet. |
| R6 | **Defaults and fallback** wiring (§7), plus a crash-safe automatic fallback. | S | GPU on by default on mobile and macOS. |

**Risks**
- Canvas Painter API churn, since Qt makes no compatibility guarantee. *Mitigation:*
  keep it isolated behind `GpuCanvasRenderer`, and pin the Qt version per release.
- The Android Qt OpenGL deadlock that kept us on 6.9.3. *Mitigation:* R0 retests on
  6.12 LTS. Try the Vulkan QRhi backend on Android as an alternative.
- Bay Trail-class iGPUs could be *slower* on the GPU path than today's tuned CPU path.
  *Mitigation:* the CPU renderer stays and remains the default on those devices if R3
  shows a regression.

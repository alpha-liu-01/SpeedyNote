# SpeedyNote Today: Project Overview (as of 1.6.3)

> Part of the [2.0 rework docs](README.md). This is a snapshot of where the codebase
> stands, written to ground the [roadmap](02_ROADMAP.md). Line numbers refer to the
> `test` branch at commit `925e145` (Nov 2026) and will drift.

---

## 1. What SpeedyNote is

A stylus-first note-taking and PDF-annotation app written in C++/Qt Widgets. It ships
on **six platforms**: Windows, Linux, macOS, Android, iPadOS and HarmonyOS. There is
also a Qt 5.15 build for 32-bit Windows and Windows 7.

Its design goal is low latency on cheap hardware: 360 Hz pen input on a Celeron N4000,
and smooth panning on an Atom Z3735F. In that world (EMR pen, ~1 MP display, DPR 1)
it beats most of its competition. Where it falls short is the newer kind of device:
high-DPI 90/120 Hz tablets, touch-first users, and people who expect a modern look.

## 2. Codebase at a glance

About **139k lines** of first-party C++ in `source/`, excluding vendored code
(MuPDF, miniz, QMarkdownTextEdit, ONNX Runtime headers).

| Area | Main files | Size | Notes |
|---|---|---|---|
| Canvas | `core/DocumentViewport.{h,cpp}` | **~26k** | A single QWidget handles rendering, input, tools, gestures, selection, caches and the PDF cache. |
| Canvas tests | `core/DocumentViewportTests.h` | 7.2k | A useful safety net for any refactor. |
| Data model | `core/Document`, `Page`, `layers/VectorLayer`, `strokes/`, `objects/` | ~15k | Clean and mostly free of rendering code. |
| App shell | `MainWindow.cpp/.h` | ~10.9k | Mediates between all UI pieces and the active viewport. |
| Settings | `ControlPanelDialog.cpp` | 2.3k | 8 tabs, and about 770 lines of commented-out older ones; writes directly into MainWindow. |
| UI components | `ui/` (launcher, toolbars, subtoolbars, action bars, sidebars, dialogs, widgets) | ~42.7k | 43 custom-painted widgets. |
| PDF | `pdf/` (MuPDF provider, exporter, search) | ~6k | MuPDF 1.24 for both rendering and export. |
| OCR | `ocr/` + 4 engine back-ends | ~5k | Windows Ink, ML Kit, Apple Vision, PaddleOCR/ONNX. |
| CLI / batch / sharing | `cli/`, `batch/`, `sharing/` | ~3k | Desktop only. |
| Platform glue | `android/`, `ios/`, `macos/`, `harmony/`, `platform/` | ~4k | Share sheets, pickers, dark mode, native menus. |

**Qt:** Qt 6 by default. Linux needs Qt 6.4 or newer; Android, iOS and macOS ship on
Qt 6.9.3. Android is pinned there because Qt 6.10 has an OpenGL deadlock (see
`docs/ANDROID_BUG_TRACKING.md`). The Qt5 compatibility layer is small:
`source/compat/qt_compat.h` plus about 53 `QT_VERSION_CHECK` guards.

**Qt modules:** Core, Gui, Widgets, Concurrent, Xml, Network and Svg. **No QML, Qt Quick,
OpenGL or QRhi is used anywhere.**

## 3. Architecture in one picture

```
 Launcher (separate top-level window, model/view)
     │ opens notebook
     ▼
 MainWindow ──────────────── mediator for everything (227 connects, 186 currentViewport() calls)
  ├─ Toolbar / NavigationBar / TabBar / Subtoolbars / ActionBars   (views: setters + signals)
  ├─ Sidebars: Layers, Pages, Outline, Notes tree, Markdown notes
  └─ TabManager → SplitViewManager → DocumentViewport (one per tab/pane)
                                         │  owns: tool state, gestures, selection,
                                         │        stroke caches, PDF cache, overlays,
                                         │        live-stroke buffer, undo plumbing
                                         ▼
                                     Document ── Page/Tile ── VectorLayer ── VectorStroke
                                                        └─── InsertedObject (image, text box, link, OCR text)
```

**Where state lives.** Tool, colour and thickness state is split between
`DocumentViewport` and the subtoolbars. The subtoolbars persist their own presets
through QSettings. MainWindow holds theme and accent state, and touches QSettings in
32 places. There is no view-model or application-state layer between the UI and the
canvas.

## 4. Rendering pipeline (the root of complaint #1)

Everything is drawn with **CPU QPainter into the QWidget raster backing store**.

| Stage | How it works today | Reference |
|---|---|---|
| Frame | `paintEvent` takes a fast path while a gesture is active. Otherwise it re-composites every visible page: paper, PDF pixmap, grid lines, per-layer caches and objects. | `DocumentViewport.cpp:3059` |
| Strokes | Each stroke is Catmull-Rom subdivided ×4 into a filled polygon, built again on every draw. Semi-transparent strokes allocate a temporary QPixmap per stroke. | `VectorLayer.h:422-513`, `:472`, `:1033` |
| Stroke caches | Three tiers per page or tile: **Capped**, a per-layer pixmap at zoom × DPR with the long side capped at 4096 px (blurry beyond that); **Focus**, clipped to the viewport; **Direct**, uncached and re-tessellated every frame. | `VectorLayer.h:572`, `DocumentViewport.cpp:19786` |
| PDF | Rasterized by MuPDF at `min(96 × zoom × DPR, 300)` DPI. Visible ±1 pages are preloaded in the background, but a cache miss renders **synchronously on the GUI thread**. Any zoom change clears the whole PDF cache. | `DocumentViewport.cpp:20443`, `:5210`, `:1246` |
| Pan / zoom | Grabs one full-viewport snapshot, then translates or scales that bitmap. Revealed areas show blank paper and pinch is blurry. The first frame after the gesture rebuilds every cache and re-renders the PDF synchronously. | `DocumentViewport.cpp:17477`, `:3075-3146` |
| Pacing | Inertia runs on a fixed 16 ms `QTimer` ("~60 FPS"), which is not vsync-driven. | `TouchGestureHandler.h:139` |
| Live stroke | A viewport-sized pixmap; only the tail segment is redrawn per input point. | `DocumentViewport.cpp:16754`, `:16932` |

**Why an Atom Z3735F pans at a steady 60 fps while a 2024 flagship tablet stutters:**

| | Z3735F tablet | Modern Android tablet |
|---|---|---|
| Panel | 1280×800, DPR 1, 60 Hz | 2560×1600 or more, DPR ≈ 2, 120 Hz |
| Pixels per frame | 1.0 MP | 4.1 MP (**4×**) |
| Pixels per second | 61 MP/s | 492 MP/s (**8×**) |
| Full-frame buffer | 4 MB | 16.4 MB, about 2 GB/s at 120 Hz before the compositor has even received it |
| Stroke cache leaves the "Capped" tier at | zoom ≈ 3.9 | zoom ≈ 1.9 |
| PDF hits the 300 DPI cap at | zoom ≈ 3.1 | zoom ≈ 1.6 (soft text above that) |
| Per-layer cache at zoom 1 | 3.4 MB | 13.8 MB per layer per page |
| Present path | GDI blit from system memory, which is cheap | Raster buffer handed to a GPU compositor every frame |

So this is not "QPainter on Android is broken". Every cost in the pipeline scales with
**zoom × DPR²**, the whole frame is rasterized on one CPU core, and on mobile the
result is then pushed through a GPU compositor anyway. The architecture fits the
hardware it was designed for and does not scale beyond it. The existing
`ViewportPerfMonitor` and `DebugOverlay` (Ctrl+Shift+D) already report a PAINT-BOUND
or PRESENT-BOUND verdict per frame path. Phase 0 of the roadmap uses them to confirm
this on real devices.

**Already GPU-friendly:** `StrokeOutline` (once `buildStrokePolygon`) produces pure geometry, the PDF
provider already returns `QImage`s from worker threads, and the data model has
almost no rendering dependencies. The only exceptions are `Page::customBackground`
and `ImageObject`'s cached pixmap.

## 5. UI layer (the root of complaint #2)

- **Styling is spread across many places.** There are about 209 inline
  `setStyleSheet` calls (72 of them in `ControlPanelDialog.cpp`) and 8 QSS files with
  placeholder substitution (`StyleLoader.h`). `ThemeColors.h` holds hardcoded
  palettes, and about 69 `setDarkMode()`/`updateTheme()` methods are driven by hand
  from `MainWindow::updateTheme()`.
- **No QStyle strategy.** Android forces Fusion with a hand-built dark palette.
  Windows switches between Fusion (dark) and `windowsvista` (light), and the palette
  code is duplicated between `Main.cpp` and `MainWindow.cpp`.
- **Icons are PNG pairs.** There are 78 icons, each with a `_reversed.png` dark
  variant chosen by string at about 43 call sites. None are SVG.
- **No live theme switching.** Nothing handles `ThemeChange` or `colorSchemeChanged`.
- **Mobile adaptation is ad hoc.** `MobileDialogFilter` maximizes every dialog, and
  there is no safe-area or insets handling and no bottom sheets. Touch targets are a
  mix of 28 px and 44–48 px. About 156 `#ifdef Q_OS_ANDROID/IOS` branches stand in for
  an adaptive layout system. The only responsive pieces are local: Launcher
  compact mode, Toolbar paging and LayerPanel.
- **Known unfinished cleanup.** The `docs/private` plans record ThemeManager
  extraction, external QSS (Toolbar plan E.2) and the Layer panel restyle as planned
  but not done.

**Important for the library question:** most of what makes SpeedyNote look dated
is custom-painted chrome (toolbars, subtoolbars, action bars, launcher cards,
layer rows). No third-party QStyle touches those. A style library only changes the
*standard* widgets (dialogs, settings, menus, lists). See
[04_UI_AND_PLATFORM.md](04_UI_AND_PLATFORM.md).

## 6. OCR (the root of complaint #3)

(This is 1.x. Since 2.0 there is one engine on every system, part of the app: [05_OCR.md](05_OCR.md).)

| Platform | Engine | Input | Handwriting-trained? | Language model |
|---|---|---|---|---|
| Windows | Windows Ink (`InkAnalyzer`) | Stroke trajectories (online) | Yes | Yes (system) |
| Android / iOS | ML Kit Digital Ink | Stroke trajectories with timestamps | Yes | Yes. Needs Google Play Services on Android. |
| macOS | Apple Vision (Accurate, language correction on) | Raster, 64 px strips | Partly | Yes |
| Linux | PP-OCRv5 **mobile** recognizer via ONNX Runtime | Raster, 48 px strips | Mostly printed and scene text | **No** (greedy CTC) |
| HarmonyOS | none | | | |

The Linux gap is structural, not a bug. It compares an online, handwriting-specific
recognizer that has a language model against a small printed-text recognizer with
lossy preprocessing and no language model. Details and the plan are in
[05_OCR.md](05_OCR.md).

## 7. Storage, CLI and sync (the root of complaint #4)

- **`.snb` is a directory bundle.** (This is 1.x. Since alpha2: [FORMAT_V4.md](../FORMAT_V4.md).)
  It holds a `document.json` manifest (format v3)
  and one compact JSON file per page or tile in `pages/<uuid>.json` and
  `tiles/x,y.json`. It also holds OCR sidecars and assets. Saves are incremental,
  and each file is written atomically with `QSaveFile`, except on HarmonyOS.
- **`.snbx` is a ZIP** of that bundle, optionally with the PDF embedded.
- **IDs:** notebook, page, layer, stroke and object UUIDs all exist. There are no
  per-page revisions, device IDs or tombstones, and the **manifest is written before
  the pages**.
- **CLI:** `export-pdf`, `export-snbx`, `import`, with `--json` and `--dry-run`. There
  is no sync command, and the CLI is desktop-only. Qt Network is linked but only
  used to download OCR models.

What makes sync hard today, and how to fix it, is in [06_SYNC.md](06_SYNC.md).

## 8. Strengths to preserve in 2.0

1. **Input latency and throughput on weak hardware.** This is the product's identity.
   2.0 must not regress the Celeron or EMR experience. It keeps a CPU fallback renderer
   and benchmarks it at every gate.
2. **Pure vector data model** with stable UUIDs. It is a good foundation for both a
   GPU renderer and sync.
3. **Incremental, per-page bundle format.** It is sync-friendly once hardened.
4. **Broad platform reach**, including HarmonyOS. Qt 6.12 LTS now supports HarmonyOS
   officially.
5. **A large test suite** around the viewport and document. It makes an aggressive
   refactor feasible.
6. **The CLI.** Power users already script around it, and sync should reuse it.

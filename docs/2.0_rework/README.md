# SpeedyNote 2.0 Rework

The planning documents for SpeedyNote 2.0, the major upgrade that addresses the four
most common community complaints:
1. Frame rate on high-DPI and 120 Hz tablets.
2. A dated UI, especially on mobile.
3. OCR accuracy on Linux.
4. No GUI cloud sync.

It does this **without giving up what 1.x does well**: low latency on cheap hardware.

| Doc | What's in it |
|---|---|
| [01_OVERVIEW.md](01_OVERVIEW.md) | How the 1.6.3 codebase works today, and *why* each complaint happens (with code references) |
| [02_ROADMAP.md](02_ROADMAP.md) | **Start here for the plan.** Phases, releases, the Qt baseline, quick wins for 1.x, release criteria, cut lines, risks, open decisions |
| [03_RENDERING.md](03_RENDERING.md) | Workstream R: GPU canvas (QRhi), vector-first ink, tiled PDF, frame pacing |
| [04_UI_AND_PLATFORM.md](04_UI_AND_PLATFORM.md) | Workstream U: style-library survey and verdicts, design system, Widgets or Qt Quick, one window, adaptive layout |
| [05_OCR.md](05_OCR.md) | Workstream O: why Linux OCR is worse, the eval harness, preprocessing fixes, LM decoding, model candidates |
| [06_SYNC.md](06_SYNC.md) | Workstream S: a sync-safe bundle format v4, the merge model, folder sync and WebDAV |
| [07_PLATFORMS.md](07_PLATFORMS.md) | Workstream P: who uses SpeedyNote (download data), the `PlatformServices` interface, and tiered per-platform polish (Android first) |
| [08_FEATURES.md](08_FEATURES.md) | Workstreams F and E: new features (autosave, two views, templates, tools, converters, extensions) and gaps in existing ones |
| [09_UI_LIST.md](09_UI_LIST.md) | Every part of today's UI, and what replaces it |

**State (Jan 2, 2027):** the GPU canvas was released as 2.0.0-alpha1. Safe notebooks (alpha2), folders, merging and
`speedynote sync` (alpha3) and the new UI (beta1) are done, but not published: a community group tests them. The next
public release is **2.0.0**, for GitHub, Flathub and HarmonyOS. Formulas, a Plasma style and handwriting
recognition without a grid are built. Before the release come more room on a page, notes from Xournal++, and sync inside the app. Page
templates wait for 2.1.

## The short version

- **Performance.** High resolution costs 8× the pixel throughput of the low-end
  tablets that run SpeedyNote smoothly (4× the pixels × 2× the refresh rate). Every
  cache and the PDF DPI scale with zoom × DPR, and everything is rasterized on one CPU
  core. QPainter isn't "broken on Android"; the CPU-raster architecture just doesn't
  scale to these screens. **2.0 adds a GPU renderer** (done). Ink is kept as retained GPU
  geometry, so it is sharp at any zoom and needs no pixmap caches. PDF is rendered as
  a tile pyramid, so memory is bounded by screen size and the DPI cap goes away. The
  CPU renderer stays as a fallback.
- **UI.** Most of the dated look comes from our own custom-painted chrome and about
  209 inline stylesheets, so no library can fix it alone. **2.0 builds a design
  system** (tokens, SVG icons, a ThemeManager), redesigns the chrome, and adds
  adaptive layouts, in one window. **It is built with Qt Quick**, decided by measuring: widgets
  are not GPU accelerated, which shows in everything that moves.
- **OCR.** Windows uses an online handwriting recognizer with a language model. Linux
  uses a small printed-text raster model with greedy decoding and lossy
  preprocessing. **Measure first** (eval set), fix the preprocessing, add beam search
  with a lexicon, then choose models by the numbers.
- **Features.** First what several of them need: a format that is safe to save often, and a
  `DocumentSession` that tells everyone about changes. On top of that come autosave, one
  notebook in two views, templates and new tools.
- **Sync.** The per-page bundle is close to sync-ready. Fix the save order, split out
  device-local state, and add revisions and tombstones (**format v4**). Then add a
  page-level 3-way merge by stroke UUID, folder-sync support and **WebDAV first**,
  shipped as experimental and backed by local version history.
- **Platforms.** Per month, Android is **≈ 52% of downloads**, Windows ≈ 27% and Linux ≈ 15%. Android is
  the platform where SpeedyNote runs and looks worst, so it becomes the primary
  reference platform for 2.0. Platform-specific code goes behind one
  `PlatformServices` interface and covers only what Qt can't reach: insets, back
  navigation, stylus buttons, system accent, icons, files. Layout stays
  platform-neutral.

## Conventions

- Sub-phase IDs (R1, U2, O3, S1, …) are used across documents. Each one gets a detailed
  `*_SUBPLAN.md` and `*_QA.md` before implementation, following the existing
  `docs/private` workflow.
- Code references (`file.cpp:line`) are as of commit `925e145` and will drift.

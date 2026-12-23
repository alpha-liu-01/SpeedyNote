# SpeedyNote 2.0 Roadmap

> Part of the [2.0 rework docs](README.md). This is the umbrella plan. Each workstream
> has its own document, and each sub-phase (R1, U2, S1, …) gets its own detailed
> `*_SUBPLAN.md` before implementation, following the existing `docs/private` convention.

---

## 1. What 2.0 is

2.0 is a **re-platforming of the canvas and the UI shell on top of the existing data
model**, not a rewrite. `Document`, `Page`, `VectorLayer`, the objects, MuPDF, the
OCR engines, the CLI and the test suites all carry over. What changes:

| Complaint | 2.0 answer | Workstream |
|---|---|---|
| Low frame rate on high-DPI / 120 Hz Android | GPU canvas (QRhi) with ink as retained GPU geometry, a tiled PDF pyramid, and vsync-paced gestures. The CPU renderer stays as a fallback. | [R: Rendering](03_RENDERING.md) |
| UI looks dated, especially on mobile | A design system (tokens, SVG icons, ThemeManager), a redesigned canvas chrome, adaptive layouts, and a modern QStyle for standard widgets. **Stays on Qt Widgets.** | [U: UI & Platform](04_UI_AND_PLATFORM.md) |
| Linux OCR accuracy | An eval harness, preprocessing fixes, LM decoding, and model upgrades chosen by measurement. A portable engine for Android without GMS and for HarmonyOS. | [O: OCR](05_OCR.md) |
| No GUI sync | Sync-safe bundle format v4, page-level 3-way merge, folder-sync support, then built-in WebDAV. Experimental in 2.0. | [S: Sync](06_SYNC.md) |
| Android performs and looks worst, yet is ≈ 52% of downloads | Android becomes the **primary reference platform**. `PlatformServices` handles system integration (insets, back, stylus buttons, accent, icons), with tiered polish per platform. | [P: Platforms](07_PLATFORMS.md) |

**Guiding fact:** per month, across GitHub releases and Flathub, Android is about
52% of downloads, Windows 27%, Linux 15%, iOS 4% and macOS 2%
(see [07 §1](07_PLATFORMS.md#1-who-actually-uses-speedynote)). Most users currently get
the *worst* version of SpeedyNote. 2.0 priorities follow from that: performance gates,
mockups and polish are judged on an **Android tablet first** and a Windows 2-in-1 second.

**Effort sizes** below are rough figures for one developer working with AI
assistance: S ≤ 1 week, M 1–3 weeks, L 3–6 weeks, XL 6 weeks or more. They exist to
compare items with each other, not as promises.

## 2. Platform and toolchain baseline

| | 1.x (now) | 2.0 (proposed) |
|---|---|---|
| Qt for official builds | 6.9.3 (Android, iOS, macOS); Linux ≥ 6.4 | **Qt 6.12 LTS** everywhere (released 30 Sep 2026, 5-year LTS; **HarmonyOS is an official LTS platform**) |
| Minimum Qt for distro builds | 6.4 | 6.8 (Qlementine's floor, if adopted). The GPU canvas is compiled only on Qt 6.9 or newer; older Qt gets the CPU renderer. |
| Qt5 / Windows 7 / 32-bit | Supported | **Dropped from 2.0.** Served by a `release/1.x` maintenance branch (bug fixes and format-compatible backports only). |
| New Qt modules | none | Qt ShaderTools, at build time only and only for the GPU canvas. **No QML in 2.0.** |

**Qt 6.12 on Android (done, Dec 2026):** the hang that pinned Android to 6.9.3 was not
an OpenGL deadlock. Newer Qt versions abort when the soft keyboard is forced open while
the window is being created. SpeedyNote no longer does that, and the Android build moves
to 6.12.1 (`docs/ANDROID_BUG_TRACKING.md`).

## 3. Phases

```
            Phase 0        Phase 1            Phase 2           Phase 3            Phase 4
           Groundwork  →   Untangle      →   GPU canvas    →   New look       →   Sync + polish
           (S–M)           (L–XL)            (XL)              (XL)               (L)
 Render     R0              R2 → R1           R3★, R4, R5, R6
 UI         U0              U1, U2                              U3, U4, U5, U6
 Sync       S0 (1.x)        S1                                                     S2, S3a, S3b
 Platform   A1·A2·A4 (1.x)  PlatformServices  A7                A1,A3,A5,A6,A8,    A9, I3, A11, W4
                                                                A10,W1–W3,I1,I2
 OCR        O1  ─────────── O2, O3 ─────────── O4 ───────────── O5   (parallel track, any time)
 Release                    2.0-alpha1        2.0-alpha2        2.0-beta           2.0 RC → 2.0
                                                                                  ★ = decision gate
```

### Phase 0: Groundwork
- Create the `release/1.x` branch. `main` becomes 2.0.
- Bump to Qt 6.12 LTS and run the Android deadlock retest (§2).
- **R0**: device benchmark matrix with the existing DebugOverlay and ViewportPerfMonitor.
  This confirms the [overview's](01_OVERVIEW.md#4-rendering-pipeline-the-root-of-complaint-1)
  explanation on real devices.
- **O1**: the OCR handwriting eval set and benchmark runner.
- **U0**: design direction and mockups.
- CI: build all six platforms on every push to `main`, at least as compile-only for
  iOS and HarmonyOS.

### Phase 1: Untangle (no new look, new internals)
Why this comes first: both the GPU canvas and the UI redesign must cut through
`DocumentViewport` (26k lines) and `MainWindow` (11k lines). Doing that on today's
structure would mean rewriting the same code twice.
- **R2 (first; done, Dec 2026)**: tiled PDF rendering on the CPU renderer.
  This is the **first user-visible win**: sharp PDFs at any zoom, bounded RAM, and no
  GUI-thread PDF renders.
  - **Why it can go before R1:** R2 is renderer-independent. It is built as a
    standalone app-wide `PdfTileCache` (`source/pdf/`), so the viewport only plans and
    draws tiles. R1 later just moves that call site, and the GPU renderer draws the
    same tiles as textures.
  - **It shrinks DocumentViewport:** the old PDF cache, the 300 DPI cap and the
    synchronous render path are deleted.
  - **Status:**
    - The provider-level region render and the `fz_device` leak fix were taken from PR
      #385 (MeJinx) as `5c836bc`. The rest of that PR is superseded by R2.
    - Built and accepted.
- **R1**: split DocumentViewport into InputRouter, ToolControllers, ViewportCamera,
  CanvasScene and the `CanvasRenderer` interface, with the CPU renderer behind it.
  - **Rule:** per-frame and per-event work must never depend on the number of
    pages. A scaling benchmark (10, 1,000 and 5,000 pages) is part of the gate.
  - **Status:** done (Dec 2026).
    - Phase 0 (baselines, scaling benchmark, golden frames) is done.
    - Phase 1 is done: the `ViewportCamera` extraction, with incremental layout.
    - Phase 2 is done: the `InputRouter` extraction (event normalisation,
      filtering and the view gestures that belong to no tool).
    - Phase 3 is done: `CanvasScene` and the `CanvasRenderer` interface, with
      the QPainter renderer behind it. The PDF first frame no longer builds
      MuPDF's page map on the GUI thread (31 ms instead of 162 ms at 5,000
      pages on the reference tablet).
    - Phase 4 is done: tool controllers. Every tool goes through the router and
      a controller; Pen/Marker, Pan and Eraser have their own, and the
      remaining tools are wrapped by a legacy controller until Phases 5-6.
    - Phase 5 is done: the Lasso tool has its own controller (selection,
      transform, recolour, clipboard and their overlays).
    - Phase 6 is done: ObjectSelect, text boxes, links and the Highlighter have
      their own controllers, the legacy controller is gone, and an object-id
      index replaced the per-frame walks over loaded pages. The viewport is
      down to about 5.5k lines.
    - **R1 is complete** (Phase 7, acceptance): dead code removed, TSan run
      (three races fixed in the PDF worker code), and a contributor map of the
      canvas in [`docs/VIEWPORT_ARCHITECTURE.md`](../VIEWPORT_ARCHITECTURE.md).
- **N1**: page-count independence of the document layer, without a format change.
  - **Close:** `needsMaterialization` and `cleanupOrphanedAssets` walk every page.
  - **Open:** the link-marker build parses every page file.
  - **Other walks:** the multi-source scroll-bar map, the eager page creation for
    new PDF notebooks, and the index-keyed outline/marker caches.
  - Runs in parallel with R1, and is backportable to 1.x.
- **U1**: the AppState / ToolState and Settings models, so MainWindow stops being the
  mediator.
- **U2**: ThemeManager, tokens and the SVG icon engine. All inline QSS is removed and
  live theme switching works.
- **S1**: bundle format v4, including local version history. **Goal 1: O(1) writes.**
  Today every save rewrites the whole manifest (about 190 B per page, ~700 KB for a
  3,650-page notebook). v4 must not write anything proportional to the page count
  on content saves or page insert/delete/move.
- **`PlatformServices`** interface ([07 §2](07_PLATFORMS.md#2-principle-platform-code-at-the-edges-not-in-the-layout)):
  move the existing Android, iOS, macOS and HarmonyOS helpers behind it.
- **Release 2.0-alpha1**: looks almost the same as 1.x, with new internals, sharp PDFs
  and format v4. Use it to shake out refactor regressions before anything visual
  changes.

### Phase 2: GPU canvas
- **R3 (decision gate, decided Dec 2026)**: the read-only canvas was built twice, on
  Qt Canvas Painter and on raw QRhi, and measured on the slowest tablets we have.
  **Raw QRhi won clearly**; Canvas Painter costs several times more per stroke and per
  pixel, and is removed. See [03 §4](03_RENDERING.md#4-gpu-technology-choice).
  - **Gate devices:** an Acer Chromebook Tab 10 (RK3399, Mali-T860, 2048 × 1536, Linux
    and Android), a Celeron N4000 tablet for "no worse than the CPU path", and a
    Samsung W737 (Windows on ARM, D3D11) for "no regression". No 120 Hz device is
    available, so the 120 Hz goal in §5 is unverified for now.
- **R4** (done Dec 2026): GpuCanvasRenderer at feature parity, verified with golden-image
  comparison against the CPU renderer. Opt-in until R6 sets the defaults.
- **R5**: vsync-paced gestures and inertia.
- **R6**: backend defaults and automatic fallback. The setting (Automatic, GPU, CPU) and
  the fallbacks are done (Dec 2026). Automatic is the GPU on Android and Windows; macOS,
  iOS and Linux are still to be checked.
- **Release 2.0-alpha2**: GPU canvas on by default on Android and Windows, and on iOS and
  macOS once checked there; opt-in on Linux.

### Phase 3: New look
- **U3**: the standard-widget style, either Qlementine or our own `SpeedyNoteStyle`.
- **U4**: the canvas chrome redesign.
- **U5**: FormFactor and adaptive layouts (Compact, Medium, Expanded; Touch or
  Pointer density; safe-area insets).
- **U6**: platform polish, led by Android: A1, A3, A5, A6, A8 and A10, then
  W1–W3, I1 and I2 (see [07 §8](07_PLATFORMS.md#8-ordering)).
- **Release 2.0-beta**: feature-complete UI. The GPU canvas becomes the default on
  Linux if the R4 and R6 gates hold.

### Phase 4: Sync and finishing
- **S2**: the merge engine. **S3a**: folder-sync conflict handling. **S3b**: the
  WebDAV transport, the CLI `sync` command, then the GUI.
- Translation pass for all new strings. Docs, screenshots and the README rewrite.
- **Release 2.0 RC**, then **2.0**, with sync labelled *Experimental*.

### Parallel track: OCR
O2 and O3 can land at any time, and O2 can be backported to 1.x. O4 (model choice) and
O5 (the built-in engine on Android without GMS and on HarmonyOS) can come before or
after 2.0 depending on bandwidth.

## 4. Do now, in 1.x (cheap, low-risk, independent of 2.0)

| Item | Why | Size |
|---|---|---|
| **Manifest-last save order** and a new `notebook_id` on import-as-copy (S0) | Protects users already syncing with Syncthing or Dropbox | S |
| **Inertia timer from the screen refresh rate** (`1000 / QScreen::refreshRate()` instead of the fixed 16 ms) | Less judder on 90 and 120 Hz panels, as a one-line-class fix | S |
| ~~**Keep stale PDF cache entries across zoom changes**~~ | **Superseded:** R2 is being built directly on `2.x_alpha`, and its old-scale tiles act as placeholders. Not worth a separate 1.x change. | — |
| **OCR preprocessing fixes (O2)** | Linux OCR accuracy, with no model change | S–M |
| **Android back-gesture routing (A2)**: popup → sidebar → selection → Launcher → background. There is no `Key_Back` handling today. | The most frequent Android navigation action | S |
| **Android adaptive and themed icon, and splash (A4)** | First impression for half of all users, for almost no effort | S |
| **Android 15 edge-to-edge check (A1)**: targetSdk 35 forces edge-to-edge, and nothing reads safe-area insets. Verify on a device and apply a minimal inset fix. | Possible chrome under the system bars on new devices | S |

## 5. Release criteria for 2.0

1. Pan and pinch p95 frame time ≤ 8.3 ms on the reference 120 Hz Android tablet with
   the dense-ink notebook, and ≤ 16.7 ms on the Celeron N4000 (no regression from R0).
2. PDF text sharp at 400% zoom on a DPR-2 screen. PDF cache memory within the
   configured budget.
3. Pen-to-pixel latency no worse than 1.x on any reference device.
4. Zero inline `setStyleSheet` calls (or only documented exceptions). Light and dark
   modes switch live. Every touch target is at least 44 px in Touch density.
5. A v3 notebook opens, edits, saves as v4 and round-trips through `.snbx` on all
   platforms.
6. Linux OCR CER measurably closer to Windows Ink on the O1 set. The target is set
   after the O1 baseline.
7. Sync: a week-long two-device soak test with zero data loss before the
   *Experimental* label can be dropped (that could happen in 2.1).

## 6. Cut lines, if time runs short

In order of what to cut first:
1. **S3b WebDAV GUI moves to 2.1.** 2.0 still ships format v4, version history and
   folder-sync merging.
2. **O4 and O5 move to 2.x.** 2.0 still ships O2 and O3.
3. **Tier-3 platform polish** (iPadOS, macOS, Linux, HarmonyOS items in 07) moves to 2.x.
   **Android tier-1 items are not cut.**
4. **GPU default on Windows and Linux** stays opt-in for 2.0.x. The GPU default on
   **Android** is not cut.

Never cut: R1 and R2 (the foundation), R4 parity, the CPU fallback, format migration
tests, or the version history that has to ship with any sync.

## 7. Top risks

| Risk | Impact | Mitigation |
|---|---|---|
| The R1 refactor of a 26k-line class introduces subtle input or tool regressions | High | Keep `DocumentViewportTests` green at every commit. Ship alpha1 before the visual changes. Make small, mechanical moves first. |
| `qrhi.h` is semi-public (no compatibility guarantee between Qt minor versions) | Medium | Isolate it behind `GpuCanvasRenderer`. Pin the Qt version per release. |
| Android Qt GL bugs (6.10 and 6.11 aborted at startup; solved in R3.3) | Medium | Try the Vulkan back-end if new ones appear. Keep the CPU fallback and Android on its own Qt pin if needed. |
| The GPU path is slower than the tuned CPU path on Bay Trail and Celeron iGPUs | Medium | Per-device default from R3 measurements. The CPU renderer stays first-class. |
| One maintainer, six platforms | High | Phase gates. Cut lines (§6). Keep the 1.x branch narrow (fixes only). |
| Sync data loss | Critical | Version history first. Merge property tests. Experimental label. Never silently drop. |

## 8. Decisions needed from the maintainer

| # | Decision | Recommendation |
|---|---|---|
| D1 | Drop Qt5, Windows 7 and 32-bit from 2.0, served by a 1.x branch | **Yes, with a longer-lived 1.x branch.** x86_32 has 246 downloads (≈ 10% of Windows, more than all of macOS), so commit to 1.x bug-fix releases for a stated period, e.g. 12 months after 2.0. **Android arm32 (≈ 7% of Android) is *not* dropped.** It is Qt 6 and needs the CPU renderer. |
| D2 | Qt 6.12 LTS as the official baseline on all platforms | **Yes.** The Android hang is solved (§2) |
| D3 | Canvas Painter vs raw QRhi for ink | **Decided (Dec 2026): raw QRhi**, for the whole canvas ([03 §4](03_RENDERING.md#4-gpu-technology-choice)) |
| D4 | QML in 2.0? | **No.** Maybe a QML Launcher experiment in 2.x. |
| D5 | Standard-widget style | **Spike Qlementine**; otherwise build our own `QProxyStyle`. **No Fluent libraries.** |
| D6 | Design language | A Plasma/Breeze-inspired neutral look plus iPad note-app conventions. Finalized in U0 mockups. This is the maintainer's preference, and it costs nothing extra because it is the default for every platform. Plasma desktop integration and mobile Linux ride on shared work ([07 §9](07_PLATFORMS.md#9-the-plasma-look-and-mobile-linux-maintainers-wish-at-low-cost)). |
| D7 | Sync scope for 2.0 | Format v4, version history, folder-sync merging, and WebDAV marked *Experimental*. No provider-specific OAuth APIs. |
| D8 | OCR model licensing | Ship only weights with redistributable licenses. No research-only datasets (e.g. IAM-OnDB) in shipped models. |
| D9 | Primary reference platform for performance gates and mockups | **An Android tablet**, then a Windows 2-in-1 |
| D10 | Android distribution beyond GitHub APKs | Consider F-Droid or IzzyOnDroid first (open source, no Play fees or policy churn), Play Store optionally later |
| D11 | Diverge the Android UI (QML, Kotlin/Compose or Flutter)? | **Not in 2.0.** Make 2.0 QML-ready at no extra cost (UI-agnostic models, a renderer that can be hosted by both `QCanvasPainterWidget` and `QCanvasPainterItem`). Revisit after 2.0 with Android feedback. If needed, build a **QML mobile shell** for Android, iPadOS and Plasma Mobile, piloted with the Launcher. Never Kotlin or Flutter. See [07 §10](07_PLATFORMS.md#10-should-the-android-ui-diverge-qml-kotlin-or-flutter). |

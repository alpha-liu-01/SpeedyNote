# SpeedyNote 2.0 Roadmap

> Part of the [2.0 rework docs](README.md). This is the umbrella plan. Each workstream
> has its own document, and each sub-phase (R1, U2, S1, …) gets its own detailed
> `*_SUBPLAN.md` before implementation, following the existing `docs/private` convention.

---

## 1. What 2.0 is

**Where we are (Dec 2026):** 2.0.0-alpha1 is out: the new canvas (workstream R). 2.0.0-alpha2,
safe notebooks, is done, but not published on its own. Neither will alpha3 be: beta1 is the next
public release and brings both. The new UI (beta1) does all that the old one did, and the old one is
deleted since December 30, 2026. Next are the platforms' own styles, then sync (§3).

2.0 is a **re-platforming of the canvas and the UI shell on top of the existing data
model**, not a rewrite. `Document`, `Page`, `VectorLayer`, the objects, MuPDF, the
OCR engines, the CLI and the test suites all carry over. What changes:

| Complaint | 2.0 answer | Workstream |
|---|---|---|
| Low frame rate on high-DPI / 120 Hz Android | GPU canvas (QRhi) with ink as retained GPU geometry, a tiled PDF pyramid, and vsync-paced gestures. The CPU renderer stays as a fallback. | [R: Rendering](03_RENDERING.md) |
| UI looks dated, especially on mobile | **A remake, not a reskin:** one window for the whole app, a design system (tokens, SVG icons, ThemeManager), new canvas chrome, adaptive layouts, and motion that runs on the GPU. **Built with Qt Quick** ([04 §4](04_UI_AND_PLATFORM.md#4-widgets-or-qt-quick)). | [U: UI & Platform](04_UI_AND_PLATFORM.md) |
| Linux OCR accuracy | An eval harness, preprocessing fixes, LM decoding, and model upgrades chosen by measurement. A portable engine for Android without GMS and for HarmonyOS. | [O: OCR](05_OCR.md) |
| No GUI sync | Sync-safe bundle format v4, page-level 3-way merge, folder-sync support, then built-in WebDAV. Experimental in 2.0. | [S: Sync](06_SYNC.md) |
| Android performs and looks worst, yet is ≈ 52% of downloads | Android becomes the **primary reference platform**. `PlatformServices` handles system integration (insets, back, stylus buttons, accent, icons), with tiered polish per platform. | [P: Platforms](07_PLATFORMS.md) |
| Missing features, and existing ones with gaps | Autosave, one notebook in two views, more page layouts, templates, new tools, converters, complete PDF export. | [F and E: Features](08_FEATURES.md) |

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
| Minimum Qt for distro builds | 6.4 | **6.9 with Qt's private headers, from beta1 on** (decided Dec 2026): the new UI needs them. Older systems have the Flatpak. |
| Qt5 / Windows 7 / 32-bit | Supported | **Dropped from 2.0.** Served by a `release/1.x` maintenance branch (bug fixes and format-compatible backports only). |
| New Qt modules | none | Qt ShaderTools, at build time only and only for the GPU canvas. Qt Quick for the new UI (D4). |

**Qt 6.12 on Android (done, Dec 2026):** the hang that pinned Android to 6.9.3 was not
an OpenGL deadlock. Newer Qt versions abort when the soft keyboard is forced open while
the window is being created. SpeedyNote no longer does that, and the Android build moves
to 6.12.1 (`docs/ANDROID_BUG_TRACKING.md`).

## 3. Phases

### The order, and why

**Neither features first nor appearance first: first what both of them stand on.**

1. **The notebook comes first (alpha2).** Autosave, sync, templates, new object types and
   two views of one notebook all need changes to how a notebook is stored or shared in
   memory. The file format should change once, not once per feature. It also needs no
   design decisions, so it can start now.
2. **Then the UI (alpha3 and beta1).** Features that live in the UI wait for it.
   Building a shape toolbar today means building it twice.
3. **Then sync and templates in the UI (beta2).** Their engines are built earlier and
   tested through the CLI.
4. **Fixes to existing features go where their code is being changed anyway.** Bugs that
   lose content don't wait.
5. **Platform hacks are replaced, not polished.** Most of them disappear with the single
   window and `PlatformServices`.

```
              alpha1 ✔        alpha2            alpha3             beta1            beta2          2.1+
              GPU canvas  →   Safe notebooks →  UI foundations  →  New UI       →   Sync and    →  Later
                                                                                    templates
 Render       R0–R6
 Notebook                     S0, S1, N1, N2    S2                                  S3a
 Features                     F1, F9 spec       F3, F7             F2, F4, F6, F8,  F5a            F5b, F9 more, F10
                                                                   F11
 Existing                     E1, E2            E4                 E3, E5, E6, E7
 UI                           U0, U0b ───────►  U1, U2             U7, U3, U4, U5
 Platform                                       PlatformServices,  U6 (A1, A3, A5,  A9, I3, W4     A11, App Store?
                                                P1 touch, A2, A4   A8, A10, W1–W3,
                                                                   I1, I2)
 Sync                                           S3b (CLI only)                      S3b (GUI)
 OCR          O1, O2, O3 at any time (parallel track) ─────────────────────────►    O4, O5
```

### Done: 2.0.0-alpha1 (Dec 2026)

Workstream R, all of it. It looks like 1.x and keeps its file format.

| ID | What | Result |
|---|---|---|
| R0 | Device benchmarks | Baselines on the slowest tablets we have |
| R2 | Tiled PDF rendering (`source/pdf/PdfTileCache`) | Sharp at any zoom, bounded RAM, no PDF rendering on the GUI thread. Started from a commit in PR #385 (MeJinx). |
| R1 | `DocumentViewport` split into camera, input router, tool controllers, scene and renderer | `DocumentViewport.cpp` went from 20.5k to 5.8k lines. Map for contributors: [`docs/VIEWPORT_ARCHITECTURE.md`](../VIEWPORT_ARCHITECTURE.md) |
| R3 | GPU technology | Raw QRhi won clearly over Qt Canvas Painter ([03 §4](03_RENDERING.md#4-gpu-technology-choice)) |
| R4, R5 | GPU canvas on a par with the CPU canvas; gestures and inertia paced by the display | Checked against the CPU canvas with golden images |
| R6 | GPU by default, automatic fallback, a setting | On everywhere except Linux with X11 |

**The rule from R1 stays for everything that follows:** work per frame and per event must
never depend on the number of pages. A scaling benchmark (10, 1,000 and 5,000 pages)
guards it.

### alpha2: Safe notebooks

**Done (Dec 2026), not published on its own.** Its release notes, with the warning about the
format, and the checks on Android, macOS and iPad go with beta1.

It looks the same as alpha1. What it gives users: nothing gets lost.

- **S0 and S1**: safe saves and bundle format v4 ([specification](../FORMAT_V4.md)), and
  version history ([06 §2](06_SYNC.md#2-phase-s1-a-sync-safe-bundle-format-v4)) (done). **O(1) writes:** in 1.x
  every save rewrites the whole manifest (about 700 KB for a 3,650-page notebook); now a stroke
  writes its page only. v4 settles the container, not the content: apps keep what they don't know, so new text,
  shapes, templates and annotations can come later without a v5.
- **N1**: page-count independence of the document layer (done). An index on the device says what
  is on which page: files, links, bookmarks, how far objects reach. It is checked in the background
  after opening. Closing a 5,000-page notebook took 200 ms, now 0.1 ms; its link markers 145 ms,
  now 0.5 ms.
- **N2: `DocumentSession`** (done). The open notebook, whoever looks at it: it reports every
  change, has the one undo history, and decides which pages stay in memory. **Five features need
  this one piece:** autosave, two views of one notebook, applying changes from sync, OCR, and
  extensions.
- **F1**: autosave and recovery after a crash (done). At most the last seconds are lost.
- **E1**: complete PDF export (done). Text boxes and all other objects are in the PDF (#383), and
  edgeless notebooks can be exported too (#398), as one page or as sheets with an overview.
- **Edgeless canvases across tile borders**: a line that crosses a border is one line for the
  eraser and the lasso, and large objects are always drawn (done).
- **E2**: better stroke outlines (done).
- **U0 runs in parallel**: what replaces today's UI ([list](09_UI_LIST.md)), then mockups. It
  needs the maintainer more than code, and it is what would hold up beta1.
- **U0b, also in parallel**: Widgets or Qt Quick, decided by measuring on the tablets
  ([04 §4](04_UI_AND_PLATFORM.md#4-widgets-or-qt-quick)) (done: Qt Quick).
- **A notebook saved by alpha2 no longer opens in 1.x or alpha1.** The first change keeps a v3
  copy, and the release notes must say so at the top. This has to be enforced by the format:
  1.6.3 would open a v4 notebook and save it back with losses
  ([06 §2](06_SYNC.md#2-phase-s1-a-sync-safe-bundle-format-v4)).

### alpha3: Foundations of the new UI

**Done (Dec 2026). A milestone, not a release.** Its notes go with beta1, like those of alpha2. `speedynote
sync` is still in a week of real use between two devices.

- **U1**: AppState, ToolState and Settings models, so MainWindow stops being the mediator.
- **U2**: ThemeManager, tokens and SVG icons, only in the new UI: the old one is replaced soon
  after.
- **`PlatformServices`** ([07 §2](07_PLATFORMS.md#2-principle-platform-code-at-the-edges-not-in-the-layout)),
  and **P1**: one touch path instead of `TouchGestureHandler`'s workarounds.
- **The canvas without a widget:** it runs in the old UI and in Qt Quick, which beta1 needs.
- **F7** (laser pointer) and **F3** (page layouts). Both are small in the UI; the laser is
  the first tool built on ToolState and shows whether U1 works.
- **S2** and the CLI half of **S3b**: `speedynote sync` runs from scripts before there is
  any sync UI. That is the longest possible test before most users touch it.

### beta1: The new UI

**The order:** first everything the old UI can do, then what is new. **The old UI was deleted on December 30, 2026.** The
Mac and the iPad get beta1 when their style is ready, HarmonyOS when the new UI has been built there.

- **U7**: one window. The launcher, settings and dialogs become pages and sheets inside it.
  This comes before U4, because it decides where everything else is placed.
- **U3, U4, U5**: standard controls, canvas chrome, adaptive layouts including upright
  phones and 8-inch tablets.
- **U6**: platform polish, led by Android.
- **F2** (one notebook in two views), **F4** (two panes, side by side or on top of each other), **F6** (shapes)
  and **F8** (the new text tool, with formulas).
- **Annotations** as cards next to their place, or pinned beside the page. There is no notes sidebar any more.
- **F11**: one notes folder, where new notebooks are from the start, with real folders and colour marks in the launcher.
  Sync in beta2 builds on it.
- **E3, E5, E6, E7**: dark mode that only changes how a page is shown, finding your way on edgeless canvases, dropping
  images, drawing with a finger.

### beta2: Sync and templates

- **S3a** and the GUI of **S3b**: WebDAV with automatic sync, labelled *Experimental*.
  It is a setting of a notes folder (F11).
- **F5a**: page templates as files.
- Android and iPad folder access (**A9**, **I3**), shell integration (**W4**).
- Then the translations, docs, screenshots and README. **RC**, then **2.0**.

### 2.1 and later

- **F5b**: template fields with OCR, and the template editor.
- **F9**: more converters. **F10**: scripts.
- Opacity and lock of layers: both are in the file and are drawn, but had no switch in the old UI either.
- **F12**: things beside the page. More than two panes (F4). Handwritten formulas to LaTeX (OCR).
- Preview of the back gesture on Android 13 and newer. Qt has nothing for it yet.
- **O4, O5, A11**, a possible App Store release (D16), HarmonyOS on official Qt.

### Parallel track: OCR
O1, O2 and O3 can land at any time. O4 (model choice) and O5 (the built-in engine on
Android without Google services and on HarmonyOS) are planned after 2.0. Issue #380 (OCR
does nothing in the Flatpak): the Flatpak reads and finds the text, but nobody is told. Failures are
now reported and the confidence is right; the new UI (beta1) says what was found and shows it.

## 4. The 1.x branch and early fixes

1.6.3 stays the version for Windows 7, 32-bit Windows and everyone who wants no alphas. It
gets **serious bug fixes only**, from a `release/1.x` branch that still has to be created
from the 1.6.3 release.

| Item | State | Where |
|---|---|---|
| **Manifest-last save order**, new `notebook_id` on import-as-copy (S0) | Done. A save now counts as a whole or not at all. | alpha2, not ported (decided) |
| **Text boxes in PDF export** (part of E1) | Done | alpha2, not ported |
| Smooth inertia on 90 and 120 Hz screens | Done in 2.0 (R5) | not ported |
| PDF cache entries kept across zoom changes | Replaced by R2 | not ported |
| Android Back (A2) | Done for the old UI: menu or dialog, search, sidebars, selection, leaving the notebook (saved first), background. In beta1 also sheets, panels, choosing pages and text. | alpha3 and beta1 |
| Adaptive icon and splash on Android (A4) | Done, with a themed icon | alpha3 |
| Edge-to-edge on Android 15 and newer (A1) | Done in beta1, on all Android versions: the page goes on under the bars | beta1 |
| OCR preprocessing (O2) | Open | any time |

## 5. Release criteria for 2.0

1. Pan and pinch p95 frame time ≤ 8.3 ms on the reference 120 Hz Android tablet with
   the dense-ink notebook, and ≤ 16.7 ms on the Celeron N4000 (no regression from R0).
2. PDF text sharp at 400% zoom on a DPR-2 screen. PDF cache memory within the
   configured budget.
3. Pen-to-pixel latency no worse than 1.x on any reference device.
4. One theme for everything, no inline styles. Light and dark modes switch live. Sheets,
   sidebars and lists move at 50 fps or more on the Acer, and at 60 on the N4000. Every touch target is at least 44 px in Touch density.
5. A v3 notebook opens, edits, saves as v4 and round-trips through `.snbx` on all
   platforms.
6. Linux OCR CER measurably closer to Windows Ink on the O1 set. The target is set
   after the O1 baseline.
7. Killing the app at any moment, also in the middle of a save, loses at most the last
   few seconds and never the notebook.
8. No separate top-level windows on Android and iPadOS.
9. What is on the page is in the exported PDF.
10. Sync: a week-long two-device soak test with zero data loss before the
   *Experimental* label can be dropped (that could happen in 2.1).

## 6. Cut lines, if time runs short

In order of what to cut first:
1. **F6** (shapes, except the straight line), then **E7** (drawing with a finger), then **F2** (one notebook in two views),
   then the darkening of paper in **E3**.
2. **F5a** (templates as files) moves to 2.1. The room for it in format v4 stays.
3. **S3b's GUI moves to 2.1.** 2.0 still ships format v4, version history, folder-sync
   merging and `speedynote sync`.
4. **Tier-3 platform polish** (iPadOS, macOS, Linux, HarmonyOS items in 07) moves to 2.x.
   **Android tier-1 items are not cut.**

Never cut: S0, S1, N2 and F1 (no lost notes), E1, the single window, the CPU fallback,
format migration tests, or the version history that has to ship with any sync.

**New ideas go on the 2.1 list by default.** Adding one to 2.0 means taking one out.

## 7. Top risks

| Risk | Impact | Mitigation |
|---|---|---|
| **The scope grows faster than it is finished.** 2.0 now has a canvas, a format, a UI remake, sync and new features. | High | Every release stands on its own and is useful. Cut lines and the 2.1 list (§6). |
| Format v4 damages notebooks or strands users on one version | Critical | The first change keeps a v3 copy. Old versions cannot open v4 at all. Migration and kill-during-save tests before alpha2. |
| The UI remake drops something people rely on | Medium | The [list](09_UI_LIST.md) covers every part of today's UI. The maintainer signs it off and uses only the new UI before the old one is deleted. A few others try it before beta1. |
| `qrhi.h` is semi-public (no compatibility guarantee between Qt minor versions) | Medium | Isolate it behind `GpuCanvasRenderer`. Pin the Qt version per release. |
| Android Qt GL bugs (6.10 and 6.11 aborted at startup; solved in R3.3) | Medium | Try the Vulkan back-end if new ones appear. Keep the CPU fallback and Android on its own Qt pin if needed. |
| New chrome over the canvas brings back repaint bugs (black bars on Android and iPadOS) | Medium | Known cause and rule: next to a GPU canvas, at least one widget in the window stays non-opaque. Test on real devices early in U7. |
| One maintainer, six platforms | High | Phase gates. Cut lines (§6). Keep the 1.x branch narrow (serious fixes only). |
| Qt Quick makes the pen slower or needs too much memory on small devices | High | Measured in U0b on seven devices: pen lag is no worse than alpha2, memory is within the limits. Both are checked again when the real UI is built. |
| Sync data loss | Critical | Version history first. Merge property tests. Experimental label. Never silently drop. |

## 8. Decisions needed from the maintainer

| # | Decision | Recommendation |
|---|---|---|
| D1 | Drop Qt5, Windows 7 and 32-bit from 2.0, served by a 1.x branch | **Decided: yes, with a longer-lived 1.x branch.** x86_32 has 246 downloads (≈ 10% of Windows, more than all of macOS), so commit to 1.x bug-fix releases for a stated period, e.g. 12 months after 2.0. **Android arm32 (≈ 7% of Android) is *not* dropped.** It is Qt 6, and the GPU canvas works there too. |
| D2 | Qt 6.12 LTS as the official baseline on all platforms | **Yes.** The Android hang is solved (§2) |
| D3 | Canvas Painter vs raw QRhi for ink | **Decided (Dec 2026): raw QRhi**, for the whole canvas ([03 §4](03_RENDERING.md#4-gpu-technology-choice)) |
| D4 | Widgets or Qt Quick for the new UI | **Decided (Dec 2026): Qt Quick**, measured on seven devices ([04 §4](04_UI_AND_PLATFORM.md#the-result)). Widgets are not GPU accelerated: a single one that repaints 30 times a second takes the canvas on the Acer from 50–60 to 17 fps. |
| D5 | Standard-widget style | **No longer needed**, because D4 is Qt Quick. The new UI draws its own controls from the design tokens. **No Fluent libraries.** |
| D6 | Design language | **Decided (Dec 2026), from running mockups: three styles, each where it belongs.** Material 3 on Android, WinUI 3 on Windows, Adwaita on Linux. Mac and iPad get an Apple-like style, made for beta1: calm, with thin lines, on every version of iPadOS and macOS. A style is a folder with values and icons, no code, so users can make their own ([04 §3](04_UI_AND_PLATFORM.md#styles)). Layout and behaviour are the same in all of them. This replaces the earlier plan of one Breeze-inspired look. |
| D7 | Sync scope for 2.0 | Format v4, version history, folder-sync merging, and WebDAV marked *Experimental*. No provider-specific OAuth APIs. |
| D8 | OCR model licensing | Ship only weights with redistributable licenses. No research-only datasets (e.g. IAM-OnDB) in shipped models. |
| D9 | Primary reference platform for performance gates and mockups | **An Android tablet**, then a Windows 2-in-1 |
| D10 | Android distribution beyond GitHub APKs | Consider F-Droid or IzzyOnDroid first (open source, no Play fees or policy churn), Play Store optionally later |
| D11 | A separate Android UI (QML, Kotlin/Compose or Flutter)? | **No: one UI for all platforms**, whichever toolkit D4 picks. Never Kotlin or Flutter. See [07 §10](07_PLATFORMS.md#10-should-the-android-ui-diverge-qml-kotlin-or-flutter). |
| D12 | What comes after alpha1 | **Decided: the notebook (alpha2), then the UI, then sync** (§3) |
| D13 | One window for everything | **Yes, on every platform** ([04 §6](04_UI_AND_PLATFORM.md#6-one-window)). System file pickers and share sheets stay native. |
| D14 | What replaces today's UI | **Decided (Dec 2026).** Mostly replacements, few removals: see the [list](09_UI_LIST.md). |
| D15 | Extensions | **Files and programs first, scripts later, native plugins never** ([08 §4](08_FEATURES.md#4-extensions-f10)) |
| D16 | App Store | **Not for 2.0.** It depends on licences, not on code ([07 §5](07_PLATFORMS.md#5-tier-3-ipados--4-correct-basics)). Ask Artifex and the contributors first. |
| D17 | Text | **One rich-text editor in the canvas**, instead of the Markdown editor, with formulas in LaTeX. Notes on annotations stay Markdown files ([08 §2](08_FEATURES.md#2-new-features)) |

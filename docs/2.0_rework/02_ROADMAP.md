# SpeedyNote 2.0 Roadmap

> Part of the [2.0 rework docs](README.md). This is the umbrella plan. Each workstream
> has its own document, and each sub-phase (R1, U2, S1, …) gets its own detailed
> `*_SUBPLAN.md` before implementation, following the existing `docs/private` convention.

---

## 1. What 2.0 is

**Where we are (Jan 2, 2027):** 2.0.0-alpha1 is out: the new canvas (workstream R). Safe notebooks
(alpha2), the foundations (alpha3) and the new UI (beta1) are done and **not published**: the
community group tests builds of beta1 for Windows and Android. **The next public release is 2.0.0**
(decided Dec 31, 2026). Handwriting recognition is done as well. What is left was confirmed on Jan 2, 2027 and is in §3: a few
small things, more room on a page, notes from Xournal++, and sync. Right after the release comes distribution.

2.0 is a **re-platforming of the canvas and the UI shell on top of the existing data
model**, not a rewrite. `Document`, `Page`, `VectorLayer`, the objects, MuPDF, the
OCR engines, the CLI and the test suites all carry over. What changes:

| Complaint | 2.0 answer | Workstream |
|---|---|---|
| Low frame rate on high-DPI / 120 Hz Android | GPU canvas (QRhi) with ink as retained GPU geometry, a tiled PDF pyramid, and vsync-paced gestures. The CPU renderer stays as a fallback. | [R: Rendering](03_RENDERING.md) |
| UI looks dated, especially on mobile | **A remake, not a reskin:** one window for the whole app, a design system (tokens, SVG icons, ThemeManager), new canvas chrome, adaptive layouts, and motion that runs on the GPU. **Built with Qt Quick** ([04 §4](04_UI_AND_PLATFORM.md#4-widgets-or-qt-quick)). | [U: UI & Platform](04_UI_AND_PLATFORM.md) |
| Handwriting recognition is only reliable in the squares of a grid, and worst on Linux | Find the lines and characters without help from the paper (2.0). An eval harness, preprocessing fixes, LM decoding, and model upgrades chosen by measurement. One portable engine of our own on every system (2.0). | [O: OCR](05_OCR.md) |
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
3. **Then what testers ask for, and sync in the UI (2.0.0).** The engine of
   sync was built earlier and is tested through the CLI.
4. **Fixes to existing features go where their code is being changed anyway.** Bugs that
   lose content don't wait.
5. **Platform hacks are replaced, not polished.** Most of them disappear with the single
   window and `PlatformServices`.

```
              alpha1 ✔        alpha2 ✔          alpha3 ✔           beta1 ✔          2.0.0          2.1+
              GPU canvas  →   Safe notebooks →  UI foundations  →  New UI       →   OCR ✔, sync →  Distribution,
                                                                                                   templates, later
 Render       R0–R6
 Notebook                     S0, S1, N1, N2    S2                                  S3a
 Features                     F1, F9 spec       F3, F7             F2, F4, F6, F8,  F13, F9a       F5, F9 more, F10
                                                                   F11
 Existing                     E1, E2            E4                 E3, E5, E6, E7
 UI                           U0, U0b ───────►  U1, U2             U7, U3, U4, U5
 Platform                                       PlatformServices,  U6 (A1, A3, A5,  A9a, W4a       A9b, I3, W4b, stores
                                                P1 touch, A2, A4   A8, A10, W1–W3,
                                                                   I1, I2)
 Sync                                           S3b (CLI only)                      S3b (GUI)
 OCR                                                                                O1–O6 ✔         more words
 Asked for                                                                          F8b, U8, #406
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
format, go with 2.0.0.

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

**Done (Dec 2026). A milestone, not a release.** Its notes go with 2.0.0, like those of alpha2. `speedynote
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

**Done (Dec 31, 2026). Not published:** the community group has builds for Windows and Android. They write notebooks in the
draft of format v4, so 2.0.0 must open those.

**The order was:** first everything the old UI can do, then what is new. **The old UI was deleted on December 30, 2026.**

- **U7**: one window. The launcher, settings and dialogs become pages and sheets inside it.
  This comes before U4, because it decides where everything else is placed.
- **U3, U4, U5**: standard controls, canvas chrome, adaptive layouts including upright
  phones and 8-inch tablets.
- **U6**: platform polish, led by Android.
- **F2** (one notebook in two views), **F4** (two panes, side by side or on top of each other), **F6** (shapes)
  and **F8** (the new text tool, with formulas).
- **Annotations** as cards next to their place, or pinned beside the page. There is no notes sidebar any more.
- **F11**: one notes folder, where new notebooks are from the start, with real folders and colour marks in the launcher.
  Sync in 2.0.0 builds on it.
- **E3, E5, E6, E7**: dark mode that only changes how a page is shown, finding your way on edgeless canvases, dropping
  images, drawing with a finger.

### 2.0.0: The release

**The order:** first what testers run into every day, then what changes the format, then sync, which builds on it. Each phase ends with something the group can try.

1. **What the group asked for, the small ones.**
   - **#406** by KevinElvis119: drag tabs on phones, lock the zoom, keep pages centred, hide the tab bar, the whole screen on Android.
     The setting for the orientation of the screen waits for a test on a tablet with Android 16.
   - **F8b, formulas as people know them from LaTeX** (built 2026-12-31; [08 §2](08_FEATURES.md#2-new-features)): `$…$` in the line, `$$…$$` always on
     a line of its own and centred, also when it is typed over several lines. Tall formulas no longer run into the next line.
   - **U8, a style for Plasma** (built 2026-12-31; [04 §3](04_UI_AND_PLATFORM.md#styles)), chosen by itself there.
2. **OCR that needs no grid**, built in January 2027 ([what it reached and what not](05_OCR.md#5-how-well-it-reads), [05 §3](05_OCR.md#3-what-20-does-reading-without-a-grid)): **O1** in a small form (what is
   right is measured, not guessed), then **O6** (finding lines and characters from the strokes), **O5** (one engine of our own on every system, the default
   wherever it reads better than the system's), then what of **O2** the numbers ask for. Most complaints come from Linux and Android.
   Decided on 2026-12-31: handwritten math is part of it, and recognized text no longer lies in boxes on the page; the ink itself can be selected, copied,
   corrected, tidied up and turned into text. O3 (lists of words) and O4 (a large model that can be fetched) came into 2.0.0 as well.
   With it came **fonts and styles of one's own**: a button under Settings, Appearance, takes font files, styles and ZIP files with them, also on Android and iPad.
3. **Small things.**
   - **Opening `.snbx` from a file manager** (**A9a**, **W4a**): Windows and Linux only know PDFs so far, and Android still looks for `.snb`. The
     iPad has it.
   - The **orientation of the screen** as a setting, tried on a tablet with Android 16. If it misbehaves there, it stays out.
   - **Text boxes in Chinese in exported PDFs** can't be searched or copied on some systems.
   - Check with the new code: PDFs that were rotated in another program (#384), a resize cursor that stays (#376).
4. **Wishes of the community.**
   - **F13, more room on a page** ([08 §2](08_FEATURES.md#2-new-features)): empty space beside a PDF page for notes, to the right or the left. Before
     the release, because it needs a field in format v4, and v4 becomes final with 2.0.0.
   - **F9a, notes from Xournal++** ([08 §2](08_FEATURES.md#2-new-features)): open a `.xopp` in the app, or many at once with `speedynote import`.
5. **Sync in the app**: **S3a** (conflict files of Syncthing, Dropbox and others, merged by the app itself) and the GUI of **S3b**: WebDAV
   with automatic sync, labelled *Experimental*. It is a setting of a notes folder (F11).
6. **Release.** Format v4 becomes final. Review, all suites on all devices, pen lag measured again. Translations of what is new, docs,
   screenshots, README, and one set of notes for everything since 1.6.3. A **release candidate for the group**, then 2.0.0 on GitHub,
   Flathub and HarmonyOS.

**Not in 2.0.0** (confirmed on Jan 2, 2027): page templates, a notes folder anywhere on Android (#394) or in place on the iPad, the jump list on
Windows. Won't be done: a pressure curve, actions for the pen's buttons, a 1.6.4, `.deb` packages, ink that imitates somebody's handwriting,
a reading model of our own.

### Right after 2.0.0: distribution

Decided on Jan 2, 2027: this comes before new features. Each step has a small plan of its own.

| ID | What | What is known |
|---|---|---|
| G1 | **speedynote.org**, made anew | The first thing people see, and every store links to it |
| G2 | **Flathub**: pass all quality checks | They are optional, but decide whether Flathub shows an app on its front page ([guidelines](https://docs.flathub.org/docs/for-app-authors/metainfo-guidelines/quality-guidelines)). They look at icon, summary, screenshots and colours. |
| G3 | **Android: verified developer** | Google wants the developer of *every* app to be registered, also outside the Play Store. It began in four countries in September 2026, and the rest of the world is planned for 2027. Without it, the APKs from GitHub become hard to install. |
| G4 | **F-Droid**, IzzyOnDroid | F-Droid builds from source ([policy](https://f-droid.org/en/docs/Inclusion_Policy/)), so Qt, MuPDF and the models have to fit its rules. IzzyOnDroid takes finished APKs; to check: how large they may be. |
| G5 | **APT server for iPadOS, and iPhones** | The layout for phones is there. The app is still marked as iPad only, and was never tried on an iPhone. |
| G6 | **Play Store** | New personal accounts need 12 testers for 14 days before an app may be published ([Google](https://support.google.com/googleplay/android-developer/answer/14151465)). GPL and AGPL are no obstacle there, as far as we know. |
| G7 | **AppGallery (HarmonyOS)** | To find out: what a single developer needs, and whether China asks for more than other countries |
| G8 | **App Store** | It depends on licences (D16): Artifex for MuPDF, and every contributor for GPL v3 |

**Waiting times, not work, decide the order:** the answer from Artifex (G8), the registration with Google (G3) and the 14 days (G6) can begin
before anything is built.

### 2.1 and later

- **F5a**: page templates as files, and then **F5b**: template fields with OCR, and the template editor.
- **A9b**, **I3**: a notes folder anywhere on Android (#394) and in place on the iPad. Notebooks are folders of many small files, and Android
  gives access to other folders only through a slower interface: measure first. Until then, sync with WebDAV. **W4b**: the jump list on Windows.
- **F9**: converters from more apps. **F10**: scripts.
- Opacity and lock of layers: both are in the file and are drawn, but had no switch in the old UI either.
- **F12**: things beside the page. More than two panes (F4).
- Preview of the back gesture on Android 13 and newer. Qt has nothing for it yet.
- OCR: lists of words for more languages, the NPU of smaller Snapdragons, tidying up while writing.
- HarmonyOS on official Qt, sync in the background, pen prediction (**A7**).

### OCR
**Built in January 2027**, all of it, O3 and O4 too. The engines of Windows, Apple and Google are gone: on the same pages ours makes fewer mistakes ([05 §5](05_OCR.md#5-how-well-it-reads)).

Issue #380 (OCR does nothing in the Flatpak): the Flatpak read and found the text, but nobody was told. The new UI says what was found and
shows it.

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
| OCR preprocessing (O2) | Done: lines are drawn for the engine in a new way | 2.0.0 |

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
6. OCR without a grid makes no more mistakes on the O1 set than with one today, in Chinese and
   in English, on Windows, Android and Linux. Reached in January 2027: one engine on every system ([05 §5](05_OCR.md#5-how-well-it-reads)).
7. Killing the app at any moment, also in the middle of a save, loses at most the last
   few seconds and never the notebook.
8. No separate top-level windows on Android and iPadOS.
9. What is on the page is in the exported PDF.
10. Sync: no data lost in the tests with several devices and real servers. The week of real use on two devices isn't required for
   2.0.0 (decided Jan 2, 2027). The label *Experimental* stays in 2.0.0.

## 6. Cut lines, if time runs short

In order of what to cut first:
1. **F9a** (notes from Xournal++) can come in a 2.0.1, it changes nothing in the format.
2. **F13** (more room on a page): its field stays in format v4 and is drawn, the button comes later.
3. **S3b's GUI moves to 2.1.** 2.0 still ships format v4, version history, folder-sync
   merging and `speedynote sync`.
4. **Tier-3 platform polish** (iPadOS, macOS, Linux, HarmonyOS items in 07) moves to 2.x.
   **Android tier-1 items are not cut.**

Never cut: S0, S1, N2 and F1 (no lost notes), E1, the single window, the CPU fallback,
format migration tests, or the version history that has to ship with any sync.

**New ideas go on the 2.1 list by default.** Adding one to 2.0 means taking one out. *Dec 31, 2026:* O1 and O6 came in, so
F5a was the first to go. *Jan 2, 2027:* F5a, A9b, I3 and W4b went out, F13 and F9a came in.

## 7. Top risks

| Risk | Impact | Mitigation |
|---|---|---|
| **The scope grows faster than it is finished.** 2.0 now has a canvas, a format, a UI remake, sync and new features. | High | Every release stands on its own and is useful. Cut lines and the 2.1 list (§6). |
| Format v4 damages notebooks or strands users on one version | Critical | The first change keeps a v3 copy. Old versions cannot open v4 at all. Migration and kill-during-save tests before alpha2. |
| The UI remake drops something people rely on | Medium | The [list](09_UI_LIST.md) covers every part of today's UI. The maintainer signs it off and uses only the new UI before the old one is deleted. The community group tries it before 2.0.0. |
| `qrhi.h` is semi-public (no compatibility guarantee between Qt minor versions) | Medium | Isolate it behind `GpuCanvasRenderer`. Pin the Qt version per release. |
| Android Qt GL bugs (6.10 and 6.11 aborted at startup; solved in R3.3) | Medium | Try the Vulkan back-end if new ones appear. Keep the CPU fallback and Android on its own Qt pin if needed. |
| New chrome over the canvas brings back repaint bugs (black bars on Android and iPadOS) | Medium | Known cause and rule: next to a GPU canvas, at least one widget in the window stays non-opaque. Test on real devices early in U7. |
| One maintainer, six platforms | High | Phase gates. Cut lines (§6). Keep the 1.x branch narrow (serious fixes only). |
| Qt Quick makes the pen slower or needs too much memory on small devices | High | Measured in U0b on seven devices: pen lag is no worse than alpha2, memory is within the limits. Both are checked again when the real UI is built. |
| **OCR stays unreliable without a grid** however well lines are found, because the engine itself misreads | Medium | O1 separates the two: lines given by hand against lines found. The numbers are there now ([05 §5](05_OCR.md#5-how-well-it-reads)). What is left: hasty and joined writing, and that few people's pages were measured. |
| Nobody outside the group has tried anything since alpha1 when 2.0.0 comes out | High | A release candidate first. Every notebook of the group must open. The v3 copy stays for 30 days or longer. |
| Sync data loss | Critical | Version history first. Merge property tests. Experimental label. Never silently drop. |

## 8. Decisions needed from the maintainer

| # | Decision | Recommendation |
|---|---|---|
| D1 | Drop Qt5, Windows 7 and 32-bit from 2.0, served by a 1.x branch | **Decided: yes, with a longer-lived 1.x branch.** x86_32 has 246 downloads (≈ 10% of Windows, more than all of macOS), so commit to 1.x bug-fix releases for a stated period, e.g. 12 months after 2.0. **Android arm32 (≈ 7% of Android) is *not* dropped.** It is Qt 6, and the GPU canvas works there too. |
| D2 | Qt 6.12 LTS as the official baseline on all platforms | **Yes.** The Android hang is solved (§2) |
| D3 | Canvas Painter vs raw QRhi for ink | **Decided (Dec 2026): raw QRhi**, for the whole canvas ([03 §4](03_RENDERING.md#4-gpu-technology-choice)) |
| D4 | Widgets or Qt Quick for the new UI | **Decided (Dec 2026): Qt Quick**, measured on seven devices ([04 §4](04_UI_AND_PLATFORM.md#the-result)). Widgets are not GPU accelerated: a single one that repaints 30 times a second takes the canvas on the Acer from 50–60 to 17 fps. |
| D5 | Standard-widget style | **No longer needed**, because D4 is Qt Quick. The new UI draws its own controls from the design tokens. **No Fluent libraries.** |
| D6 | Design language | **Decided (Dec 2026), from running mockups: three styles, each where it belongs.** Material 3 on Android, WinUI 3 on Windows, Adwaita on Linux (on Plasma its own style from 2.0.0 on, U8). Mac and iPad get an Apple-like style, made for beta1: calm, with thin lines, on every version of iPadOS and macOS. A style is a folder with values and icons, no code, so users can make their own ([04 §3](04_UI_AND_PLATFORM.md#styles)). Layout and behaviour are the same in all of them. This replaces the earlier plan of one Breeze-inspired look. |
| D7 | Sync scope for 2.0 | Format v4, version history, folder-sync merging, and WebDAV marked *Experimental*. No provider-specific OAuth APIs. |
| D8 | OCR model licensing | Ship only weights with redistributable licenses. No research-only datasets (e.g. IAM-OnDB) in shipped models. |
| D9 | Primary reference platform for performance gates and mockups | **An Android tablet**, then a Windows 2-in-1 |
| D10 | Distribution beyond GitHub and Flathub | **Decided (Jan 2, 2027): right after 2.0.0, before new features.** The list is in §3 |
| D11 | A separate Android UI (QML, Kotlin/Compose or Flutter)? | **No: one UI for all platforms**, whichever toolkit D4 picks. Never Kotlin or Flutter. See [07 §10](07_PLATFORMS.md#10-should-the-android-ui-diverge-qml-kotlin-or-flutter). |
| D12 | What comes after alpha1 | **Decided: the notebook (alpha2), then the UI, then sync** (§3) |
| D13 | One window for everything | **Yes, on every platform** ([04 §6](04_UI_AND_PLATFORM.md#6-one-window)). System file pickers and share sheets stay native. |
| D14 | What replaces today's UI | **Decided (Dec 2026).** Mostly replacements, few removals: see the [list](09_UI_LIST.md). |
| D15 | Extensions | **Files and programs first, scripts later, native plugins never** ([08 §4](08_FEATURES.md#4-extensions-f10)) |
| D16 | App Store | **Not for 2.0.** It depends on licences, not on code ([07 §5](07_PLATFORMS.md#5-tier-3-ipados--4-correct-basics)). Ask Artifex and the contributors first. |
| D17 | Text | **One rich-text editor in the canvas**, instead of the Markdown editor, with formulas in LaTeX. Notes on annotations stay Markdown files ([08 §2](08_FEATURES.md#2-new-features)) |
| D18 | Is there a public beta? | **Decided (Dec 31, 2026): no.** Builds go to the community group, and 2.0.0 is the next public release. |

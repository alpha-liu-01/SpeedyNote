# Workstream U: UI 2.0 (design system, styling, adaptive layout, platform polish)

> Part of the [2.0 rework docs](README.md). The current state is in
> [01_OVERVIEW.md §5](01_OVERVIEW.md#5-ui-layer-the-root-of-complaint-2).

---

## 1. Diagnosis: why it looks dated

1. **There is no design system.** Colours, radii and spacing are scattered across
   about 209 inline `setStyleSheet` calls, 8 QSS files, `ThemeColors.h`, and roughly
   69 hand-driven `setDarkMode()` methods. Every widget was styled separately, and
   that shows.
2. **The chrome is custom-painted.** The toolbar, subtoolbars, action bars, launcher
   cards and layer rows look the way they do because of our own `paintEvent` code.
   **A style library will not change these.** They need a redesign.
3. **Raster icons.** The PNG + `_reversed.png` pairs are blurry at fractional DPR and
   can't take an accent colour.
4. **Desktop idioms on mobile.** Dialogs are maximized windows, there are no bottom
   sheets, no safe-area or insets handling, mixed touch-target sizes, and about 156
   `#ifdef`s in place of an adaptive layout.

So the fix is about **80% design system and redesign, and 20% library choice**.

## 2. Third-party appearance libraries: survey and verdict

| Library | Kind | License / Qt | Platforms | Look | Verdict |
|---|---|---|---|---|---|
| **[Qlementine](https://github.com/oclero/qlementine)** | A **QStyle** (drop-in, also available as a style plugin) plus a few extra widgets such as `Switch` | MIT, **Qt ≥ 6.8** | Windows, macOS, Linux (desktop) | Clean, neutral, flat, rounded. Close to modern macOS or Figma, and not tied to any vendor. | **Evaluate (recommended candidate)** for the *standard* widgets: dialogs, settings, menus, lists. It is a QStyle, so existing widgets change without rewrites, and it is low-risk to drop. It does not target touch, so mobile density comes from our own tokens. |
| **[ElaWidgetTools](https://github.com/Liniyous/ElaWidgetTools)** | A widget **replacement** set (`ElaWindow`, `ElaPushButton`, …) | MIT, Qt 5.12+ / 6 | Windows, Linux | Windows 11 Fluent (WinUI 3) | **Avoid.** You would have to rewrite widgets onto its classes. It makes everything look like Windows 11, including on iPad and macOS. It has no mobile support, and its README says it **does not accept PRs**. |
| **[Fluent-Qt](https://github.com/calvinhxx/Fluent-Qt)** | Fluent component library for Widgets | Qt 5.15+ / 6.2+ | Windows, macOS, Linux | Fluent / WinUI | **Avoid for now.** It is new, has a small community, and has the same "Windows look everywhere" problem. |
| **[FluentUI (zhuzichu520)](https://github.com/zhuzichu520/FluentUI)** | QML component library | Qt 6 (Qt 5 branch) | Desktop-focused | Fluent | **Avoid.** It is QML, and the README now steers users to the paid "FluentUI Pro", which is not a good long-term bet. |
| **Kirigami (KDE)** | QML convergent framework | LGPL, KF6 | Linux, Android (via KDE Craft), Windows; iOS is weak | Plasma / Breeze, the look you originally wanted | **Not for 2.0.** It is the best fit for "KDE-like and convergent", but it requires a QML shell and KF6 dependencies on six platforms, and iOS and HarmonyOS are unproven. Borrow its *design language*, not the framework. |
| **Qt Quick Controls styles** (Material, Universal, FluentWinUI3, iOS, macOS) | Built-in QML styles | Qt 6 | All | Platform-ish | Only relevant if parts of the UI move to QML (see §4). |
| **Qt Labs StyleKit** (`QStyleKitStyle`, Qt 6.12) | One QML style description that styles **both Widgets and Qt Quick** | Commercial / LGPLv3, **Labs (unstable)** | All | Whatever you define | **Watch.** It is exactly the hybrid-app story, but it is a tech preview with incomplete widget coverage. Revisit for 2.x. |
| **Breeze QStyle** (KDE) | QStyle | LGPL | Linux desktop | Plasma | Not portable to the other five platforms. Use the system style when running *inside* Plasma, if you like. |
| PyQt-Fluent-Widgets | Python | GPL / commercial | | | Not applicable (Python; the C++ port is commercial). |

### Recommendation
1. **Build an in-house design system** (§3). This is required whatever library you
   pick, because the custom chrome needs it.
2. **Spike Qlementine** for standard widgets on desktop. It ships a Qt style plugin
   (key `qlementine`), so you can **preview it on today's build with
   `-style qlementine`** once the plugin is installed, before writing any code. Inline
   QSS will override parts of it; that is expected and is removed in U2.
3. If Qlementine doesn't fit, write a **`SpeedyNoteStyle : QProxyStyle`** on top of
   Fusion, driven by the same tokens. It is more work but gives total control, and
   it is what Qlementine does internally anyway.
4. **Do not adopt a Fluent library.** A note app on six platforms should not look like
   Windows 11 on an iPad.

## 3. The design system

**ThemeManager** is the extraction already proposed in `docs/private/MAINWINDOW_ANALYSIS.md`:

- **Tokens:** colour roles (surface levels, on-surface, accent, accent container,
  outline, danger), radii, spacing on a 4/8 px grid, typography scale, elevation and
  shadow, motion durations, and **density** (`Compact` for pointer, `Touch` with a
  44–48 px minimum target).
- **Sources:** light and dark palettes. Use the system accent where available
  (Windows accent, macOS accent, Android 12+ Material You dynamic colour,
  KDE colour scheme), with the user override that `setCustomAccentColor` has today.
- **Outputs:** a `QPalette`, values for the QStyle, and a `Theme` object that
  custom-painted widgets read in `paintEvent`. **No widget calls `setStyleSheet`.**
- **Live switching:** react to `QStyleHints::colorSchemeChanged` (Qt 6.5+). This
  replaces the per-platform JNI, ObjC and palette-lightness dark-mode probes in
  `MainWindow::isDarkMode()`, and removes the duplicated palette code in `Main.cpp`.

**Icons:** a single monochrome **SVG** set, tinted at runtime through a small
`QIconEngine` that paints with the current token colour. This retires all 78 PNG
pairs and the string-based `_reversed` selection. Candidate sets: Breeze icons
(LGPL; fits the KDE look), Lucide (ISC), Phosphor (MIT), Material Symbols (Apache-2.0).
Keep stylus-specific glyphs (pen, marker, highlighter, lasso) as custom SVGs.

**Design direction**, proposed for a design subplan with mockups first:
- **Content-first.** The canvas is the app. Chrome floats over it as rounded, slightly
  elevated surfaces (a tool "pill"), not as a full-width toolbar strip. It should
  collapse to a minimal pen tray when you are writing.
- **Plasma or Breeze restraint**: neutral greys, one accent, generous spacing,
  little decoration. Plus **iPad note-app conventions** users already know: a
  tool tray, a colour row, a thickness row, and a page-strip sidebar.
- **Uniform chrome, native edges.** The canvas toolbars look the same everywhere.
  Menus, file pickers, share sheets, title bars and system dialogs are native per
  platform.

## 4. Should parts of the UI move to QML?

**Recommendation: no QML migration in 2.0.** Stay on Widgets, plus the
QRhi or Canvas Painter canvas.

| Concern | Assessment |
|---|---|
| **RAM** | Qt Quick adds a fixed overhead: the QML engine, scene graph and Quick Controls. It is typically tens of MB of RSS, so measure it if you reconsider. That matters less than it sounds, because **SpeedyNote's real RAM hogs are pixmap caches** (about 14 MB per layer per page on a DPR-2 screen), and 2.0 removes those. Memory is not the deciding factor. |
| **Mixing Widgets and Quick** | `QQuickWidget` renders offscreen and is composited; `createWindowContainer` has z-order, focus and IME quirks, which are worst on Android and iOS. A *piecemeal* migration inside MainWindow gives you the worst of both. |
| **Maintenance** | One maintainer and six platforms. Two UI toolkits means two styling systems, two sets of platform bugs and two testing stories. |
| **Benefit** | Smooth animations and mobile idioms. Widgets can do most of this with `QPropertyAnimation` and good design, especially once the canvas is on the GPU. |

**Where QML could make sense later (2.x):** the **Launcher**. It is already a
separate top-level window with clean models (`StarredModel`, `TimelineModel`,
`SearchModel`), and it is the most "mobile app"-feeling screen. It is self-contained
enough to rebuild in QML without touching MainWindow, once StyleKit or Quick Controls
can share the design tokens. Treat it as an experiment with a RAM and startup
measurement gate, not as a plan. The broader question, whether the whole *mobile*
UI should become QML (or Kotlin, or Flutter), is analysed in
[07_PLATFORMS.md §10](07_PLATFORMS.md#10-should-the-android-ui-diverge-qml-kotlin-or-flutter).

## 5. Adaptive layout (replacing `#ifdef Q_OS_ANDROID`)

Add a runtime **`FormFactor`** service:
- **Width class:** Compact (< 600 dp), Medium (600–840) or Expanded (> 840), following
  Android's window size classes.
- **Input mode:** Touch or Pointer, from the last primary input with hysteresis. This
  sets the token density.
- **Insets:** the safe area or system bars, from `QWindow::safeAreaMargins()` (Qt 6.9+).

Layouts subscribe to it. For example: Compact uses a bottom tool tray, a page strip in
a bottom sheet, and settings as a full-screen pushed page. Expanded uses a floating
tool pill, docked sidebars and dialogs as sheets. Platform `#ifdef`s remain only for
genuinely platform-specific APIs.

## 6. Platform polish backlog

This has moved to its own workstream, **[07_PLATFORMS.md](07_PLATFORMS.md)**. It is
prioritized by real usage (Android ≈ 52%, Windows ≈ 27%, Linux ≈ 15% of monthly downloads) and
defines the `PlatformServices` interface that keeps platform code at the edges.

## 7. Coupling work that UI 2.0 depends on

The redesign is much cheaper once **MainWindow stops being the mediator**:
- An **`AppState` / `ToolState` model** (a QObject with properties and signals) for the
  current tool, colours, thickness presets, eraser mode and object-insert mode.
  Toolbars bind to it; viewports read it. This removes most of the 186
  `currentViewport()` calls and the per-tab re-wiring in `connectPerViewportSignals`.
  Presets persist in one place, instead of each subtoolbar touching QSettings.
- **ControlPanelDialog** is split into per-section pages that bind to a `Settings`
  model, not to `mainWindowRef`.

## 8. Sub-phases

| ID | Sub-phase | Size | Exit criteria |
|---|---|---|---|
| U0 | **Design direction.** Mockups of the canvas chrome (Compact and Expanded), launcher and settings, in light and dark. Choose an icon set. | M | Mockups approved. Tokens drafted. |
| U1 | **AppState / ToolState model** and Settings model (§7). No visual change. | L | MainWindow's `currentViewport()` calls are reduced by at least 70%. Tests pass. |
| U2 | **ThemeManager, tokens and SVG icon engine.** Remove all inline `setStyleSheet` calls and the `_reversed` PNGs. Live theme switching. | L | `grep setStyleSheet source/` returns zero (or only documented exceptions). |
| U3 | **Standard-widget style:** the Qlementine spike, then adopt it or write `SpeedyNoteStyle`. | M | Dialogs and settings restyled on desktop. |
| U4 | **Canvas chrome redesign**: tool pill, subtoolbars, action bars, page and layer panels. | XL | Matches mockups on all six platforms. |
| U5 | **FormFactor and adaptive layouts**: bottom sheets, insets, density. | L | No `MobileDialogFilter`. Every touch target is at least 44 px in Touch mode. |
| U6 | **Platform polish**: the Phase 3 items from [07_PLATFORMS.md §8](07_PLATFORMS.md#8-ordering), led by Android. | L | Per-platform checklists in 07. |

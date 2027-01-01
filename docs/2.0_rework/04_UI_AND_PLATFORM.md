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

> Only matters if the new UI is built with Widgets, which is open again (§4).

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
pairs and the string-based `_reversed` selection. Each style has its own set ([below](#styles)).
Keep stylus-specific glyphs (pen, marker, highlighter, lasso) as custom SVGs.

### Styles

**Decided (Dec 2026):** the app comes with Material 3, WinUI 3, Adwaita and, since December 31, Plasma, and starts with the one that belongs to the
platform. Every style works on every platform, except the Apple-like one for Mac and iPad (beta1): its icons are SF Symbols, which come
from the system while the app runs. Apple allows them only in apps for its own systems, so none are in the repository.

- **A style is data, not code:** a folder with one JSON file (colours for light and dark, corners, shadows, font, a few choices such as
  how a tab looks) and SVG icons. The UI reads tokens only and doesn't know which style is on.
- **Strong contrast** (a contrast theme on Windows, "increase contrast" elsewhere): the colours of the system replace those of any style.
- **Users can make their own.** What a style leaves out comes from the one it is based on, so changing one colour takes a few lines.
- **A style can't break the app:** values are limited to sensible ranges, the smallest tap target is fixed, and layout and behaviour are not
  part of it. A style's SVG files must not be able to load other files.
- **Fonts by size and weight:** Windows 11 has families of its own for semibold and for large text. Asked for weight 600,
  "Segoe UI Variable Text" gives full bold in Qt, so a style can name them. WinUI uses semibold for headings only.
- **Icons:** Material Symbols, Fluent UI System Icons and GNOME's, plus our own for pens. Not Lucide or Phosphor. Breeze only in the
  style for Plasma.
- **A style for Plasma (U8, 2.0.0).** Adwaita looks out of place on Plasma, the community says. Breeze's corners, thin outlines, spacing and
  tabs, with the colours of the user's own colour scheme, light and dark. It is chosen by itself on Plasma, also on Plasma Mobile;
  Adwaita stays for GNOME and the others. **Built on December 31, 2026**, with Breeze's icons (LGPL), which the maintainer chose over
  Adwaita's in running mockups. Colours and font come from the desktop portal, so also in the Flatpak, and change while the app runs.
  Where a scheme's own text would be too faint, it gets darker or lighter until it can be read.

**Design direction**, proposed for a design subplan with mockups first:
- **Content-first.** The canvas is the app. Chrome floats over it as rounded, slightly
  elevated surfaces (a tool "pill"), not as a full-width toolbar strip. It should
  collapse to a minimal pen tray when you are writing.
- **Restraint**: neutral greys, one accent, generous spacing,
  little decoration. Plus **iPad note-app conventions** users already know: a
  tool tray, a colour row, a thickness row, and a page-strip sidebar.
- **Uniform chrome, native edges.** The canvas toolbars look the same everywhere.
  Menus, file pickers, share sheets, title bars and system dialogs are native per
  platform.

## 4. Widgets or Qt Quick?

**Decided (Dec 2026): Qt Quick for the whole UI**, after measuring ([the result](#the-result)).
The first version of this plan said "stay on Widgets", assuming that they are fast enough for animations once the
canvas is on the GPU. Our own measurements say otherwise.

### What we know

**Widgets are not GPU accelerated.** Qt paints them on the CPU into one image of the window
and hands that to the screen. The GPU canvas doesn't change that; it only no longer takes
part in it.

| Measured on the Acer tablet (2048 × 1536, Mali-T860) | Shown fps |
|---|---|
| CPU canvas, whatever is on the page | 19–20 |
| GPU canvas, nothing on top | 50–60 |
| GPU canvas, with the F10 display on top as an ordinary widget (repaints 30 times a second) | 17 |
| The same, with the display drawn by the canvas instead | 45–57 |

- **The bottleneck is handing over the window** (about 12 MB per frame here), not painting. So
  faster painting code doesn't help, and a large animated or scrolling widget can be
  expected to run like the CPU canvas.
- **What stands still costs nothing.** Toolbars and dialogs at rest are fine as widgets.
- **Moving, fading and scrolling is the problem**: sheets, sidebars, page transitions, the
  launcher's list. That is what makes an app feel modern, and what a tablet UI needs.

### The two ways

| | **A. Widgets, moved by our own GPU code** | **B. Qt Quick for the whole UI, canvas underneath** |
|---|---|---|
| How | `CanvasWidgets` already draws pictures of widgets on Wayland and Android. Extend it to all platforms and to the launcher, and move, fade and scroll the pictures. | Qt Quick draws everything with the GPU. Our canvas draws first in the same pass; Qt has a documented hook for that (`beforeRenderPassRecording`). |
| Motion | Fast while the content stays the same. Taking a new picture costs 3–10 ms on the Acer. | Fast, including lists and changing content |
| Lists, flicking, transitions, sheets | We build all of it | Included |
| Text input on Android | The weak point of Widgets | Better, but not proven for us |
| Canvas | As now: a surface of its own on Wayland and Android, a `QRhiWidget` elsewhere | One way on all platforms, and no second copy of the window. No more black bars from Qt's repaint handling of mixed windows. |
| Pen input and pacing | Built and measured | **Has to be connected again and measured.** This is the biggest risk. |
| Without a usable GPU | The CPU canvas works as now | Qt Quick has a software renderer. Whether that is good enough is open. |
| Memory, start-up, APK size | As now | More. How much is to be measured, on the N4000 and the Galaxy Note. |
| Existing UI code (about 30k lines, plus MainWindow) | Partly reusable | Rewritten. The models, and everything below the UI, stay. |

**Not an option:** Widgets and Qt Quick mixed in one window (`QQuickWidget` draws into a
texture that goes through the slow path again), or Qt Quick on mobile only (two UIs to
maintain).

**Expectation: B.** The UI is being remade anyway, so B's main cost, rewriting it, is mostly
paid already, and A means writing a small Qt Quick ourselves. But expectations were wrong here
before, so it gets a gate like the one for the GPU canvas (R3).

### U0b: the gate

The same three screens, built both ways, with the real canvas and a real notebook:
1. The launcher with 500 notebooks, flicked.
2. A sheet that slides over the canvas and is dragged, while the page still glides.
3. A tool tray that opens, next to a pen that is writing.

| Measured | B passes if |
|---|---|
| Shown fps in 1 and 2 | At least 50 on the Acer, 60 on the N4000 |
| Pen and pan lag on the canvas | No worse than alpha1, on every device. **This one is not negotiable.** |
| Memory and cold start | Recorded for both; the maintainer decides what is acceptable |
| Size of the APK | The same |
| Galaxy Note 8.0 (OpenGL ES 2, 32-bit) and software rendering | Works and is usable |
| Text box with a Chinese keyboard on Android | Works |

**Devices:** Acer (Linux and Android), N4000, W737, Galaxy Note 8.0, the iPad.

**It doesn't hold up alpha2**, which has nothing to do with the UI. U1's models are needed
either way. U2 and U3 depend on it: with B there is no point in cleaning up the stylesheets of
widgets that go.

### The result

Qt Quick passed on seven devices: N4000, W737, Galaxy Note 8.0, Galaxy Tab S6 Lite, Acer (Linux),
MacBook Pro and iPad 6.

| | Result |
|---|---|
| The three screens | Acer 58–59 fps shown, N4000 60. The others paint at 93–120 fps; the iPad at the 60 of its screen. |
| Lag, where it could be measured | No worse than alpha2 |
| Memory | 9–25 MB more |
| Android app | 14–19 MB larger |
| Start | 0.1–0.45 s longer. The Galaxy Note is close to the limit of 0.5 s. |
| Chinese keyboard on Android, no usable GPU | Both work |

- **Lag is only this good because we decide when a frame is painted**, not Qt. That has to stay so in the
  real UI.
- **Only B was built.** Its limits are absolute, and nothing suggested that widgets could reach these numbers.
- **Not tested:** Android on the Acer, and X11 without Wayland.
- **The real canvas has a Qt Quick host since alpha3** and passed the same limits again, also with several
  canvases in one window (pictures and input; their speed side by side is not measured). The
  exception: the very first start on the Acer takes 1.8 s, as the driver compiles the shaders once.

## 5. Adaptive layout (replacing `#ifdef Q_OS_ANDROID`)

Add a runtime **`FormFactor`** service:
- **Width class:** Compact (< 600 dp), Medium (600–840) or Expanded (> 840), following
  Android's window size classes.
- **Input mode:** Touch or Pointer, from the last primary input with hysteresis. This
  sets the token density.
- **Insets:** the safe area or system bars, from `QWindow::safeAreaMargins()` (Qt 6.9+).

Layouts subscribe to it. For example: Compact (upright phones, and 8-inch tablets
held upright) uses a bottom tool tray, a page strip in a bottom sheet, one pane, and
settings as a full-screen pushed page. Expanded uses a floating
tool pill, docked sidebars and dialogs as sheets. Platform `#ifdef`s remain only for
genuinely platform-specific APIs.

## 6. One window

The app has two main windows today (`Launcher` and `MainWindow`, which find each other by
walking all top-level widgets), about a dozen dialog classes, and about 130 message boxes. On
desktops that is untidy. On Android and HarmonyOS each extra window is a risk: some makers'
systems place, resize or hide it wrongly, and opening one can send the app to the background.

**The target:**
- **One top-level window** with a stack of pages: Launcher, Notebook, Settings.
- **Dialogs are sheets inside it**, drawn by one host. It gives them all the same look,
  Back button, keyboard avoidance and safe areas.
- **No nested event loops.** `exec()` and `QMessageBox::question()` stop the code until the
  user answers; sheets call back instead. There are about 35 `exec()` calls and most of the
  130 message boxes to change, so this is the bulk of the work. It can be done one dialog at
  a time, before the new look.
- **Stays native:** file pickers, share sheets, the macOS menu bar.
- **Desktops may open more windows**, for two notebooks on two screens. Each is a full
  window of the same kind, never a dialog.

**Known trap** (with widgets, so gone since beta1): next to a GPU canvas inside the window (`QRhiWidget`), Qt clears opaque
widgets without redrawing them, which gave the black bars on Android and iPadOS. At least one
widget in the window must stay non-opaque.

Platform polish has its own document, [07_PLATFORMS.md](07_PLATFORMS.md).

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
| U0b | **Widgets or Qt Quick**: the gate in §4 | M | **Done: Qt Quick.** |
| U0 | **Design direction.** First the [list of today's UI](09_UI_LIST.md), each part marked keep, change, replace or drop. Then mockups of the canvas chrome (Compact and Expanded), launcher and settings, in light and dark. Choose an icon set. | M | List and mockups approved. Tokens drafted. |
| U1 | **AppState / ToolState model** and Settings model (§7). No visual change. | L | MainWindow's `currentViewport()` calls are reduced by at least 70%. Tests pass. |
| U2 | **ThemeManager, tokens and SVG icon engine.** With Widgets (§4): remove all inline `setStyleSheet` calls and the `_reversed` PNGs. Live theme switching. | L | `grep setStyleSheet source/` returns zero (or only documented exceptions). |
| U7 | **One window** (§6): shell with pages, sheet host, dialogs moved into it. Comes **before U4**. | L–XL | No separate top-level windows on mobile. No `exec()` outside native pickers. |
| U3 | **Standard-widget style** (only with Widgets, §4)**:** the Qlementine spike, then adopt it or write `SpeedyNoteStyle`. | M | Dialogs and settings restyled on desktop. |
| U4 | **Canvas chrome redesign**: tool pill, subtoolbars, action bars, page and layer panels. | XL | Matches mockups on all six platforms. |
| U5 | **FormFactor and adaptive layouts**: bottom sheets, insets, density. | L | No `MobileDialogFilter`. Every touch target is at least 44 px in Touch mode. |
| U8 | **A style for Plasma** (§3). | S | The maintainer has chosen between two mockups on a real Plasma desktop. |
| U6 | **Platform polish**: the beta1 items from [07_PLATFORMS.md §8](07_PLATFORMS.md#8-ordering), led by Android. | L | Per-platform checklists in 07. |

# Workstream P: Platform Priorities and Platform-Specific Polish

> Part of the [2.0 rework docs](README.md). This replaces the short backlog that used
> to be in [04_UI_AND_PLATFORM.md](04_UI_AND_PLATFORM.md).
> Shared UI work (design system, adaptive layout) stays in workstream U. This document
> covers **what each platform needs beyond that, and in what order**.

---

## 1. Who actually uses SpeedyNote

GitHub release downloads for 1.6.3 (released 3 Sep 2026, counted in Nov 2026):

Linux numbers come from other channels: Flathub had 4,508 installs from February to
November 2026; there are about 8–20 git clones per day (some are self-builds, many are
bots or CI); and AUR is under 50 in total. Normalized to **per month** so the sources
can be compared:

| Platform | Source | Raw | ≈ per month | Share |
|---|---|---|---|---|
| **Android** | GitHub: arm64 4,261 · arm32 305 (82 days) | 4,566 | **~1,690** | **~52%** |
| **Windows** | GitHub: x64 1,962 · x86_32 (Qt5) 246 · arm64 159 | 2,367 | **~880** | **~27%** |
| **Linux** | Flathub 4,508 (~9.5 months); AUR < 50; self-builds unknown | ~4,550 | **~480** | **~15%** |
| iOS / iPadOS | GitHub: ipa 285 · jailbreak deb 32 | 317 | ~115 | ~4% |
| macOS | GitHub: arm64 98 · x64 75 | 173 | ~65 | ~2% |
| HarmonyOS | (alpha) | — | — | — |

**Caveats**
- Downloads are not active users. GitHub counts include people updating from 1.6.x,
  and Flathub counts can include reinstalls and new devices. Treat the shares as
  ±5 percentage points.
- Every Android and Windows user has to come through GitHub. Linux users have other
  channels, so Linux is the most likely to be **under**-counted (self-builds from
  clones are invisible).
- iOS has no App Store build, so sideloading caps that audience structurally. It is
  not a measure of interest.

**What follows from this**
1. **Android is the primary platform by usage**, even though it was never the design
   target. It is also where SpeedyNote performs worst and looks worst. *Most users get
   the worst version of the app.* That is the main thing 2.0 has to fix.
2. **Windows is the stable second platform** and the one SpeedyNote was designed for.
   It needs polish, not rescue.
3. **The x86_32 Qt5 build gets about 10% of Windows downloads**, more than all of macOS.
   That supports keeping a maintained `release/1.x` branch for longer (see
   [roadmap D1](02_ROADMAP.md#8-decisions-needed-from-the-maintainer)).
4. **arm32 is about 7% of Android.** These are typically budget tablets with a
   32-bit userland: SpeedyNote's core "cheap hardware" audience. They need the CPU
   renderer and must stay on the build matrix.
5. **iOS and macOS together are about 6%.** They need correct basics (safe areas,
   Pencil interactions, native menus), not deep investment.
6. **Linux (≈ 15%) is a solid third, larger than iOS and macOS combined.** Most of it is
   Flathub desktop users. Mobile Linux (Plasma Mobile, postmarketOS) is a tiny niche.
   The maintainer wants it, but the community isn't asking for it. See §9 for how to
   get it almost for free.

## 2. Principle: platform code at the edges, not in the layout

The answer to "do we need platform-specific code?" is **yes, but only where Qt cannot
reach**: system bars, back navigation, stylus hardware buttons, system colours, file
and share integration, window chrome, haptics and app icons. **Layout and look
decisions must not be platform `#ifdef`s.** Those belong to `FormFactor` and the design
tokens (workstream U5), so a 10" Android tablet and a 10" Windows tablet get the same
layout.

Introduce one interface, **`PlatformServices`**, with an implementation per platform,
and move the scattered helpers behind it: `AndroidShareHelper`, `IOSPlatformHelper`,
`MacPlatformHelper`, the JNI eraser query, dark-mode probes, notifications and pickers.

```
PlatformServices
  ├─ insets()              → system bars / notch / home indicator (safe area)
  ├─ handleBack()          → back gesture / key routing
  ├─ accentColor()         → Material You / Windows / macOS accent
  ├─ penSignals()          → eraser end, hover, Pencil double-tap
  ├─ haptic(kind)          → tool-switch / snap feedback
  ├─ keepAwake(bool)       → while a document is open
  ├─ share(...) / pickFile(...) / pickFolder(...)
  └─ notify(...)
```

Each method has a no-op or default implementation, so a platform without the feature
just doesn't do it.

**P1: one touch path** (done in alpha3: `FingerTracker` and `TouchGestures`). `TouchGestureHandler` corrected what Android and iOS report with
workarounds of its own, next to the `InputRouter` that R1 introduced for exactly that.
- Platform corrections move to the edge (`PlatformServices`), so that the canvas sees clean
  touches: which finger, where, when.
- Gestures (pan, pinch, three-finger tap, palm rejection) become one state machine in the
  router, tested with recorded touches from real devices.
- Record first: every workaround is there because some device misbehaved. A recording of
  that is the only proof that it can go.

## 3. Tier 1: Android (≈ 52%), the biggest investment

The GPU canvas ([R](03_RENDERING.md)) and the Compact and Medium layouts
([U5](04_UI_AND_PLATFORM.md#5-adaptive-layout-replacing-ifdef-q_os_android)) are the
largest Android wins, and they are planned elsewhere. On top of those:

| ID | Item | Why | Size |
|---|---|---|---|
| A1 | ✅ **Edge-to-edge and insets.** The app targets SDK 35 (`CMakeLists.txt:1228`), so **Android 15 forces edge-to-edge**, and nothing in `source/` reads safe-area insets. Verify on an Android 15 device whether the toolbar and tab bar sit under the status or navigation bar. Then lay the chrome out inside `QWindow::safeAreaMargins()` (Qt 6.9+), let the canvas extend under the bars, and set status and navigation bar icon colours to match the theme. **Done in beta1:** the page goes under the bars and the camera, buttons stay out. | Correctness on every new device | S–M |
| A2 | ✅ **Back-gesture routing.** Nothing handles `Qt::Key_Back`, so the back gesture falls through to Qt's default behaviour. Route it as a stack: close popup or menu → close sheet or sidebar → cancel selection or lasso → leave the notebook to the Launcher → move the app to the background (never quit with unsaved state). Later, opt in to **predictive back** (`android:enableOnBackInvokedCallback`, Android 13+; it becomes the default for apps targeting Android 16). **Done in beta1:** also sheets, panels, choosing pages and text. The preview of the gesture stays open: Qt has nothing for it. | The most frequent navigation action on Android | S |
| A3 | ✅ **Pen hover.** Use `ACTION_HOVER_*` for the pen's cursor and for previews (S Pen, USI). **No actions for barrel buttons** (decided Dec 2026): they differ on every platform, and drivers or tools such as StylusCtrl map them, for example to keys. SpeedyNote gets richer keyboard shortcuts instead (press, hold, switch). **Done in beta1:** size of the tool at the dot, the tray opens for the pen. | Hovering is hardly used today | S |
| A4 | ✅ **App icon and launch.** Add an adaptive icon (`mipmap-anydpi-v26`, foreground and background layers) plus a **monochrome themed icon** (Android 13+). Today there are only PNG mipmaps, which launchers put on a white plate. Add a proper splash (Android 12 SplashScreen theme attributes) so there is no blank Qt window during startup. | The first impression, for almost no effort | S |
| A5 | ✅ **Material You accent.** On Android 12+, read `system_accent1_*` through JNI and feed it to ThemeManager as the default accent. The user override still wins. **Done in beta1:** as it is, also while running. | The app picks up the system colour, as native apps do | S |
| A6 | **System theme integration.** Replace the hand-built Fusion dark palette in `Main.cpp:431` with token-driven theming (U2). Base the activity theme on `Theme.DeviceDefault.DayNight` so the system window background matches before Qt draws. | Removes the white or black flash and mismatched bars. **Done in alpha3** (`ThemeManager`, `PlatformServices::setWindowColor`); before Android 12 the start picture follows the system, not the choice in the app | S |
| A7 | **Pen latency.** Use `androidx.input` `MotionEventPredictor` for predicted points on the live stroke only (they are never committed). | Feels faster without changing real latency | M |
| A8 | ✅ **Haptics and keep-awake.** Light haptics on tool switch and on snap or long-press menus. `FLAG_KEEP_SCREEN_ON` while a document is open and the pen has been used recently (as a setting). **Done in beta1:** for a long press, and shapes when they come; the screen stays on until 5 minutes after the last touch, a setting. | Small native touches | S |
| A9 | **Files and storage.** **A9a (2.0.0):** a `.snbx` share target and "Open with", and correct MIME handling instead of `application/octet-stream` plus `pathPattern`. **A9b (2.1):** a picker for the notes folder (`ACTION_OPEN_DOCUMENT_TREE` with persisted URI permissions), after measuring how fast a notebook of many files is there. | Android users live in SAF and cloud folders. A9b is needed for Syncthing on Android; until then there is WebDAV | S, M |
| A10 | ✅ **Large screens, DeX and freeform windows.** Test split-screen, freeform resize, Samsung DeX, keyboard and mouse. The `configChanges` list already avoids activity restarts; make sure `FormFactor` reacts live. **Done in beta1:** free windows, split screen, another density while running (DeX, "display size"). | Tablets and Chromebook-like use | S–M |
| A11 | ✅ **Android without Google Play Services.** Done: the app's own engine ([05_OCR.md](05_OCR.md)) replaces ML Kit everywhere, so also for Huawei, Chinese-market devices and F-Droid users. | Covers a likely sizeable part of the arm32 and budget audience | M |

**Distribution** (not code, but it multiplies the effect of all of the above): registering as
a developer with Google, F-Droid or IzzyOnDroid, and the Play Store. It comes right after 2.0.0
([02 §3](02_ROADMAP.md#right-after-200-distribution)). In-app update notices for
GitHub APK users are already possible with the `INTERNET` permission.

**Positioning on Android.** SpeedyNote will not out-feature Samsung Notes or the
Play Store note apps. Its niche on Android is being **free, open, and account-free,
with the same notebook files on Windows and Linux**, plus PDF annotation that is fast
on cheap tablets. Cross-device notebooks (sync, `.snbx`) matter more here than
Android-only features.

## 4. Tier 2: Windows (≈ 27%), polish

| ID | Item | Why | Size |
|---|---|---|---|
| W1 | ✅ **Native window chrome.** Dark title bar (`DWMWA_USE_IMMERSIVE_DARK_MODE`) that follows the theme live, and optionally a Mica backdrop on Windows 11. Stop switching between `windowsvista` (light) and Fusion (dark) (`Main.cpp:622`); one token-driven style (U3) is used in both modes. **Done in beta1:** title bar in the colours of the app, live. No Mica. | The most visible "looks old" signal on Windows | S–M |
| W2 | ✅ **Pen and 2-in-1 hardware.** Verify the eraser end and pen hover on Wacom AES, MPP and EMR through Qt tablet events. Show the touch keyboard when a text box or markdown note gets focus in tablet posture. **Done in beta1:** `WindowsKeyboard`. | The design-target audience | S–M |
| W3 | ✅ **System accent and high contrast.** Use the Windows accent as the default. Respect high-contrast mode, or at least don't break it. **Done in beta1:** contrast themes with their own colours. | Native expectation, and accessibility | S |
| W4 | **Shell integration.** **W4a (2.0.0):** a file association for `.snbx` (PDFs have one). **W4b (2.1):** recent notebooks in the taskbar jump list. | Convenience | S |
| W5 | **Windows on ARM.** Keep the arm64 installer. Check that the GPU canvas uses D3D11 or D3D12 on Snapdragon, with no emulation. | 7% of Windows downloads and growing | S |

## 5. Tier 3: iPadOS (≈ 4%), correct basics

| ID | Item | Why | Size |
|---|---|---|---|
| I1 | ✅ **Safe areas.** Replace the "maximize every dialog" `MobileDialogFilter` hack with proper insets (shared with A1) and sheets (U5). | Correctness | S |
| I2 | ✅ **Apple Pencil interactions.** `UIPencilInteraction` double-tap and squeeze to switch to the eraser or last tool (user-configurable, following the system preference), and Pencil **hover** on M2+ iPads for a cursor preview. | Every iPad note app has these; their absence feels broken | M |
| I3 | **Files app.** Browse and open notebooks in place from Files and iCloud Drive through the document picker with security-scoped bookmarks. This is a prerequisite for iCloud folder sync. | | M |
| I4 | Stage Manager and multi-window resizing, and the keyboard shortcut overlay. | Nice to have | S |

**App Store.** An App Store release would change the iOS audience entirely, but the obstacle
is licences, not code:
- SpeedyNote is GPL v3, and Apple's terms for the App Store are widely seen as incompatible
  with it. VLC disappeared from the store in 2011 after one of its own developers complained
  about exactly that. The copyright holders can grant an
  exception, but that means **every contributor**, not only the maintainer.
- **MuPDF is AGPL v3.** Its owner, Artifex, sells commercial licences, with prices for the
  library on request. The alternative is another PDF library on iOS. The `PdfProvider`
  interface allows that for showing PDFs, but the export is written directly on MuPDF.
- **So ask first:** Artifex for terms, contributors for an exception. Write no code before
  both have answered. This is not legal advice.

**Jailbreak extras.** The CLI could be in the jailbreak `.deb`: `speedynote sync` as a
scheduled job is something no App Store app can do. The audience is small (45 downloads of
1.6.3), so it is only worth it if the CLI builds there without much effort. After S3b.

## 6. Tier 3: macOS (≈ 2%), maintain

| ID | Item | Size |
|---|---|---|
| M1 | Unified title bar and toolbar look (Qt 6.9+ window hints), so the window isn't a plain grey frame | S |
| M2 | Keep the native menu bar (`MacMenuBar`) in sync with new 2.0 actions | S |
| M3 | Use the system accent colour; native full-screen and Split View | S |

## 7. Linux (≈ 15%) and HarmonyOS

- **Linux** (≈ 15%, mostly Flathub desktop users):
  - XDG portals for file dialogs (correct inside Flatpak).
  - Correct Wayland `tablet-v2` behaviour (pressure, eraser, hover).
  - Follow the KDE and GNOME colour scheme through `QStyleHints::colorScheme`.

  Most Linux needs are covered by the shared work.
- **HarmonyOS**:
  - Evaluate the **official Qt 6.12 LTS HarmonyOS support** as a replacement for the
    private port.
  - Try the app's own OCR engine there; it needs nothing from the system.
  - Use atomic file writes.
  - Keep it at "alpha" until the usage numbers justify more.

## 8. Ordering

| When | Platform items |
|---|---|
| alpha1 (done) | Part of **A2**: Back closes the open menu or dialog. **W5**: the GPU canvas runs on Windows on ARM. |
| alpha2 | The **A1** check on a recent Android device |
| alpha3 | `PlatformServices` with the existing helpers behind it, **P1** (one touch path), **A2** as far as it goes without U7, **A4**, **A6** with U2 |
| beta1 | **A1** (full), the rest of **A2**, **A3**, **A5**, **A8**, **A10**, **W1**, **W2**, **W3**. With the Apple style: **I1**, **I2** |
| 2.0.0 | **A11**, **A9a**, **W4a** |
| After it | Distribution ([02 §3](02_ROADMAP.md#right-after-200-distribution)) |
| 2.1 and later | **A9b** (also issue #394), **I3**, **W4b**, **A7** (pen prediction), **I4**, **M1–M3**, Linux and HarmonyOS items, predictive back |

**Design rule that follows from the numbers:** U0 mockups and the R0 benchmarks use
an **Android tablet as the primary reference device**, with a Windows 2-in-1 second.
Compact (phone-width) layouts must be usable, because Android users run SpeedyNote on
phones too, but they are not the design target.

## 9. The Plasma look and mobile Linux (maintainer's wish, at low cost)

The community asks for a Plasma look since the first builds of the new UI (Dec 2026), as Adwaita looks out of place there. Most
of it comes free with 2.0:
- **The Plasma look is a style** (U8, for 2.0.0) ([D6](02_ROADMAP.md#8-decisions-needed-from-the-maintainer), [04 §3](04_UI_AND_PLATFORM.md#styles)):
  one file and icons, and a few lines that choose it on Plasma. Elsewhere on Linux the default stays Adwaita. It has Breeze's icons.
  Built on December 31, 2026.
- **On Plasma desktop** (cheap Linux-tier items):
  - Follow the KDE colour scheme, accent and font. Built with U8, through the desktop portal.
- **On Plasma Mobile and postmarketOS:** the `FormFactor` Compact and Medium layouts
  and Touch density (U5) are exactly what mobile Linux needs. The **same code paths
  serve Android tablets and Linux tablets and phones**, so mobile Linux gets the
  Android work for free. Plan it as "test on a PinePhone or Linux tablet before each
  release", not as a separate workstream.

## 10. Should the Android UI diverge (QML, Kotlin or Flutter)?

> **Update (Dec 2026):** the question is now asked for *all* platforms at once: Widgets or Qt
> Quick for the one new UI ([04 §4](04_UI_AND_PLATFORM.md#4-widgets-or-qt-quick)). "Widgets,
> no divergence in 2.0" below is no longer settled. What remains: one UI, no Kotlin, no Flutter.

### What "feels like an Android app" is actually made of

| Layer | What users notice | Widgets + `PlatformServices` (2.0 plan) | Qt Quick / QML | Kotlin + Compose shell | Flutter |
|---|---|---|---|---|---|
| **Canvas and tool chrome** (most of the time spent in a note app) | Fluid ink, pan and zoom; a clean tool tray | ✅ The GPU renderer. Note-app canvases and toolbars are custom-drawn in *every* app, native ones included. | ✅ Same renderer | ✅ Same renderer, via QtQuickView | ❌ Would need a rewrite |
| **System integration**: back, insets, bars, icon, splash, share, pickers, haptics, dynamic colour | "It ignores my back gesture", "it's under the status bar" | ✅ A1–A11 | ✅ | ✅ native | ✅ |
| **Scrolling and motion**: fling, overscroll stretch, 120 Hz transitions | Lists feel "off" | ⚠️ Hand-built (`KineticScrollHelper`; QScroller is avoided on Android) | ✅ Flickable, vsync-driven scene graph | ✅ exact | ✅ (its own imitation) |
| **Text input / IME**: selection handles, autocorrect, magnifier | Text boxes and markdown notes feel clumsy | ⚠️ The weakest point of Widgets on Android | ⚠️ Better | ✅ exact | ✅ |
| **Material 3 components**: bottom sheets, navigation rail, chips, menus | "Looks like a desktop app" | ❌ Build them yourself, in our own design language | ⚠️ The Material style is a *partial* Material 3 (no design tokens) | ✅ exact | ✅ (reimplemented) |
| **Accessibility** (TalkBack) | Most users never notice | ⚠️ Weak | ⚠️ OK | ✅ | ✅ |

Rows 1 and 2 are the **biggest complaints (performance, plus "it doesn't behave like
Android")**, and 2.0 fixes them without changing toolkit. A toolkit change only
helps with rows 3–6.

### What each option costs

| Option | UI codebases | Notes |
|---|---|---|
| **A. Widgets everywhere** (the 2.0 plan) | 1 | Every platform improves together. Mobile idioms (sheets, rail) are built once, in the SpeedyNote design language. |
| **B. QML mobile shell** for Android, iPadOS and Plasma Mobile; Widgets on desktop | 2, same language | Shares the C++ core, the models and **the canvas**: Canvas Painter has both `QCanvasPainterWidget` and `QCanvasPainterItem`. It also fixes iPadOS and mobile Linux at once. Costs a larger APK (Qt Quick and Controls libraries), QML startup (mitigated by `qmlsc` AOT), and a second UI to keep feature-equal. |
| **C. Kotlin / Compose shell** with the Qt canvas embedded through **QtQuickView** ([Qt Quick for Android](https://doc.qt.io/qt-6/qtquick-for-android.html), since Qt 6.7) | 3, in 2 languages | QtQuickView hosts **QML, not Widgets**, so it needs all of option B's canvas work *plus* a Kotlin UI. Every feature (tools, layers, pages, search, OCR, export) crosses JNI. Android only, so iPad gains nothing. Moves to an Android Studio and Gradle build. Stylus input runs through Android View → QtQuickView → Qt, so the unbuffered-dispatch and eraser workarounds, SpeedyNote's core strength, have to be re-proven. |
| **D. Flutter** | A new app | Either two rendering engines and event loops in one process, or dropping Qt on Android and porting the core off Qt types (`QString`, `QJsonDocument`, `QPixmap` in the model) behind `dart:ffi`, with the canvas rewritten. Flutter's Material is itself a reimplementation, so the gain in "native feel" over option B is small. **Rejected.** |

### Recommendation
1. **No divergence in 2.0.** Ship the GPU canvas, A1–A11 and the adaptive layout
   first. They address the complaints users actually make, and they help all six
   platforms.
2. **Make 2.0 QML-ready at no extra cost:**
   - The U1 `AppState`, `ToolState` and `Settings` models are UI-agnostic QObjects with
     `Q_PROPERTY`s, so QML could bind to them directly.
   - The GPU renderer keeps its host-specific code in a thin adapter, so it can run in
     either `QRhiWidget` or `QQuickRhiItem`.
   - The launcher models are already `QAbstractItemModel`s.
3. **Revisit after 2.0 with evidence.** If Android feedback still says "doesn't feel
   like an Android app", *and* the complaints are about rows 3–5 (scrolling, text
   input, sheets and menus), the next step is **option B, a QML mobile shell**.
   - Pilot it with the **Launcher**, which is a separate window with clean models.
   - Gate the pilot on APK size, cold start, RAM, p95 frame time, and side-by-side
     user feedback.
   - It would also be the natural home for the Plasma Mobile ambition (§9): Material
     on Android, Breeze or `qqc2-breeze-style` on Linux.
4. **Not Kotlin/Compose and not Flutter.** They cost the most, they help only one
   platform, and they put the stylus input path at risk.

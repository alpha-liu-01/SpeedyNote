#pragma once

// ============================================================================
// ViewportBenchmark - scripted, repeatable canvas benchmark (2.0 R0 / R2)
// ============================================================================
// Built only with -DENABLE_BENCHMARK=ON (defines SPEEDYNOTE_BENCH).
//
//   speedynote --bench-pdf <file.pdf> [--bench-out <dir>] [--bench-label <name>]
//              [--bench-soak <seconds>]   (soak mode instead of the script)
//
// Opens the PDF in a full-screen DocumentViewport on the real display and runs
// the same script every time, so a baseline (old whole-page PDF cache) and a
// later build (R2 tiles) can be compared on identical input:
//
//   open -> a text-rich page near the middle, centred on the text nearest its
//   centre (page centre for image-only PDFs) -> for zoom in {100%, 300%, 700%}:
//       zoom   : re-centre (unmeasured), zoom about the centre like Ctrl+wheel,
//                wait until the PDF is final
//       scroll : 120 touchpad wheel events at 60 Hz (12 px each), then settle
//       pan    : 120 touch-pan updates at 60 Hz via the gesture API, then settle
//       pinch  : pinch out to 1.8x and back at 60 Hz via the gesture API, then settle
//
// Per phase it records every painted frame (paint time, frame interval), GUI
// stalls (a 4 ms heartbeat timer measures event-loop blocking, which also
// catches synchronous PDF renders outside paintEvent), time until the visible
// PDF is final, and RSS. Writes results.json, summary.md and screenshots.
// ============================================================================

#include <QString>

namespace ViewportBenchmark {

/// Run the benchmark; returns the process exit code.
int run(const QString& pdfPath, const QString& outDir, const QString& label);

/// R2 acceptance criterion 4 (bounded memory): a seeded random walk of page
/// jumps, zooms (25%..1000%), scrolls and pinches for @p seconds, sampling
/// tile-cache bytes vs budgets and RSS every 500 ms. Writes soak.json/soak.md.
int runSoak(const QString& pdfPath, const QString& outDir, const QString& label, int seconds);

/// R1 Task 0.2: page-count scaling. Builds synthetic notebooks (paged, PDF-backed,
/// edgeless) at several sizes (SPEEDYNOTE_SCALING_NS, default 10,1000,5000) and
/// times open, first frame, scroll, navigation, drawing, saving, page
/// insert/move/delete and close checks. Each operation has an owner (R1
/// viewport, N1 document layer, S1 format) and must stay flat with N.
int runScaling(const QString& outDir, const QString& label);

/// R3 Task 2.1: frames actually shown during pan and pinch.
///
///   speedynote --bench-pan <spec>[,<spec>...] [--bench-out <dir>] [--bench-label <name>]
///
/// A spec is "ink" (24 synthetic pages of dense handwriting), "layers" (the same,
/// half of it in a layer of half opacity), "template" (on isometric dot paper),
/// "objects" (images, text boxes, highlights), "blank", "boxes" and "formulas" (nothing,
/// or 200 text boxes a page), "cards" (50 pinned a page), "edgeless" (3 x 6 dense tiles),
/// "overview" (8 x 26 of them, only at the lowest zoom), a .pdf, or a .snb bundle. Per notebook, at 100% and 300%: a 4 s pan at 1000 logical
/// px/s and a 4 s pinch out to 1.8x and back. SPEEDYNOTE_BENCH_ZOOMS=1,1,1,3 goes
/// through these zooms instead. SPEEDYNOTE_BENCH_PHASES=write,stroke
/// measures a pen instead: 4 s of words, and 4 s of one long stroke.
/// "object", "resize" and "select" drag an image, the edge of a text box ("objects")
/// or a lasso selection, and say how long picking it up and putting it down take.
/// "fling" flicks the page with real touch events, up and down in turns, and says
/// how evenly it coasts: how far each shown frame is off from where the page should
/// be at that moment.
/// "lag" (Windows only, where the rest can't tell when a frame is shown) watches the
/// screen itself: how long a jump of a moving page takes to get there.
/// SPEEDYNOTE_CANVAS_QUICK=1 shows the canvas in Qt Quick instead of a widget. There
/// "launcher", "sheet" and "tray" move some UI as well (BenchUi.qml, or with "app"
/// instead of 1 the new UI itself, which has "sidebar" and "settings" as well).
/// Input comes like a finger's: a timer at SPEEDYNOTE_BENCH_INPUT_HZ (default
/// 120), each event moving by the elapsed time. Shown frames come from Wayland
/// wp_presentation feedback (whether and when the compositor displayed each
/// commit); elsewhere paint ends stand in. Also records paints, input-to-display
/// latency (of the oldest input that a shown frame is the first to show), and CPU ms per shown frame for the app, its GUI thread and the
/// compositor. Writes pan.json and summary.md.
int runPan(const QString& specs, const QString& outDir, const QString& label);

/// --bench-live: a notebook to write in and to move by hand, until the window is closed
/// or for SPEEDYNOTE_BENCH_SECONDS. Says how long the first frame took, and the memory.
/// SPEEDYNOTE_BENCH_BLOCK=<y>: only a red block at the left, that far down (device px).
int runLive();

#ifdef SPEEDYNOTE_GPU_CANVAS
/// R3.5: what ink costs each renderer, without a compositor or vsync.
///
///   speedynote --bench-ink [--bench-out <dir>] [--bench-label <name>]
///
/// Draws 2048 x 1536 px frames offscreen on the real GPU and times each until
/// the GPU has finished: rebuilding a dense page after an edit; strokes that
/// look the same on screen at 20%, 100% and 1000%; a dense edgeless canvas at
/// 10%; and overlays that change with every frame. Writes ink.json and ink.md.
/// SPEEDYNOTE_BENCH_INK=overlays: only the last, which includes the stroke being
/// drawn. SPEEDYNOTE_BENCH_INK=overview: only the edgeless canvas.
int runInk(const QString& outDir, const QString& label);
#endif

/// --bench-autosave: whether writing on a dense page gets slower while the notebook
/// is saved. About a minute.
int runAutoSave(const QString& outDir);

} // namespace ViewportBenchmark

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

} // namespace ViewportBenchmark

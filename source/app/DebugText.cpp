// ============================================================================
// DebugText - Implementation
// ============================================================================

#include "DebugText.h"

#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#include "../pdf/PdfTileCache.h"
#include "../viewport/CanvasRenderer.h"

#include <QStringList>

void DebugText::setViewport(DocumentViewport* viewport)
{
    if (m_viewport != viewport) {
        m_viewport = viewport;
        m_heldPan = m_heldComposite = m_heldPartial = {};
    }
}

QString DebugText::now()
{
    const Document* const doc = m_viewport ? m_viewport->document() : nullptr;
    if (!doc) {
        return QStringLiteral("No document loaded");
    }
    takeStats();
    QString text = doc->isEdgeless() ? edgelessInfo() : pagedInfo();
    // Driver strings go on for long; the renderer, API and GPU come first.
    text += QStringLiteral("\nCanvas:  %1").arg(m_viewport->canvasRendererName().left(50));
    if (const qint64 ink = m_viewport->perfContext().inkVertices; ink > CanvasRenderer::kInkVertexBudget) {
        text += QStringLiteral("\nInk:     %1k vertices, more than %2k is slow on weak GPUs")
                    .arg(ink / 1000).arg(CanvasRenderer::kInkVertexBudget / 1000);
    }
    return text + QLatin1Char('\n') + perfInfo();
}

void DebugText::takeStats()
{
    if (!m_viewport || !m_viewport->isBenchmarking()) {
        return;
    }
    
    using Bucket = ViewportPerfMonitor::Bucket;
    
    auto latch = [](HeldStats& held, const ViewportPerfMonitor::Stats& current) {
        if (current.isValid()) {
            held.stats = current;
            held.valid = true;
            held.since.restart();
        }
    };
    
    latch(m_heldPan, m_viewport->perfStats(Bucket::PanZoom));
    latch(m_heldComposite, m_viewport->perfStats(Bucket::Composite));
    latch(m_heldPartial, m_viewport->perfStats(Bucket::Partial));
}

QString DebugText::perfInfo() const
{
    if (!m_viewport) {
        return QString();
    }
    
    if (!m_viewport->isBenchmarking()) {
        return QStringLiteral("Perf: OFF (press F10)");
    }
    
    auto formatBucket = [](const char* label, const HeldStats& held) {
        if (!held.valid) {
            return QStringLiteral("%1 -").arg(QLatin1String(label), -8);
        }
        
        const ViewportPerfMonitor::Stats& s = held.stats;
        QString line = QStringLiteral("%1 %2 fps | paint %3ms avg, %4 p95, %5 max")
                           .arg(QLatin1String(label), -8)
                           .arg(s.fps, 0, 'f', 1)
                           .arg(s.meanMs, 0, 'f', 1)
                           .arg(s.p95Ms, 0, 'f', 1)
                           .arg(s.maxMs, 0, 'f', 1);
        
        // Anything older than the statistics window is a stale reading being
        // held for legibility, not a live measurement.
        const qint64 ageMs = held.since.isValid() ? held.since.elapsed() : 0;
        if (ageMs > ViewportPerfMonitor::WindowMs) {
            line += QStringLiteral(" (%1s ago)").arg(ageMs / 1000);
        }
        return line;
    };
    
    QStringList lines;
    lines << formatBucket("Pan:", m_heldPan);
    lines << formatBucket("Compose:", m_heldComposite);
    lines << formatBucket("Partial:", m_heldPartial);
    
    // The expensive full-viewport work is what we care about; prefer gesture
    // pan frames and fall back to full re-composites.
    const HeldStats& primary = m_heldPan.valid ? m_heldPan : m_heldComposite;
    if (primary.valid) {
        const ViewportPerfMonitor::Stats& s = primary.stats;
        lines << QStringLiteral("Fill:    %1 Mpix/s | %2 MP/frame")
                     .arg(s.mpixPerSec, 0, 'f', 0)
                     .arg(s.mpixPerFrame, 0, 'f', 2);
        
        // If paintEvent accounts for most of the frame period, rasterization
        // is the bottleneck. If it does not, the time is going somewhere
        // outside our paint code - backing store flush, event delivery, vsync.
        lines << QStringLiteral("Verdict: %1 - paint %2 of %3ms, residual %4ms")
                     .arg(s.isPaintBound() ? QStringLiteral("PAINT-BOUND")
                                           : QStringLiteral("PRESENT-BOUND"))
                     .arg(s.meanMs, 0, 'f', 1)
                     .arg(s.meanIntervalMs, 0, 'f', 1)
                     .arg(s.residualMs, 0, 'f', 1);
    } else {
        lines << QStringLiteral("Fill:    - (pan or scroll to collect samples)");
    }
    
    // Physical viewport pixels are what the rasterizer actually fills, and the
    // panel refresh rate is the ceiling any fps figure is measured against.
    const DocumentViewport::PerfContext ctx = m_viewport->perfContext();
    lines << QStringLiteral("Surface: %1x%2 phys @%3dpr | vp %4x%5 | %6Hz | tier %7")
                 .arg(ctx.viewportPhysical.width())
                 .arg(ctx.viewportPhysical.height())
                 .arg(ctx.devicePixelRatio, 0, 'f', 2)
                 .arg(ctx.viewportLogical.width())
                 .arg(ctx.viewportLogical.height())
                 .arg(ctx.screenRefreshRate, 0, 'f', 1)
                 .arg(ctx.strokeCacheTier);

    // R2 PDF tiles (app-wide cache). "GUI renders" must stay 0.
    if (const PdfTileCache* cache = PdfTileCache::existingInstance()) {
        const PdfTileCache::Stats pdf = cache->stats();
        const auto mb = [](qint64 bytes) { return QString::number(bytes / (1024.0 * 1024.0), 'f', 0); };
        lines << QStringLiteral("PDF:     tiles %1 (%2/%3 MB) | base %4 (%5/%6 MB) | queue %7, busy %8/%9")
                     .arg(pdf.detailTiles).arg(mb(pdf.detailBytes)).arg(mb(pdf.detailBudget))
                     .arg(pdf.baseImages).arg(mb(pdf.baseBytes)).arg(mb(pdf.baseBudget))
                     .arg(pdf.queued).arg(pdf.inFlight).arg(pdf.workerThreads);
        lines << QStringLiteral("PDF:     rendered %1, mean %2 ms | stale %3 | aborts %4 | GUI renders %5")
                     .arg(pdf.rendered).arg(pdf.meanRenderMs, 0, 'f', 1)
                     .arg(pdf.staleDrops).arg(pdf.aborts).arg(pdf.guiThreadRenders);
    }
    
    return lines.join(QLatin1Char('\n'));
}

QString DebugText::edgelessInfo() const
{
    if (!m_viewport || !m_viewport->document()) {
        return QString();
    }
    
    Document* doc = m_viewport->document();
    
    return QString(
        "Edgeless Canvas | Tiles: %1\n"
        "Zoom: %2% | Pan: (%3, %4)\n"
        "Tool: %5%6 | Undo:%7 Redo:%8"
    )
    .arg(doc->tileCount())
    .arg(m_viewport->zoomLevel() * 100, 0, 'f', 0)
    .arg(m_viewport->panOffset().x(), 0, 'f', 1)
    .arg(m_viewport->panOffset().y(), 0, 'f', 1)
    .arg(toolName())
    .arg(m_viewport->isHardwareEraserActive() ? " (HW Eraser)" : "")
    .arg(m_viewport->canUndo() ? "Y" : "N")
    .arg(m_viewport->canRedo() ? "Y" : "N");
}

QString DebugText::pagedInfo() const
{
    if (!m_viewport || !m_viewport->document()) {
        return QString();
    }
    
    Document* doc = m_viewport->document();
    QSizeF contentSize = m_viewport->totalContentSize();
    
    return QString(
        "Document: %1 | Pages: %2 | Current: %3\n"
        "Zoom: %4% | Pan: (%5, %6)\n"
        "Layout: %7 | Content: %8x%9\n"
        "Tool: %10%11 | Undo:%12 Redo:%13"
    )
    .arg(doc->displayName())
    .arg(doc->pageCount())
    .arg(m_viewport->currentPageIndex() + 1)
    .arg(m_viewport->zoomLevel() * 100, 0, 'f', 0)
    .arg(m_viewport->panOffset().x(), 0, 'f', 1)
    .arg(m_viewport->panOffset().y(), 0, 'f', 1)
    .arg(m_viewport->pageLayout().toString())
    .arg(contentSize.width(), 0, 'f', 0)
    .arg(contentSize.height(), 0, 'f', 0)
    .arg(toolName())
    .arg(m_viewport->isHardwareEraserActive() ? " (HW Eraser)" : "")
    .arg(m_viewport->canUndo() ? "Y" : "N")
    .arg(m_viewport->canRedo() ? "Y" : "N");
}

QString DebugText::toolName() const
{
    if (!m_viewport) return "N/A";
    
    switch (m_viewport->currentTool()) {
        case ToolType::Pen:         return "Pen";
        case ToolType::Marker:      return "Marker";
        case ToolType::Eraser:      return "Eraser";
        case ToolType::Highlighter: return "Highlighter";
        case ToolType::Lasso:       return "Lasso";
        case ToolType::ObjectSelect: {
            QString insertMode;
            switch (m_viewport->objectInsertMode()) {
            case DocumentViewport::ObjectInsertMode::Image: insertMode = "Img"; break;
            case DocumentViewport::ObjectInsertMode::Link:  insertMode = "Link"; break;
            case DocumentViewport::ObjectInsertMode::Text:  insertMode = "Text"; break;
            }
            QString actionMode = (m_viewport->objectActionMode() == DocumentViewport::ObjectActionMode::Create) 
                                 ? "Create" : "Select";
            return QString("Object[%1/%2]").arg(insertMode, actionMode);
        }
        case ToolType::Pan:         return "Pan";
        case ToolType::Laser:       return "Laser";
        default:                    return "Unknown";
    }
}

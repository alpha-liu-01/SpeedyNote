#pragma once

// ============================================================================
// DebugText - what the canvas does at the moment, in words
// ============================================================================
// For "view.debug_overlay" (F12) and, with times, "view.perf_hud" (F10). The window
// asks for it now and then and shows it.
// ============================================================================

#include "../core/ViewportPerfMonitor.h"

#include <QElapsedTimer>
#include <QPointer>
#include <QString>

class DocumentViewport;

class DebugText
{
public:
    void setViewport(DocumentViewport* viewport);
    /// As it is now
    QString now();

private:
    QString edgelessInfo() const;
    QString pagedInfo() const;
    QString perfInfo() const;
    QString toolName() const;
    /// The numbers are of the last second, and gone as soon as nothing moves, which is when
    /// one wants to read them. So the last ones stay.
    void takeStats();

    struct HeldStats {
        ViewportPerfMonitor::Stats stats;
        QElapsedTimer since;
        bool valid = false;
    };

    QPointer<DocumentViewport> m_viewport;
    HeldStats m_heldPan;
    HeldStats m_heldComposite;
    HeldStats m_heldPartial;
};

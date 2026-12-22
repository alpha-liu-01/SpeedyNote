#pragma once

// ============================================================================
// CpuCanvas - for tests of what only the CPU canvas has (R4 Task 4.11)
// ============================================================================
// Snapshots, and pixmaps that cache overlays. The suites run with either renderer
// (SPEEDYNOTE_RENDERER); viewports made while one of these is around are CPU ones.
// ============================================================================

#include <QByteArray>
#include <QtGlobal>

class CpuCanvas {
public:
    CpuCanvas() { qputenv("SPEEDYNOTE_RENDERER", "cpu"); }
    ~CpuCanvas()
    {
        m_before.isNull() ? qunsetenv("SPEEDYNOTE_RENDERER")
                          : qputenv("SPEEDYNOTE_RENDERER", m_before);
    }
    CpuCanvas(const CpuCanvas&) = delete;
    CpuCanvas& operator=(const CpuCanvas&) = delete;

private:
    QByteArray m_before = qgetenv("SPEEDYNOTE_RENDERER");
};

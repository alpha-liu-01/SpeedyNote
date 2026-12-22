#pragma once

// ============================================================================
// CanvasWorkers - threads that prepare what the canvas will show (R4 Task 4.1)
// ============================================================================
// Reading pages and tiles, meshing ink. Of their own, so that they and the PDF
// renderer do not hold each other up, and few: the GUI thread and the
// compositor need their cores while panning.
// ============================================================================

#include <QCoreApplication>
#include <QThread>
#include <QThreadPool>

inline QThreadPool& canvasWorkers()
{
    static QThreadPool pool;
    static const bool set = [] {
        pool.setMaxThreadCount(qBound(1, QThread::idealThreadCount() / 2, 3));
        // They have fonts of their own, which must go before Qt's
        qAddPostRoutine([] { pool.waitForDone(); });
        return true;
    }();
    Q_UNUSED(set);
    return pool;
}

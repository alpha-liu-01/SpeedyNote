// ============================================================================
// TileReachReader - Implementation
// ============================================================================

#include "TileReachReader.h"

#include "../core/Document.h"

#include <QThread>

void TileReachReader::start(Document* document)
{
    clear();
    if (!document || !document->isEdgeless() || document->bundlePath().isEmpty()) {
        return;
    }
    m_cancelled = std::make_shared<std::atomic_bool>(false);
    auto result = std::make_shared<Document::ReachCheck>(document->reachToCheck());
    m_thread.reset(QThread::create([result, cancelled = m_cancelled] { result->run(*cancelled); }));
    connect(m_thread.get(), &QThread::finished, this,
            [this, document, result, cancelled = m_cancelled] {
        if (*cancelled) {
            return;  // It may already be another one's turn
        }
        m_thread.release()->deleteLater();
        if (document->takeReach(*result)) {
            m_found();
        }
    });
    m_thread->start(QThread::LowPriority);
}

void TileReachReader::clear()
{
    if (m_thread) {
        *m_cancelled = true;
        m_thread->wait();
        m_thread.reset();
    }
}

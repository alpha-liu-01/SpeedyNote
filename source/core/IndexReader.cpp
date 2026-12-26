// ============================================================================
// IndexReader - Implementation
// ============================================================================

#include "IndexReader.h"

#include "Document.h"
#include "../platform/BackgroundThread.h"

#include <QThread>

void IndexReader::start(Document* document)
{
    clear();
    if (!document || document->bundlePath().isEmpty() || document->isIndexReady()) {
        return;
    }
    m_cancelled = std::make_shared<std::atomic_bool>(false);
    auto result = std::make_shared<IndexCheck>(document->indexCheck());
    m_thread.reset(QThread::create([result, cancelled = m_cancelled] {
        BackgroundThread::giveWay();
        result->run(*cancelled);
    }));
    connect(m_thread.get(), &QThread::finished, this,
            [this, document, result, cancelled = m_cancelled] {
        if (*cancelled) {
            return;  // It may already be another one's turn
        }
        m_thread.release()->deleteLater();
        if (document->takeIndex(*result)) {
            m_found();
        }
        start(document);  // if it was saved at another place meanwhile
    });
    m_thread->start(QThread::LowPriority);
}

void IndexReader::clear()
{
    if (m_thread) {
        *m_cancelled = true;
        m_thread->wait();
        m_thread.reset();
    }
}

// ============================================================================
// ContentLoader - Implementation
// ============================================================================

#include "ContentLoader.h"

#include "CanvasWorkers.h"
#include "../core/Document.h"

#include <QFutureWatcher>
#include <QtConcurrent>

#include <algorithm>
#include <memory>

namespace {

/// Shared, because futures hand out copies and a ContainerFile has none.
using Result = std::shared_ptr<ContainerFile>;

bool contains(const QVector<ContainerRequest>& list, const ContainerRequest& request)
{
    return std::any_of(list.cbegin(), list.cend(), [&](const ContainerRequest& r) {
        return r.sameContainer(request);
    });
}

} // namespace

ContentLoader::ContentLoader(std::function<void()> arrived)
    : m_arrived(std::move(arrived))
{
}

void ContentLoader::want(Document* document, QVector<ContainerRequest> requests)
{
    m_document = document;
    m_wanted = std::move(requests);
    readNext();
}

void ContentLoader::clear()
{
    ++m_generation;
    m_document = nullptr;
    m_wanted.clear();
    m_reading.clear();
    m_failed.clear();
    for (QObject* child : children()) {  // nothing else is made a child
        auto* watcher = static_cast<QFutureWatcher<Result>*>(child);
        watcher->future().cancel();  // if it has not started
        watcher->future().waitForFinished();
    }
}

void ContentLoader::readNext()
{
    while (!m_wanted.isEmpty() && m_reading.size() < canvasWorkers().maxThreadCount()) {
        const ContainerRequest request = m_wanted.takeFirst();
        // A failed one is tried again after the bundle was written, or after a
        // while: another program may have been busy with it
        const auto failed = [&](const Failed& f) {
            return f.request.sameContainer(request)
                && f.request.bundleWrites == request.bundleWrites && !f.retry.hasExpired();
        };
        if (contains(m_reading, request)
            || std::any_of(m_failed.cbegin(), m_failed.cend(), failed)) {
            continue;
        }
        m_failed.erase(std::remove_if(m_failed.begin(), m_failed.end(),
                                      [&](const Failed& f) { return f.request.sameContainer(request); }),
                       m_failed.end());
        m_reading.append(request);

        auto* watcher = new QFutureWatcher<Result>(this);
        connect(watcher, &QFutureWatcher<Result>::finished, this,
                [this, watcher, request, generation = m_generation] {
            watcher->deleteLater();
            if (generation == m_generation) {
                finished(request, std::move(*watcher->result()));
            }
        });
        watcher->setFuture(QtConcurrent::run(&canvasWorkers(), [request] {
            return std::make_shared<ContainerFile>(ContainerFile::read(request));
        }));
    }
}

void ContentLoader::finished(const ContainerRequest& request, ContainerFile&& file)
{
    m_reading.erase(std::remove_if(m_reading.begin(), m_reading.end(),
                                   [&](const ContainerRequest& r) {
                                       return r.sameContainer(request);
                                   }),
                    m_reading.end());
    const Document::Adoption result = m_document->adopt(request, std::move(file));
    if (result == Document::Adoption::Failed) {
        m_failed.append({request, QDeadlineTimer(Document::kUnreadRetryMs)});
    }
    readNext();
    // Also when outdated: the next frame asks again if it still needs it.
    m_arrived();
}

#pragma once

// ============================================================================
// ContentLoader - loads pages and tiles without holding up a frame (R4 4.1)
// ============================================================================
// Each GPU frame says what it lacks and what a pan may need next, best first.
// The loader keeps a few of those being read in the background and puts them in
// the document as they arrive. The list is replaced every time, so the view
// moving on costs no more than the reads already running.
//
// The CPU renderer has no use for it: it shows a snapshot while panning, and
// loads what the settled view needs when that is drawn.
// ============================================================================

#include "../core/ContainerFile.h"

#include <QDeadlineTimer>
#include <QObject>
#include <QVector>

#include <functional>

class Document;

class ContentLoader : public QObject {
public:
    /// @p arrived is called after content was added to the document.
    explicit ContentLoader(std::function<void()> arrived);
    ~ContentLoader() override { clear(); }

    /// Load these, in this order, instead of what was asked for before.
    void want(Document* document, QVector<ContainerRequest> requests);

    /// Forget everything; no answer reaches the document any more, and no file of it
    /// is open: Windows can't delete a bundle with one.
    void clear();

    bool idle() const { return m_reading.isEmpty(); }

private:
    void readNext();
    void finished(const ContainerRequest& request, ContainerFile&& file);

    std::function<void()> m_arrived;
    Document* m_document = nullptr;
    QVector<ContainerRequest> m_wanted;
    QVector<ContainerRequest> m_reading;  ///< At most as many as there are workers
    struct Failed {
        ContainerRequest request;
        QDeadlineTimer retry;
    };
    QVector<Failed> m_failed;
    quint64 m_generation = 0;             ///< Answers from before clear() do not count

    friend class CanvasSceneTests;
};

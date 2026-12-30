#pragma once

// ============================================================================
// NotebookPreview - small pictures of pages and canvases
// ============================================================================
// Of an open notebook for the launcher, and of earlier versions for the history. For
// those, just the page in question is put into a folder of its own.
// ============================================================================

#include "../core/NotebookHistory.h"

#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QPixmap>
#include <QPointF>
#include <QString>
#include <QStringList>

#include <memory>

class Document;

namespace NotebookPreview {

/// @p width in logical pixels; the height comes from the page.
QPixmap page(Document& document, int index, int width, qreal dpr);

/// A square part of a canvas, @p extent document units wide. If there is nothing, that
/// around the first tile.
QPixmap canvas(Document& document, QPointF center, qreal extent, int width, qreal dpr);

/// The first page, or a canvas around where the user was, of a notebook that nobody has
/// opened. For a background thread: it only reads the notebook, and of its pages just the
/// one. Null if it can't be read.
QImage ofUnopened(const QString& bundlePath, int width, qreal dpr);

/// A notebook as it was at a point of its history.
class Version {
public:
    Version(const NotebookHistory& history, const QString& notebookId, const QString& bundlePath, qint64 point);

    /// The ids of its pages, in order.
    const QStringList& pages() const { return m_pages; }
    QPixmap page(const QString& id, int width, qreal dpr) const;
    QPixmap canvas(QPointF center, qreal extent, int width, qreal dpr) const;

private:
    std::unique_ptr<Document> open(const QString& folder, const char* list, const QJsonArray& entries) const;

    NotebookHistory m_history;
    QString m_bundle;
    qint64 m_point;
    QJsonObject m_main;
    QJsonObject m_view;
    QStringList m_pages;
};

} // namespace NotebookPreview

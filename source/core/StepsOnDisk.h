#pragma once

// ============================================================================
// StepsOnDisk - a step of the history that goes through a whole notebook
// ============================================================================
// To tidy a notebook of a thousand pages is one step to undo. All of its ink, before and
// after, would be far too much for memory, so each page's part is written into a file
// without a name, which is gone with the step, or with the app.
// ============================================================================

#include "Document.h"

#include <QSet>
#include <QString>
#include <QTemporaryFile>
#include <QVector>

#include <vector>

struct UndoAction;

class StepsOnDisk {
public:
    StepsOnDisk();

    /// Keeps a RemakeInk of one page, or of some tiles. False: the disk is full.
    bool append(const UndoAction& action);
    int count() const { return int(m_parts.size()); }
    UndoAction read(int part);
    QString page(int part) const { return m_parts[size_t(part)].page; }              ///< UUID. Empty for a canvas
    const QVector<Document::TileCoord>& tiles(int part) const { return m_parts[size_t(part)].tiles; }

    /// Nothing more is added to it: it was undone.
    bool isClosed = false;
    /// Strokes that were drawn or changed since it began. They stay as they are, for the
    /// steps that know them.
    QSet<QString> changedSince;

private:
    struct Part {
        QString page;
        QVector<Document::TileCoord> tiles;
        qint64 at = 0, size = 0;
    };
    std::vector<Part> m_parts;
    QTemporaryFile m_file;
};

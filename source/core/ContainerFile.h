#pragma once

// ============================================================================
// ContainerFile - a page or tile read from a bundle, not yet in the document
// ============================================================================
// Loading has two halves. read() does what takes long (disk, JSON, strokes,
// image decoding), needs only the request and runs on any thread. Then
// Document::adopt() makes the page of it, on the GUI thread.
// ============================================================================

#include "NotebookIndex.h"
#include "../layers/VectorLayer.h"

#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QString>

#include <memory>
#include <utility>
#include <vector>

/// What to read. From Document::pageRequest() or tileRequest().
struct ContainerRequest {
    QString bundlePath;
    QString uuid;                 ///< Pages; empty for tiles
    std::pair<int, int> tile;
    quint64 bundleWrites = 0;     ///< Document's count when this was made

    bool isPage() const { return !uuid.isEmpty(); }
    bool sameContainer(const ContainerRequest& o) const
    {
        return bundlePath == o.bundlePath && uuid == o.uuid && (isPage() || tile == o.tile);
    }
    /// Without the ".json" or ".ocr.json" at the end.
    QString pathStem() const;
};

struct ContainerFile {
    enum class Status {
        Ok,
        Missing,   ///< No file
        Broken,    ///< Damaged, or cannot be opened. See error
    };
    Status status = Status::Missing;
    QString error;
    NotebookIndex::Stamp stamp;                       ///< From before it was read
    QJsonObject json;                                 ///< Without "layers"
    std::vector<std::unique_ptr<VectorLayer>> layers;
    QHash<QString, QImage> images;                    ///< Decoded, by file path
    QJsonObject ocr;                                  ///< The sidecar; empty if none

    /// @p withImages: also the pictures of its objects, which take the longest
    static ContainerFile read(const ContainerRequest& request, bool withImages = true);

    /// What is in a file besides "layers", in a fraction of the time. @p ok is false
    /// if it is damaged.
    static QJsonObject withoutStrokes(const QByteArray& data, bool& ok);
};

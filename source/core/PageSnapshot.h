#pragma once

// ============================================================================
// PageSnapshot - a page or tile as it is at one moment, to be written later
// ============================================================================
// Making one is cheap: strokes are shared with the page until one of the two is
// changed. The JSON, which is most of the work of saving, is made by toData(), on
// any thread and while the page goes on being changed.
//
// The opposite direction is ContainerFile.
// ============================================================================

#include "Page.h"

#include <utility>

class PageSnapshot {
public:
    /// @p forOldFormat: the notebook isn't upgraded yet, so 1.x has to understand
    /// the file as well.
    static PageSnapshot ofPage(const Page& page, bool forOldFormat = false);
    /// Tiles leave to the notebook what it knows about their layers.
    static PageSnapshot ofTile(const Page& tile, std::pair<int, int> coord, bool forOldFormat = false);
    /// A tile with nothing on it any more. Its file stays for a while, as it says what
    /// was deleted there: somebody may draw there again, here or on another device.
    static PageSnapshot ofEmptyTile(const Page::FileState& state, std::pair<int, int> coord);

    /// The file. Counts as a change of the page: afterwards, it is to get fileState().
    QByteArray toData();
    const Page::FileState& fileState() const { return m_state; }

    /// The .ocr.json next to it. Empty if there is nothing to keep.
    bool hasOcr() const;
    QByteArray ocrToData() const;

private:
    PageSnapshot() = default;
    explicit PageSnapshot(const Page& page);

    struct Layer {
        QString id;
        QJsonObject properties;
        QVector<VectorStroke> strokes;
        bool listed = true;  ///< See Page::unlistedLayers
    };
    void add(const VectorLayer& layer, const QJsonObject& properties, bool listed);

    QJsonObject m_json;  ///< Everything but the layers and the file state
    std::vector<Layer> m_layers;
    bool m_isTile = false;
    QStringList m_objectIds;
    QHash<QString, QJsonObject> m_cameAs;  ///< See Page::FileContent
    Page::FileState m_state;

    QVector<OcrTextBlock> m_ocrBlocks;
    QSet<QString> m_ocrSuppressed;
    QSet<QString> m_ocrDismissed;
};

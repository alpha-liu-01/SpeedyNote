#pragma once

#include "TextBoxObject.h"
#include "../ocr/OcrTextBlock.h"

#include <QVector>
#include <memory>

class Page;

class OcrTextObject : public TextBoxObject {
public:
    QVector<QString> sourceStrokeIds;
    float confidence = 0.0f;
    QString engineId;
    bool ocrDirty = false;
    bool ocrLocked = false;
    bool showConfidence = false;
    bool ocrSnapEnabled = false;
    bool ocrCjkGridMode = false;
    int ocrGridSpacing = 32;
    QVector<OcrTextBlock::WordSegment> wordSegments;

    OcrTextObject() { visible = false; showBorder = false; }

    QString type() const override { return QStringLiteral("ocr_text"); }
    void render(QPainter& painter, qreal zoom) const override;
    size_t pictureKey() const override;
    QRectF pictureBounds() const override;
    /// Words with places of their own are not turned.
    qreal pictureRotation() const override
    {
        return wordSegments.isEmpty() || ocrLocked ? rotation : 0.0;
    }
    std::unique_ptr<InsertedObject> pictureCopy() const override;
    /// Only locked text, which was placed on purpose; the rest is a view of the ink.
    std::unique_ptr<InsertedObject> exportCopy(bool darken) const override;
    QJsonObject toJson() const override;
    void loadFromJson(const QJsonObject& obj) override;

    static std::unique_ptr<OcrTextObject> createFromBlock(
        const OcrTextBlock& block,
        const QColor& strokeColor = QColor(60, 60, 60),
        bool darkMode = false);

    /**
     * @brief Base font size, in document units, matching the rendered glyphs.
     *
     * OCR objects are geometry-driven: the renderer derives a pixel size from
     * each word segment's height. Converting to a user text box needs a single
     * authoritative base size instead, so take the median segment height (the
     * block rectangle when there is no segment geometry) through the same 0.75
     * factor the renderer uses, then clamp it to a usable range.
     */
    qreal estimateBaseFontSize() const;

    /**
     * @brief Compute the dominant stroke color from a page's vector layers.
     * @param page The page containing strokes.
     * @param strokeIds IDs of strokes to sample.
     * @return The most common color, or dark gray if none found.
     */
    static QColor dominantStrokeColor(const Page* page,
                                      const QVector<QString>& strokeIds);

    /**
     * @brief Determine the layer affinity from source strokes.
     * @param page The page containing strokes organized by layer.
     * @param strokeIds IDs of source strokes for an OCR text block.
     * @return Layer affinity value (layerIndex - 1), or -1 if no strokes found.
     */
    static int resolveLayerAffinity(const Page* page,
                                    const QVector<QString>& strokeIds);

protected:
    bool knowsField(const QString& name) const override;

private:
    void drawLockBadge(QPainter& painter, const QRectF& rect) const;
    /// Wavy amber/red underline along the bottom of @p rect when confidence is
    /// below the warn threshold. No-op otherwise; callers gate on showConfidence.
    void drawConfidenceUnderline(QPainter& painter, const QRectF& rect, qreal zoom) const;
};

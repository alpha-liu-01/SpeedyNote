#pragma once

// ============================================================================
// UnknownObject - an object of a type that only a newer version knows
// ============================================================================
// It keeps everything it was read with, and stays in the notebook. All types
// have the same frame (position, size, layer, ...), and whatever is inside is
// relative to it, so this can still be moved, copied and deleted. Not resized
// or rotated: what is inside may not follow.
//
// It shows the picture that the newer version stored with it ("preview", a file
// of the notebook), or else a grey frame.
// ============================================================================

#include "InsertedObject.h"

#include <QImage>

class UnknownObject : public InsertedObject {
public:
    explicit UnknownObject(const QString& type) : m_type(type) {}

    void render(QPainter& painter, qreal zoom) const override;
    QString type() const override { return m_type; }
    void loadFromJson(const QJsonObject& obj) override;
    bool hasHandles() const override { return false; }

    bool loadAssets(const QString& bundlePath) override;
    bool isAssetLoaded() const override { return m_previewFile.isEmpty() || hasPreview(); }

    size_t pictureKey() const override;
    std::unique_ptr<InsertedObject> pictureCopy() const override;
    /// Without a picture there is nothing to show outside the app.
    std::unique_ptr<InsertedObject> exportCopy(bool darken) const override;

    bool hasPreview() const { return !m_preview.isNull(); }
    void setPreview(const QImage& preview) { m_preview = preview; }
    /// Empty if there is none
    QString previewPath(const QString& bundlePath) const
    {
        return m_previewFile.isEmpty() ? QString() : bundlePath + QLatin1Char('/') + m_previewFile;
    }

    /// The preview's file in the notebook; empty if there is none.
    static QString previewFile(const QJsonObject& obj);

protected:
    QStringList ownAssets() const override;

private:
    QString m_type;
    QString m_previewFile;
    QImage m_preview;   ///< Not a pixmap: it is also drawn on other threads
};

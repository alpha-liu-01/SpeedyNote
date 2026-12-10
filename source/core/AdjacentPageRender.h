#pragma once

#include "Document.h"

#include <atomic>
#include <memory>

class QThreadPool;

// Speculative, read-only rendering. The worker receives no live document,
// page, widget, or pixmap pointers and cannot populate the precise caches.
namespace AdjacentPageRender {

struct Layer {
    bool visible;
    qreal opacity;
    QVector<VectorStroke> strokes;
};

struct Object {
    QJsonObject data;
    QByteArray encodedImage;
};

struct Request {
    QSize pixels; // Physical pixels for the entire page
    QSizeF pageSize;
    QString pageFile;
    QString bundlePath;
    Page::BackgroundType background = Page::BackgroundType::None;
    QColor paper;
    QColor grid;
    int gridSpacing = 32;
    int lineSpacing = 32;
    int pdfPage = -1;
    QString pdfSourceId;
    PdfSource pdf;
    bool pdfDark = false;
    bool invertImages = false;
    QVector<Layer> layers;
    QVector<Object> objects;
    std::shared_ptr<std::atomic_bool> cancelled;
};

// Edgeless overview for one bounded document-space region. Tiles keep their
// own origin; only the final viewport-sized image is allocated for the region.
struct CanvasRequest {
    struct Tile {
        QPointF origin;
        Request content;
    };
    QSize pixels;
    QRectF bounds;
    Request defaults;
    QVector<LayerDefinition> layers;
    QVector<Tile> tiles;
};

bool captureCanvas(const Document& doc, CanvasRequest& request);
QImage renderCanvas(CanvasRequest request);

// Bounded, copy-on-write capture only (no I/O or rendering).
QSize fitRasterSize(QSizeF pageSize, QSizeF viewportPixels);
bool capture(const Document& doc, int index, Request& request);
QImage render(Request request);
QThreadPool* pool();

}

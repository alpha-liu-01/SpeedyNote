#pragma once

// ============================================================================
// PagePicture - a small picture of a page, drawn in the background
// ============================================================================
// of() notes on the main thread what is on the page, without reading a file or copying a
// stroke. draw() can then run on any thread, while the page goes on being changed. A page
// that isn't loaded is read there, too, and doesn't get into the document's memory.
// ============================================================================

#include "../core/ContainerFile.h"
#include "../core/DarkPaper.h"
#include "../core/PageBackground.h"

#include <QColor>
#include <QImage>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>

class Document;
class Page;
class QPainter;

class PagePicture {
public:
    struct Look {
        DarkMode dark;              ///< What is darkened
        bool invertImages = false;  ///< Those in a darkened PDF as well
        bool operator!=(const Look& other) const { return dark != other.dark || invertImages != other.invertImages; }
    };

    /// @p pixels: how large it will be. The page is fitted in, so it should have its shape.
    static PagePicture of(const Document& document, int index, QSize pixels, Look look);

    /// Null if the page can't be read, or @p stop is set before that was done.
    QImage draw(const std::atomic_bool& stop);
    /// From its file, with its pictures. Null: it can't be read, or @p stop is set.
    /// @p make: for tiles, whose files don't have all (Document::tileMaker())
    using Make = std::function<std::unique_ptr<Page>(ContainerFile&& file, const QString& bundlePath)>;
    static std::unique_ptr<Page> read(const ContainerRequest& file, const std::atomic_bool& stop, const Make& make = {});
    /// What lies on that layer; -1: below all of them. @p turned: see PaperLook.
    /// @p asks: not if the page hides it
    static void drawObjects(QPainter& painter, const Page& page, int layer, bool turned, bool asks = true);
    /// Returns when no file of a page is being read. Windows can't move a notebook then.
    static void waitForFiles();

private:
    struct Layer {
        bool visible = true;
        qreal opacity = 1.0;
        QVector<VectorStroke> strokes;
        QImage objects;  ///< Those that lie on it
    };
    void lookAt(const Page& page);
    void takeObjects(const Page& page);
    bool drawPdf(QPainter& painter) const;

    QSize m_pixels;
    QSizeF m_page;
    Look m_look;

    QColor m_paper = Qt::white;  ///< As it is shown
    PaperLook m_shown;
    PageBackground::Style m_style;
    QString m_pdf;       ///< Its file. Empty: none, or it is missing
    int m_pdfPage = -1;  ///< In that file

    QImage m_below;      ///< Objects under all layers
    QVector<Layer> m_layers;

    bool m_read = false;  ///< The page isn't loaded, and has this file
    ContainerRequest m_file;
};

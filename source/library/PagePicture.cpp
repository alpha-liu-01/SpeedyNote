// ============================================================================
// PagePicture - Implementation
// ============================================================================

#include "PagePicture.h"

#include "../core/DarkModeUtils.h"
#include "../core/Document.h"
#include "../core/Page.h"
#include "../layers/VectorLayer.h"
#include "../objects/InsertedObject.h"
#include "../pdf/PdfProvider.h"
#include "../pdf/ThreadPdfProviders.h"

#include <QPainter>
#include <QReadWriteLock>

#include <algorithm>

namespace {
QReadWriteLock s_reading;

/// Text that was recognized lies over the writing, and is only noise in a small picture.
bool isSeen(const InsertedObject& object) { return object.visible && object.type() != QLatin1String("ocr_text"); }

qreal scaleFor(QSize pixels, QSizeF page)
{
    return qMin(pixels.width() / page.width(), pixels.height() / page.height());
}

QImage emptyImage(QSize pixels)
{
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    return image;
}

void prepare(QPainter& painter, qreal scale)
{
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.scale(scale, scale);
}
} // namespace

PagePicture PagePicture::of(const Document& document, int index, QSize pixels, Look look)
{
    PagePicture picture;
    picture.m_pixels = pixels.expandedTo(QSize(1, 1));
    picture.m_look = look;
    picture.m_page = document.pageSizeAt(index);
    if (picture.m_page.isEmpty()) {
        picture.m_page = QSizeF(816, 1056);
    }

    QString source;
    int pdfPage = -1;
    if (document.isPageLoaded(index)) {
        const Page& page = *document.page(index);
        picture.lookAt(page);
        if (page.backgroundType == Page::BackgroundType::PDF) {
            source = page.pdfSourceId;
            pdfPage = page.pdfPageNumber;
        }
        for (int i = 0; i < page.layerCount(); ++i) {
            const VectorLayer* layer = page.layer(i);
            picture.m_layers.append({layer->visible, layer->opacity, layer->strokes(), {}});
        }
        picture.takeObjects(page);
    } else {
        picture.m_shown = PaperLook::ofPaper(document.defaultBackgroundColor, look.dark);
        picture.m_paper = picture.m_shown.turned ? DarkPaper::paper(document.defaultBackgroundColor) : document.defaultBackgroundColor;
        picture.m_style = PageBackground::Style::ofNewPages(document, picture.m_shown);
        if (!document.pdfBindingWithoutLoading(index, source, pdfPage)) {
            pdfPage = -1;
        }
        picture.m_read = document.pageNeedsFile(index);
        picture.m_file = document.pageRequest(index);
    }
    if (pdfPage >= 0 && document.providerForSource(source)) {
        picture.m_pdfPage = document.resolveSourcePageIndex(source, pdfPage);
        picture.m_pdf = document.pdfPathForSource(source);
    }
    return picture;
}

void PagePicture::lookAt(const Page& page)
{
    m_shown = PaperLook::of(page, m_look.dark);
    m_paper = m_shown.turned ? DarkPaper::paper(page.backgroundColor) : page.backgroundColor;
    m_style = PageBackground::Style::of(page, m_shown);
}

/// They have pixmaps and documents of their own, which no other thread may use.
void PagePicture::takeObjects(const Page& page)
{
    if (std::none_of(page.objects.cbegin(), page.objects.cend(), [](const auto& object) { return isSeen(*object); })) {
        return;
    }
    const auto take = [&](int layer) {
        const auto there = page.objectsByAffinity.find(layer);
        if (there == page.objectsByAffinity.cend()
            || std::none_of(there->second.cbegin(), there->second.cend(), [](const InsertedObject* o) { return isSeen(*o); })) {
            return QImage();
        }
        QImage image = emptyImage(m_pixels);
        QPainter painter(&image);
        prepare(painter, scaleFor(m_pixels, m_page));
        drawObjects(painter, page, layer, m_shown.turned);
        return image;
    };
    m_below = take(-1);
    for (int i = 0; i < m_layers.size(); ++i) {
        m_layers[i].objects = take(i);
    }
}

void PagePicture::drawObjects(QPainter& painter, const Page& page, int layer, bool turned, bool asks)
{
    // Those of layer 0 belong to the one above it, and are hidden with that
    if (const VectorLayer* owner = page.layer(layer + 1); asks && owner && !owner->visible) {
        return;
    }
    const auto there = page.objectsByAffinity.find(layer);
    if (there == page.objectsByAffinity.cend()) {
        return;
    }
    std::vector<InsertedObject*> objects = there->second;
    std::sort(objects.begin(), objects.end(), [](const auto* a, const auto* b) { return a->zOrder < b->zOrder; });
    for (const InsertedObject* object : objects) {
        if (isSeen(*object)) {
            object->shown(turned).render(painter, 1.0);
        }
    }
}

bool PagePicture::drawPdf(QPainter& painter) const
{
    if (m_pdf.isEmpty() || m_pdfPage < 0) {
        return false;
    }
    const ThreadPdfProviders::Use use;
    PdfProvider* pdf = ThreadPdfProviders::get(m_pdf);
    if (!pdf || !pdf->isValid()) {
        return false;
    }
    const qreal dpi = scaleFor(m_pixels, m_page) * 96.0;
    QImage image = pdf->renderPageToImage(m_pdfPage, dpi);
    if (!image.isNull() && m_look.dark.pdf) {
        DarkModeUtils::invertImageLightness(image, m_look.invertImages ? QVector<QRect>() : pdf->imageRegions(m_pdfPage, dpi));
    }
    pdf->trimStore();
    if (image.isNull()) {
        return false;
    }
    image.setDevicePixelRatio(1.0);
    painter.drawImage(QRectF(QPointF(), m_page), image);
    return true;
}

void PagePicture::waitForFiles() { const QWriteLocker done(&s_reading); }

std::unique_ptr<Page> PagePicture::read(const ContainerRequest& request, const std::atomic_bool& stop, const Make& make)
{
    const QReadLocker reading(&s_reading);
    if (stop) {
        return nullptr;
    }
    ContainerFile file = ContainerFile::read(request);
    if (file.status != ContainerFile::Status::Ok) {
        return nullptr;
    }
    if (make) {
        return make(std::move(file), request.bundlePath);
    }
    std::unique_ptr<Page> page = Page::fromJson(file.json, std::move(file.layers));
    if (page) {
        page->loadImages(request.bundlePath, file.images);
    }
    return page;
}

QImage PagePicture::draw(const std::atomic_bool& stop)
{
    std::unique_ptr<Page> page;
    if (m_read) {
        page = read(m_file, stop);
        if (!page) {
            return QImage();
        }
        lookAt(*page);
    }
    QImage image = emptyImage(m_pixels);
    QPainter painter(&image);
    prepare(painter, scaleFor(m_pixels, m_page));
    const QRectF paper(QPointF(), m_page);
    painter.setClipRect(paper);
    if (!drawPdf(painter)) {
        PageBackground::paintPaper(painter, paper, m_paper, m_style, 1.0);
    }

    const auto lay = [&painter](const QImage& objects) {
        if (!objects.isNull()) {
            painter.save();
            painter.resetTransform();
            painter.drawImage(0, 0, objects);
            painter.restore();
        }
    };
    const auto write = [&painter, turned = m_shown.turned](bool visible, qreal opacity, const QVector<VectorStroke>& strokes) {
        if (visible) {
            painter.setOpacity(opacity);
            for (const VectorStroke& stroke : strokes) {
                VectorLayer::renderStroke(painter, stroke, turned);
            }
            painter.setOpacity(1.0);
        }
    };
    if (page) {
        drawObjects(painter, *page, -1, m_shown.turned);
        for (int i = 0; i < page->layerCount(); ++i) {
            const VectorLayer* layer = page->layer(i);
            write(layer->visible, layer->opacity, layer->strokes());
            drawObjects(painter, *page, i, m_shown.turned);
        }
    } else {
        lay(m_below);
        for (const Layer& layer : m_layers) {
            write(layer.visible, layer.opacity, layer.strokes);
            lay(layer.objects);
        }
    }
    return image;
}

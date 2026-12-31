// ============================================================================
// PagePictures - Implementation
// ============================================================================

#include "PagePictures.h"

#include "../../core/Document.h"

#include <QMetaObject>
#include <QPainter>
#include <QQuickAsyncImageProvider>
#include <QQuickTextureFactory>
#include <QThread>

#include <utility>

namespace {
constexpr int kDeliverMs = 8;
constexpr int kKeptKiB = (sizeof(void*) >= 8 ? 64 : 24) * 1024;
constexpr int kMostPixels = 2000;

/// Rounded here, because Qt Quick clips only to rectangles.
QImage rounded(const QImage& picture, qreal corner)
{
    if (picture.isNull() || corner <= 0) {
        return picture;
    }
    QImage image(picture.size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QBrush(picture));
    painter.drawRoundedRect(QRectF(QPointF(), QSizeF(image.size())), corner, corner);
    return image;
}
} // namespace

/// Lives in the engine's thread for pictures. The engine deletes it after finished().
class PagePictures::Answer final : public QQuickImageResponse {
public:
    QQuickTextureFactory* textureFactory() const override { return QQuickTextureFactory::textureFactoryForImage(image); }
    void cancel() override { cancelled = true; }

    QImage image;
    std::atomic_bool cancelled = false;
};

class PagePictures::Provider final : public QQuickAsyncImageProvider {
public:
    explicit Provider(PagePictures* pictures) : m_pictures(pictures) {}
    QQuickImageResponse* requestImageResponse(const QString& id, const QSize& size) override
    {
        auto* answer = new Answer;
        QMetaObject::invokeMethod(m_pictures, [pictures = m_pictures, answer, id, size] { pictures->want(answer, id, size); },
                                  Qt::QueuedConnection);
        return answer;
    }

private:
    PagePictures* m_pictures;
};

PagePictures::PagePictures(QObject* parent)
    : QObject(parent)
    , m_kept(kKeptKiB)
    , m_left(std::make_shared<std::atomic_bool>(false))
{
    // One processor stays free for the canvas, also where there are only two
    m_threads.setMaxThreadCount(qBound(1, QThread::idealThreadCount() / 3, 3));
    m_threads.setThreadPriority(QThread::LowPriority);
    m_deliver.setInterval(kDeliverMs);
    connect(&m_deliver, &QTimer::timeout, this, &PagePictures::deliver);
}

PagePictures::~PagePictures()
{
    *m_left = true;
    m_threads.waitForDone();
}

QQuickAsyncImageProvider* PagePictures::provider() { return new Provider(this); }

void PagePictures::setDocument(Document* document)
{
    if (m_document != document) {
        dropAll();
        m_document = document;
        m_notebook = document ? document->sessionId() : QString();
    }
}

void PagePictures::leave(const Document* document)
{
    if (document && m_document == document) {
        *m_left = true;
        m_left = std::make_shared<std::atomic_bool>(false);
        PagePicture::waitForFiles();
        setDocument(nullptr);
    }
}

void PagePictures::setPaused(bool paused)
{
    if (m_paused != paused) {
        m_paused = paused;
        next();
    }
}

void PagePictures::dropAll()
{
    for (const Wanted& wanted : std::exchange(m_wanted, {})) {
        finish(wanted.answer, QImage());
    }
}

void PagePictures::want(Answer* answer, const QString& id, QSize pixels)
{
    if (const QImage* kept = m_kept.object(id + QLatin1Char('/') + QString::number(pixels.width()))) {
        finish(answer, *kept);
        return;
    }
    m_wanted.append({answer, id, pixels.boundedTo(QSize(kMostPixels, kMostPixels))});
    next();
}

void PagePictures::next()
{
    while (!m_paused && m_running < m_threads.maxThreadCount() && !m_wanted.isEmpty()) {
        const Wanted wanted = m_wanted.takeLast();
        const QStringList part = wanted.id.split(QLatin1Char('/'));
        const int index = m_document && part.value(0) == m_notebook ? m_document->pageIndexByUuid(part.value(1)) : -1;
        if (wanted.answer->cancelled || index < 0 || wanted.pixels.isEmpty()) {
            finish(wanted.answer, QImage());
            continue;
        }
        // The page fits into the picture that was asked for
        const QSizeF page = m_document->pageSizeAt(index);
        const QSize pixels = page.isEmpty() ? wanted.pixels
            : page.scaled(wanted.pixels, Qt::KeepAspectRatio).toSize().expandedTo(QSize(1, 1));
        const qreal corner = qBound(0, part.value(3).toInt(), 500) * pixels.width() / 1000.0;
        ++m_running;
        ++m_drawn;
        m_threads.start([this, wanted, corner, left = m_left, picture = PagePicture::of(*m_document, index, pixels, m_look)]() mutable {
            const QImage image = rounded(picture.draw(*left), corner);
            QMetaObject::invokeMethod(this, [this, wanted, image] {
                --m_running;
                if (!image.isNull()) {
                    m_kept.insert(wanted.id + QLatin1Char('/') + QString::number(wanted.pixels.width()), new QImage(image),
                                  int(image.sizeInBytes() / 1024) + 1);
                }
                finish(wanted.answer, image);
                next();
            }, Qt::QueuedConnection);
        });
    }
}

void PagePictures::finish(Answer* answer, const QImage& image)
{
    m_ready.append({answer, image});
    if (!m_deliver.isActive()) {
        m_deliver.start();
    }
}

void PagePictures::deliver()
{
    while (!m_ready.isEmpty()) {
        const Ready ready = m_ready.takeFirst();
        const bool seen = !ready.answer->cancelled && !ready.image.isNull();
        ready.answer->image = ready.image;
        if (ready.image.isNull() && !ready.answer->cancelled) {  // else Qt has no texture, and says so each time
            ready.answer->image = QImage(1, 1, QImage::Format_ARGB32_Premultiplied);
            ready.answer->image.fill(Qt::transparent);
        }
        emit ready.answer->finished();  // it may be gone now
        if (seen) {
            return;
        }
    }
    m_deliver.stop();
}

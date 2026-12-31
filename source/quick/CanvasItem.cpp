// ============================================================================
// CanvasItem - Implementation
// ============================================================================

#include "CanvasItem.h"

#include "QuickFrames.h"
#include "QuickInput.h"
#include "WordEditor.h"
#include "../core/DocumentViewport.h"
#include "../viewport/CanvasChoice.h"
#include "../viewport/CanvasSurface.h"
#include "../viewport/gpu/GpuCanvasRenderer.h"

#include <QAccessible>
#include <QCoreApplication>
#include <QFileDialog>
#include <QGuiApplication>
#include <QPaintEngine>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QScreen>
#include <QTimer>
#include <QtQml/qqml.h>
#include <QtQuick/private/qquickaccessibleattached_p.h>

#include <rhi/qrhi.h>

namespace {

/// Translated together with the canvas, from before the hosts existed.
QString text(const char* source)
{
    return QCoreApplication::translate("DocumentViewport", source);
}

} // namespace

// ============================================================================
// With the GPU
// ============================================================================

class CanvasItem::Surface final : public CanvasSurface, public QuickFrames::Part {
public:
    explicit Surface(CanvasItem* item)
        : m_item(item)
    {
        // From a worker thread
        m_renderer.setBackground([item] {
            QMetaObject::invokeMethod(item, [item] {
                if (item->m_surface) {
                    item->m_surface->requestFrame();
                }
            }, Qt::QueuedConnection);
        });
    }

    ~Surface() override
    {
        leave();
        m_item->m_surface = nullptr;
    }

    void enter(QQuickWindow* window)
    {
        m_frames = QuickFrames::of(window);
        m_frames->add(this);
    }

    void leave()
    {
        if (m_frames) {
            m_frames->remove(this);
        }
        m_frames = nullptr;
        m_renderer.releaseResources();
    }

    // ----- CanvasSurface -----
    CanvasRenderer& renderer() override { return m_renderer; }
    QWindow* frameWindow() override { return m_item->window(); }

    void requestFrame() override
    {
        if (m_frames && m_item->m_shown && !m_failed) {
            m_frames->request();
        }
    }

    QString backendName() const override
    {
        QRhi* rhi = m_item->window() ? m_item->window()->rhi() : nullptr;
        return rhi ? QStringLiteral("GPU / %1, in Qt Quick / %2")
                         .arg(QLatin1String(rhi->backendName()),
                              QString::fromUtf8(rhi->driverInfo().deviceName))
                   : QStringLiteral("GPU");
    }

    QImage grabFrame() override
    {
        if (!m_item->m_shown || m_failed) {
            return QImage();
        }
        const QImage all = m_item->window()->grabWindow();
        return all.copy(m_item->pixels(all.devicePixelRatio()));
    }

    // ----- QuickFrames::Part -----
    QColor color() const override { return m_item->m_color; }
    void releaseGraphics() override { m_renderer.releaseResources(); }

    void prepareFrame(RenderTarget target) override
    {
        if (!onFrame || m_failed || !m_item->m_shown || m_item->m_size.isEmpty()) {
            return;
        }
        target.part = m_item->pixels(target.dpr);
        onFrame(target);
        if (m_renderer.failed()) {
            fail(QStringLiteral("the GPU does not take the shaders"));
            return;
        }
        if (m_renderer.needsFrame()) {
            QTimer::singleShot(0, m_item, [item = m_item] {
                if (item->m_surface) {
                    item->m_surface->requestFrame();
                }
            });
        }
    }

    void noGraphics() override { fail(QStringLiteral("Qt Quick has no GPU")); }

private:
    void fail(const QString& why)
    {
        if (!m_failed) {
            m_failed = true;
            if (onFailed) {
                onFailed(why);
            }
        }
    }

    CanvasItem* m_item;
    QPointer<QuickFrames> m_frames;
    GpuCanvasRenderer m_renderer;
    bool m_failed = false;
};

// ============================================================================
// Text on the page
// ============================================================================

CanvasWordEditor* CanvasItem::wordEditor() { return &words(); }

WordEditor& CanvasItem::words()
{
    if (!m_words) {
        m_words = new WordEditor(this);
        connect(m_words, &WordEditor::openChanged, this, &CanvasItem::wordsOpened);
    }
    return *m_words;
}

bool CanvasItem::isTyping() const { return m_words && m_words->isOpen(); }

bool CanvasItem::isInput(const QQuickItem* item) const { return m_words && item == m_words->input(); }

/// To the text, if one is being written: moving the page or closing a sheet doesn't end that.
void CanvasItem::focusCanvas()
{
    if (isTyping()) {
        m_words->takeFocus();
    } else {
        forceActiveFocus(Qt::OtherFocusReason);
#if QT_CONFIG(accessibility)
        if (QAccessible::isActive()) {
            // Not said by Qt after the text that had it was hidden
            QAccessibleEvent now(this, QAccessible::Focus);
            QAccessible::updateAccessibility(&now);
        }
#endif
    }
}

void CanvasItem::fingerTap(const QPointF& pos)
{
    if (taps.tap && taps.tap(pos, true)) {
        return;
    }
    m_viewport->fingerTap(pos);
}

bool CanvasItem::fingerHold(const QPointF& pos) { return !isTyping() && m_viewport->fingerHold(pos); }

// ============================================================================
// Menus and questions
// ============================================================================

void CanvasItem::showMenu(const CanvasMenu& menu, const QPoint& globalPos, bool dark)
{
    m_menu = menu;
    QVariantList entries;
    for (const CanvasMenu::Entry& entry : menu.entries) {
        entries.append(QVariantMap{{QStringLiteral("text"), entry.text},
                                   {QStringLiteral("enabled"), entry.enabled}});
    }
    emit menuRequested(entries, mapFromGlobal(QPointF(globalPos)), dark);
}

void CanvasItem::chooseFromMenu(int index)
{
    const CanvasMenu menu = std::exchange(m_menu, {});
    if (index >= 0 && index < menu.entries.size() && menu.entries[index].enabled
        && menu.entries[index].act) {
        menu.entries[index].act();
    }
}

void CanvasItem::askForText(const QString& title, const QString& label,
                            std::function<void(const QString&)> done)
{
    m_textWanted = std::move(done);
    emit textRequested(title, label);
}

void CanvasItem::answerText(const QString& text)
{
    if (const auto done = std::exchange(m_textWanted, nullptr)) {
        done(text);
    }
}

void CanvasItem::askForImage(std::function<void(const QString&)> done)
{
    if (!nextImage.isEmpty()) {
        done(std::exchange(nextImage, {}));
        return;
    }
    auto* dialog = new QFileDialog(
        nullptr, text(QT_TRANSLATE_NOOP("DocumentViewport", "Insert Image")), QString(),
        text(QT_TRANSLATE_NOOP("DocumentViewport", "Images (*.png *.jpg *.jpeg *.bmp *.gif *.webp);;All Files (*)")));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::ExistingFile);
    dialog->setWindowModality(Qt::ApplicationModal);
    m_choosingImage = true;
    connect(dialog, &QFileDialog::finished, this, [this, dialog, done](int result) {
        m_choosingImage = false;
        done(result == QDialog::Accepted ? dialog->selectedFiles().value(0) : QString());
    });
    if (window()) {
        dialog->winId();
        if (dialog->windowHandle()) {
            dialog->windowHandle()->setTransientParent(window()->parent() ? window()->parent() : window());
        }
    }
    dialog->show();
}

// ============================================================================
// The canvas
// ============================================================================

CanvasItem::CanvasItem(QQuickItem* parent)
{
    setFlag(ItemAcceptsDrops);  // pages from another notebook
#if QT_CONFIG(accessibility)
    // Or the system wouldn't get to know when the focus goes from the text back to the page, and Windows
    // would bring its keyboard again
    if (auto* said = qobject_cast<QQuickAccessibleAttached*>(qmlAttachedPropertiesObject<QQuickAccessibleAttached>(this))) {
        said->setRole(QAccessible::Canvas);
        said->setName(tr("Page"));
    }
#endif
    m_viewport = std::make_unique<DocumentViewport>(*this, this);
    // Before the tool gets the finger: this side's tools are the ones in the panel from now on
    connect(m_viewport.get(), &DocumentViewport::fingerBegins, this, [this] {
        if (isAside()) {
            focusCanvas();
            emit pressed();
        }
    });
    setParent(parent);
    setParentItem(parent);  // now, or it would miss that it gets a window
}

CanvasItem::~CanvasItem() = default;

void CanvasItem::registerTypes()
{
    qmlRegisterType<CanvasItem>("SpeedyNote", 1, 0, "CanvasItem");
}

void CanvasItem::setWriting(bool writing, bool withFinger)
{
    if (m_writing != writing) {
        m_writing = writing;
        m_moving = withFinger;
        emit writingChanged();
    }
}

void CanvasItem::setCanvasCursor(const QCursor& cursor)
{
    m_pointer = cursor;
    if (m_pointedAt) {
        setCursor(cursor);
    }
}

void CanvasItem::setPointedAt(bool pointedAt)
{
    if (m_pointedAt != pointedAt) {
        m_pointedAt = pointedAt;
        pointedAt ? setCursor(m_pointer) : unsetCursor();
    }
}

qreal CanvasItem::canvasDpr() const
{
    return m_window ? m_window->effectiveDevicePixelRatio() : qGuiApp->devicePixelRatio();
}

QScreen* CanvasItem::canvasScreen() const
{
    return m_window ? m_window->screen() : QGuiApplication::primaryScreen();
}

QObject* CanvasItem::canvasWindow() const { return m_window; }

bool CanvasItem::canvasWindowActive() const
{
    const QWindow* active = QGuiApplication::focusWindow();
    return active && m_window && (active == m_window || active == m_window->parent())
        && isVisible() && m_menu.entries.isEmpty() && !m_textWanted && !m_choosingImage;
}

bool CanvasItem::uiAt(const QPointF& pos) const
{
    if (!m_window) {
        return false;
    }
    const QuickInput* input = QuickInput::of(m_window);
    const QQuickItem* there = input->itemAt(mapToScene(pos));
    // A pinned card lies on the page like paper: fingers move both
    return there != this && !isInput(there) && input->canvasWithInputAt(mapToScene(pos)) != this;
}

QFont CanvasItem::canvasFont() const { return QGuiApplication::font(); }

void CanvasItem::setCanvasColor(const QColor& color)
{
    if (m_color != color) {
        m_color = color;
        if (m_window && !m_surface) {
            m_window->setColor(color);  // seen where a new size isn't painted yet
        }
        requestPaint(QRect(QPoint(), m_size));
    }
}

// ----- What happens to it -----

void CanvasItem::tell(QEvent::Type type)
{
    if (m_viewport) {
        QEvent event(type);
        m_viewport->hostEvent(&event);
    }
}

void CanvasItem::enterWindow(QQuickWindow* window)
{
    if (window == m_window) {
        return;
    }
    if (m_window) {
        disconnect(m_window, nullptr, this, nullptr);
    }
    if (m_surface) {
        m_surface->leave();
    }
    m_window = window;
    m_dirty = QRect(QPoint(), m_size);
    if (window) {
        QuickInput::of(window);
        if (m_surface) {
            m_surface->enter(window);
        } else {
            window->setColor(m_color);
        }
        connect(window, &QWindow::visibleChanged, this, &CanvasItem::updateShown);
        // After the fingers' movements were handled, before the items are drawn
        connect(window, &QQuickWindow::afterAnimating, this, &CanvasItem::followView);
        connect(window, &QWindow::screenChanged, this, [this] { tell(QEvent::ScreenChangeInternal); });
    }
    updateShown();
}

void CanvasItem::updateShown()
{
    const bool shown = isVisible() && m_window && m_window->isVisible();
    if (shown == m_shown || !m_viewport) {
        return;
    }
    m_shown = shown;
    if (shown) {
        QShowEvent event;
        m_viewport->hostEvent(&event);
        requestPaint(QRect(QPoint(), m_size));
    } else {
        QHideEvent event;
        m_viewport->hostEvent(&event);
    }
}

void CanvasItem::followView()
{
    if (!m_shown || !m_viewport) {
        return;
    }
    m_viewport->beginFrame();
    const DocumentViewport::ShownView view = m_viewport->shownView();
    const QRectF page = m_viewport->pageRect(m_viewport->currentPageIndex());
    if (view == DocumentViewport::ShownView{m_shownZoom, m_shownPan} && page == m_shownPage) {
        return;
    }
    m_shownZoom = view.zoom;
    m_shownPan = view.pan;
    m_shownPage = page;
    if (m_words) {
        m_words->follow();
    }
    emit shownMoved();
}

QPointF CanvasItem::onPage(int page, qreal x, qreal y) const
{
    const DocumentViewport::ShownView view{m_shownZoom, m_shownPan};
    return m_viewport ? view.map(m_viewport->pageRect(page).topLeft() + QPointF(x, y)) : QPointF();
}

void CanvasItem::itemChange(ItemChange change, const ItemChangeData& value)
{
    switch (change) {
        case ItemSceneChange:
            enterWindow(value.window);
            break;
        case ItemVisibleHasChanged:
            updateShown();
            break;
        case ItemDevicePixelRatioHasChanged:
            tell(QEvent::DevicePixelRatioChange);
            break;
        default:
            break;
    }
    QQuickItem::itemChange(change, value);
}

void CanvasItem::geometryChange(const QRectF& now, const QRectF& before)
{
    QQuickItem::geometryChange(now, before);
    const QSize size = now.size().toSize();
    if (size != m_size && m_viewport) {
        QResizeEvent event(size, m_size);
        m_size = size;
        m_viewport->hostEvent(&event);
        requestPaint(QRect(QPoint(), m_size));
    } else if (m_surface) {
        m_surface->requestFrame();
    }
}

void CanvasItem::focusInEvent(QFocusEvent* event) { m_viewport->hostEvent(event); }

void CanvasItem::focusOutEvent(QFocusEvent* event)
{
    if (m_viewport) {
        m_viewport->hostEvent(event);
    }
}

void CanvasItem::keyPressEvent(QKeyEvent* event) { event->setAccepted(m_viewport->hostEvent(event)); }
void CanvasItem::keyReleaseEvent(QKeyEvent* event) { event->setAccepted(m_viewport->hostEvent(event)); }
void CanvasItem::dragEnterEvent(QDragEnterEvent* event) { m_viewport->hostEvent(event); }
void CanvasItem::dragMoveEvent(QDragMoveEvent* event) { m_viewport->hostEvent(event); }
void CanvasItem::dragLeaveEvent(QDragLeaveEvent* event) { m_viewport->hostEvent(event); }
void CanvasItem::dropEvent(QDropEvent* event)
{
    if (isAside()) {
        emit touchedAside();  // or what is selected then would be on the other side
    }
    m_viewport->hostEvent(event);
}

// ============================================================================
// Without the GPU: the canvas is a picture
// ============================================================================

CanvasSurface* CanvasItem::createCanvasSurface()
{
    if (requestedCanvasBackend() != CanvasBackend::Gpu) {
        return nullptr;
    }
    GpuStartGuard::instance().starting();
    m_surface = new Surface(this);
    if (m_window) {
        m_surface->enter(m_window);
    }
    return m_surface;
}

void CanvasItem::requestPaint(const QRegion& region)
{
    if (m_surface) {
        m_surface->requestFrame();
        return;
    }
    m_dirty += region;
    if (m_painting) {
        QTimer::singleShot(0, this, [this] { paintSoon(); });
    } else {
        paintSoon();
    }
}

void CanvasItem::paintSoon()
{
    if (m_shown && !m_surface) {
        setFlag(ItemHasContents);
        update();
        QuickFrames::of(m_window)->request();
    }
}

void CanvasItem::paintInto(QPaintDevice* device)
{
    m_viewport->paint(device, QRect(QPoint(), m_size));
}

/// Whole ones, so that nothing is smeared with a scale like 125 %. What lies next to
/// the canvas ends where it begins.
QRect CanvasItem::pixels(qreal dpr) const
{
    const QPointF from = mapToScene(QPointF()) * dpr;
    const QPointF to = from + QPointF(m_size.width(), m_size.height()) * dpr;
    return {from.toPoint(), to.toPoint() - QPoint(1, 1)};
}

/// Paints what is dirty. False: there is nothing to show.
bool CanvasItem::paintPicture()
{
    const qreal dpr = canvasDpr();
    // Without a last one that is covered in part, as with a scale like 125 %: painted
    // over and over it would keep some of what was there. The window has its colour.
    const QSize size(int(m_size.width() * dpr + 0.001), int(m_size.height() * dpr + 0.001));
    if (size.isEmpty()) {
        return false;
    }
    if (m_picture.size() != size) {
        m_picture = QImage(size, QImage::Format_RGB32);
        m_dirty = QRect(QPoint(), m_size);
    }
    m_picture.setDevicePixelRatio(dpr);
    const QRect dirty = m_dirty.boundingRect() & QRect(QPoint(), m_size);
    m_dirty = QRegion();
    if (dirty.isEmpty()) {
        return true;
    }
    // Clipped to whole pixels, as Qt does it for widgets
    const QRect changed = QRectF(dirty.x() * dpr, dirty.y() * dpr, dirty.width() * dpr, dirty.height() * dpr)
                              .toAlignedRect() & m_picture.rect();
    const QRect around = QRectF(changed.x() / dpr, changed.y() / dpr, changed.width() / dpr, changed.height() / dpr)
                             .toAlignedRect();
    m_painting = true;
    m_picture.paintEngine()->setSystemClip(changed);
    m_viewport->paint(&m_picture, around);
    m_picture.paintEngine()->setSystemClip(QRegion());
    m_painting = false;
    if (!uploadPicture(changed)) {
        m_textureOwner = nullptr;
    }
    return true;
}

/// Only what has changed: on old computers sending all of it takes longer than painting.
bool CanvasItem::uploadPicture(const QRect& changed)
{
    QRhi* rhi = m_window->rhi();
    QRhiSwapChain* chain = m_window->swapChain();
    if (!rhi || !chain || !m_textureOwner || !m_texture || m_texture->pixelSize() != m_picture.size()) {
        return false;
    }
    QRect part = changed;
    if (!rhi->isFeatureSupported(QRhi::ImageDataStride)) {
        part.setLeft(0);  // whole rows
        part.setRight(m_picture.width() - 1);
    }
    // As plain bytes: a second QImage of it would make the next paint copy all of it
    const qsizetype stride = m_picture.bytesPerLine();
    const uchar* first = m_picture.constScanLine(part.y()) + 4 * part.x();
    QRhiTextureSubresourceUploadDescription bytes(QByteArray::fromRawData(
        reinterpret_cast<const char*>(first), (part.height() - 1) * stride + 4 * part.width()));
    bytes.setDataStride(quint32(stride));
    bytes.setSourceSize(part.size());
    bytes.setDestinationTopLeft(part.topLeft());
    QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();
    batch->uploadTexture(m_texture, QRhiTextureUploadEntry(0, 0, bytes));
    chain->currentFrameCommandBuffer()->resourceUpdate(batch);
    return true;
}

QSGNode* CanvasItem::updatePaintNode(QSGNode* old, UpdatePaintNodeData*)
{
    auto* node = static_cast<QSGImageNode*>(old);
    if (m_surface || !m_shown || !paintPicture()) {
        delete node;
        m_textureOwner = nullptr;
        return nullptr;
    }
    if (!node) {
        node = m_window->createImageNode();
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Nearest);
        m_textureOwner = nullptr;
    }
    if (!m_textureOwner) {
        QSGTexture* texture = nullptr;
        QRhi* rhi = m_window->rhi();
        if (rhi && m_window->swapChain()) {
            // RGB32 is BGRA in memory
            std::unique_ptr<QRhiTexture> own(rhi->newTexture(QRhiTexture::BGRA8, m_picture.size()));
            if (rhi->isTextureFormatSupported(QRhiTexture::BGRA8) && own->create()) {
                m_texture = own.release();
                texture = m_window->createTextureFromRhiTexture(
                    m_texture, QQuickWindow::CreateTextureOptions(QQuickWindow::TextureOwnsGLTexture)
                                   | QQuickWindow::TextureIsOpaque);
                m_textureOwner = texture;
                uploadPicture(m_picture.rect());
            }
        }
        if (!texture) {
            texture = m_window->createTextureFromImage(m_picture, QQuickWindow::TextureIsOpaque);
        }
        node->setTexture(texture);
    }
    const qreal dpr = m_picture.devicePixelRatio();
    node->setRect(QRectF(mapFromScene(QPointF(pixels(dpr).topLeft()) / dpr), QSizeF(m_picture.size()) / dpr));
    node->markDirty(QSGNode::DirtyMaterial);
    return node;
}

/// The window is letting go of its graphics; the texture goes with the node.
void CanvasItem::releaseResources()
{
    m_textureOwner = nullptr;
    m_texture = nullptr;
}

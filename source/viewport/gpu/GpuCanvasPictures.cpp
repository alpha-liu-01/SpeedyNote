// ============================================================================
// GpuCanvasRenderer - the objects on a page (R4 Task 4.5)
// ============================================================================
// A text box is a picture that QPainter draws at the scale of the screen. While
// the zoom changes, one at another scale is stretched, and made anew only at
// powers of the square root of 2. An image is halved until it is just larger
// than on the screen, and at most 2048 pixels long. Where that is not sharp
// enough, cells of 1024 pixels lie over it, for what is in view. Highlights are
// rectangles.
//
// A picture seen for the first time is made in the background, unless it is
// small, and so is one for another zoom: until then the old one is stretched.
// But a picture that changes on screen was edited, and the edit must show in
// this frame. A text box that is resized changes in each, so if that takes long,
// it is drawn smaller and stretched until the pen rests.
// ============================================================================

#include "GpuCanvasRenderer.h"

#include "../CanvasScene.h"
#include "../CanvasWorkers.h"
#include "../../objects/ImageObject.h"
#include "../../objects/LinkObject.h"

#include <QElapsedTimer>
#include <QPainter>
#include <QTransform>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

/// Objects have keys of their own among those of images (cacheKey()) and paper
/// templates (PageBackground::id()).
constexpr quint64 kObjectKey = quint64(1) << 63;
constexpr quint64 kPaperKey = quint64(1) << 62;

/// New pictures up to this many pixels are made at once if there is time.
constexpr qint64 kSmallPicture = 256 * 1024;
constexpr qint64 kPaintingPerFrameNs = 3'000'000;
/// What painting a pixel of a text box costs, until it was measured: between an
/// N4000 and the Cortex-A72 of an RK3399.
constexpr qreal kNsPerPixel = 25.0;
/// Cells this close to the view are made too, in device pixels.
constexpr qreal kReach = 256.0;
/// Frames a cell is kept without being in view.
constexpr quint64 kKeepCell = 30;
/// Text that lies aslant is drawn this much larger.
constexpr qreal kFiner = 2.0;
/// Uploaded per frame ahead of a pan.
constexpr qint64 kAheadPerFrame = 512ll << 10;

qint64 bytesOf(const QSize& size) { return 4ll * size.width() * size.height(); }

/// An image has an entry for each size it is shown at. The upper bits of a
/// cacheKey() are a serial number, and free.
quint64 imageKey(qint64 cacheKey, int halvings)
{
    return quint64(cacheKey) ^ quint64(halvings) << 56;
}

QRectF grown(const QRectF& r, qreal by) { return r.adjusted(-by, -by, by, by); }

QTransform turnAround(const QPointF& centre, qreal degrees)
{
    return QTransform::fromTranslate(-centre.x(), -centre.y())
        * QTransform().rotate(degrees)
        * QTransform::fromTranslate(centre.x(), centre.y());
}

} // namespace

// ============================================================================
// Which objects, in which order
// ============================================================================

/// The objects with @p affinity in containers [@p begin, @p end), as the CPU
/// renderer draws them: tied to the layer above, by z-order in each container.
void GpuCanvasRenderer::addObjects(const CanvasScene& scene, int affinity, int begin, int end)
{
    const bool paged = scene.mode == CanvasScene::Mode::Paged;
    if (!paged && affinity + 1 < scene.edgeless.layerVisible.size()
        && !scene.edgeless.layerVisible.at(affinity + 1)) {
        return;
    }
    for (int i = begin; i < end; ++i) {
        const Page* page = scene.containers.at(i).container.content;
        if (!page) {
            continue;
        }
        const auto group = page->objectsByAffinity.find(affinity);
        if (group == page->objectsByAffinity.end()) {
            continue;
        }
        if (paged) {
            // Layer 0 is always there; objects above the last layer show
            const VectorLayer* layer = page->layer(affinity + 1);
            if (layer ? !scene.shows(*layer) : affinity < 0) {
                continue;
            }
        }
        std::vector<InsertedObject*> objects = group->second;
        std::stable_sort(objects.begin(), objects.end(),
                         [](const InsertedObject* a, const InsertedObject* b) {
                             return a->zOrder < b->zOrder;
                         });
        for (const InsertedObject* object : objects) {
            const bool excluded = scene.excludeSelectedObjects
                && (paged ? scene.excludedObjectIds.contains(object->id)
                          : scene.excludedObjects.contains(object));
            if (object->visible && !excluded) {
                const SceneContainer& sc = scene.containers.at(i);
                addObject(*object, sc.look.turned, SceneBackground::originPx(scene, sc),
                          scene.zoom * scene.devicePixelRatio,
                          !sc.suppressedTextObjectId.isEmpty()
                              && sc.suppressedTextObjectId == object->id
                              && object->type() == QLatin1String("textbox"),
                          false);
            }
        }
    }
    addSolidStep();
}

/// @p origin: of its page or tile, in device pixels. @p scale: pixels per page unit.
void GpuCanvasRenderer::addObject(const InsertedObject& stored, bool darkened, const QPointF& origin, qreal scale,
                                  bool suppressText, bool lifted)
{
    const InsertedObject& object = stored.shown(darkened);
    const QRectF bounds = object.pictureBounds();

    PicturePlace place;
    place.rotation = object.pictureRotation();
    place.centre = origin + object.center() * scale;
    const QRectF upright(origin + bounds.topLeft() * scale, bounds.size() * scale);
    const QTransform turn = place.rotation != 0.0
        ? turnAround(place.centre, place.rotation) : QTransform();
    const QRectF view(QPointF(0, 0), viewPixels());
    if (bounds.isEmpty() || !turn.mapRect(upright).intersects(view)) {
        return;
    }
    if (const auto* link = dynamic_cast<const LinkObject*>(&object)) {
        addLink(*link, origin, scale);
        return;
    }

    PictureRequest request = requestFor(object, scale, origin);
    if (!request.image) {
        request.key = kObjectKey | stored.instance();
    }
    request.suppressText = suppressText;
    request.lifted = lifted;
    request.content = qHashMulti(request.content, request.suppressText);

    // The units of an image are its pixels; others have the page's, from the
    // object's position on
    const QRectF units = request.image ? request.levels.whole.bounds
                                       : bounds.translated(-object.position);
    place.topLeft = upright.topLeft() - units.topLeft() * scale;
    place.perUnit = QSizeF(scale, scale);
    if (request.image) {
        place.topLeft = upright.topLeft();
        place.perUnit = QSizeF(upright.width() / units.width(), upright.height() / units.height());
        const PictureLevels& levels = request.levels;
        const qreal drawnAt = (levels.cells.isNull() ? levels.whole : levels.cells).scale;
        if (place.rotation == 0.0 && std::abs(place.perUnit.width() - drawnAt) < 1e-6) {
            // Pixel for pixel, so not between them
            place.topLeft = QPointF(std::round(upright.left()), std::round(upright.top()));
        }
    }
    place.opaque = request.image && place.rotation == 0.0
        && !static_cast<const ImageObject&>(object).pixmap().hasAlphaChannel();

    showPicture(request, place, scale);
}

/// An object that is dragged. Its own page may not be in view any more.
void GpuCanvasRenderer::addLiftedObject(const OverlayItem& item, const QTransform& toPixels)
{
    if (!item.object) {
        return;
    }
    // Where its page or tile would have it: see SceneBackground::originPx()
    const QTransform t = item.transform * toPixels;
    const QPointF exact(t.dx(), t.dy());
    const QPointF ofTile = m_edgeless ? exact + m_pan * t.m11() : QPointF();
    const QPointF view = exact - ofTile;
    addObject(*item.object, item.turned,
              QPointF(std::floor(view.x() + 0.5), std::floor(view.y() + 0.5)) + ofTile, t.m11(),
              false, true);
    addSolidStep();
}

/// Draws the picture at @p place, or as much of it as there is. @p scale: pixels
/// per page unit on the screen.
void GpuCanvasRenderer::showPicture(PictureRequest& request, PicturePlace place, qreal scale)
{
    const QRectF view(QPointF(0, 0), viewPixels());
    const QTransform turn = place.rotation != 0.0
        ? turnAround(place.centre, place.rotation) : QTransform();
    const auto toUnits = [&](const QRectF& px) {
        return QRectF((px.x() - place.topLeft.x()) / place.perUnit.width(),
                      (px.y() - place.topLeft.y()) / place.perUnit.height(),
                      px.width() / place.perUnit.width(), px.height() / place.perUnit.height());
    };
    request.seen = toUnits(turn.inverted().mapRect(view));

    const Picture* picture = preparePicture(request);
    const PictureCells* whole = picture ? &picture->whole : nullptr;
    if (request.image && !(whole && whole->ready(QPoint(0, 0)))) {
        const PictureCells* other = standIn(request);
        whole = other ? other : whole;
    }
    if (whole) {
        const PictureCells none;
        const PictureCells& cells = picture ? picture->cells : none;
        const PictureLevel& shown = (request.levels.cells.isNull() ? *whole : cells).level;
        if (!request.image && request.scale == scale
            && PictureLevel::same(shown.scale, scale)) {
            // Pixel for pixel, so not between them. It only is if the object was
            // moved since, for which a new picture at each step would be too
            // slow, or given a quarter turn.
            const QPointF at = turn.map(place.topLeft + shown.bounds.topLeft() * scale);
            const QPointF off = QPointF(std::round(at.x()), std::round(at.y())) - at;
            place.centre += off;
            place.topLeft += off;
        }
        addSolidStep();
        const int first = int(m_images.size());
        drawPicture(*whole, cells, request, place);
        addStep(Step::Kind::Images, first, int(m_images.size()) - first);
    } else {
        ++m_pendingLayers;
    }
}

/// Highlights, which are rectangles or rows of dots, and the badge.
void GpuCanvasRenderer::addLink(const LinkObject& link, const QPointF& origin, qreal scale)
{
    using Style = HighlightRegion::Style;
    const QPointF at = origin + link.position * scale;
    const HighlightRegion& region = link.region;

    if (region.color.isValid()
        && (region.style == Style::Cover || region.style == Style::Underline)) {
        for (QRectF r : region.rects) {
            if (r.width() < 0.1 || r.height() < 0.1) {
                continue;
            }
            if (region.style == Style::Underline) {
                r.setTop(r.bottom() - HighlightRegion::underlineThickness(r));
            }
            m_rects.append({QRectF((at + r.topLeft() * scale) / m_target.dpr,
                                   r.size() * scale / m_target.dpr), region.color});
        }
    } else if (region.color.isValid() && region.style == Style::DottedUnderline) {
        const quint64 key = kObjectKey | link.instance();
        const size_t content = link.pictureKey();
        Pattern* dots = m_patterns.find(key);
        if (!dots || dots->content != content) {
            Pattern made;
            made.content = content;
            bool newRun = true;
            for (const QRectF& r : region.rects) {
                const qreal size = HighlightRegion::underlineThickness(r);
                if (r.width() < 0.1 || r.height() < 0.1 || r.width() / (size * HighlightRegion::DOT_SPACING_FACTOR) > HighlightRegion::MOST_DOTS) {
                    continue;
                }
                for (qreal x = r.left() + size / 2; x <= r.right() - size / 2;
                     x += size * HighlightRegion::DOT_SPACING_FACTOR) {
                    made.made.mesh.appendRibbon(
                        {{QPointF(x, r.bottom() - size / 2), QPointF(0, 1), size / 2}},
                        region.color, newRun, false);
                    newRun = false;
                }
            }
            made.vertices = uploadVertices(made.made.mesh.vertices);
            const qint64 bytes = made.vertices ? made.vertices->size() : 0;
            made.made.mesh.vertices = {};
            dots = &m_patterns.insert(key, std::move(made), bytes);
        }
        if (dots->vertices) {
            addSolidStep();
            const int first = int(m_inkDraws.size());
            for (const InkMesh::Run& run : std::as_const(dots->made.mesh.runs)) {
                m_inkDraws.append({dots->vertices.get(), run.first, run.count,
                                   int(m_placements.size()), false,
                                   QRect(QPoint(0, 0), viewPixels())});
            }
            m_placements.append(placementAt(at, scale));
            addStep(Step::Kind::Ink, first, int(m_inkDraws.size()) - first);
        }
    }

    if (link.shouldShowIcon()) {
        addSolidStep();
        const QRectF badge = link.drawnIconRect();
        QPointF topLeft = origin + badge.topLeft() * scale;
        if (!m_zooming) {
            topLeft = QPointF(std::round(topLeft.x()), std::round(topLeft.y()));
        }
        const int first = int(m_images.size());
        const qreal drawnAt = m_zooming ? PictureLevel::bucket(scale) : scale;
        addImage({link.icon(badge.width() * drawnAt), QRectF(topLeft, badge.size() * scale),
                  QRectF(0, 0, 1, 1)}, m_images);
        addStep(Step::Kind::Images, first, int(m_images.size()) - first);
    }
}

/// Text and filled shapes of a paper template: one picture for all the pages that
/// have it, wherever it is repeated.
void GpuCanvasRenderer::addPainted(const CanvasScene& scene, int container,
                                   const std::shared_ptr<const PageBackground>& paper, int index)
{
    const SceneContainer& sc = scene.containers.at(container);
    const qreal scale = scene.zoom * scene.devicePixelRatio;
    const QPointF origin = SceneBackground::originPx(scene, sc);
    const PageBackground::Item& item = paper->items().at(index);
    const QRectF bounds = item.bounds();
    if (bounds.isEmpty()) {
        return;
    }
    item.forEach(SceneBackground::visiblePart(scene, sc), [&](const QPointF& offset) {
        PictureRequest request;
        request.key = kPaperKey | paper->id() << 16 | quint64(index);
        request.paper = paper;
        request.item = index;
        request.scale = scale;
        PicturePlace place;
        place.topLeft = origin + offset * scale;
        place.perUnit = QSizeF(scale, scale);
        place.clip = QRectF(-offset, paper->size());
        request.levels = PictureLevels::ofPainted(bounds, scale,
                                                  place.topLeft + bounds.topLeft() * scale);
        showPicture(request, place, scale);
    });
}

// ============================================================================
// Pictures
// ============================================================================

/// What draws it. The object, if it is one, must outlive that.
PictureSource GpuCanvasRenderer::sourceOf(const PictureRequest& request,
                                          const InsertedObject* object)
{
    PictureSource source;
    if (request.image) {
        source.image = static_cast<const ImageObject*>(object)->pixmap().toImage();  // shares it
    } else if (request.paper) {
        source.paint = [paper = request.paper, item = request.item](QPainter& painter) {
            paper->paintOne(painter, item);
        };
    } else {
        source.paint = [object, suppressText = request.suppressText](QPainter& painter) {
            painter.translate(-object->position);
            object->renderUpright(painter, suppressText);
        };
    }
    return source;
}

GpuCanvasRenderer::PictureRequest GpuCanvasRenderer::requestFor(const InsertedObject& object,
                                                                qreal scale,
                                                                const QPointF& origin) const
{
    PictureRequest r;
    r.object = &object;
    if (const auto* image = dynamic_cast<const ImageObject*>(&object); image && image->isLoaded()) {
        // Of the image, not of the object: it doesn't change, and several objects
        // can show the same one.
        const QSize size = image->pixmap().size();
        r.image = true;
        r.levels = PictureLevels::ofImage(
            size, scale * std::max(object.size.width() / size.width(),
                                   object.size.height() / size.height()));
        r.key = imageKey(image->pixmap().cacheKey(), r.levels.halvings);
        return r;
    }
    r.key = kObjectKey | object.instance();
    r.content = object.pictureKey();
    // Pixels turned to lie between those of the screen would blur text, unless
    // they are finer. By a quarter turn they stay where they are.
    if (std::fmod(object.pictureRotation(), 90.0) != 0.0) {
        scale *= kFiner;
    }
    r.scale = scale;
    const QRectF bounds = object.pictureBounds();
    r.levels = PictureLevels::ofPainted(bounds.translated(-object.position), scale,
                                        origin + bounds.topLeft() * scale);
    return r;
}

/// Textures may have been uploaded in this frame, so they are kept until the
/// next (see m_uploads).
void GpuCanvasRenderer::retire(PictureCells& cells)
{
    for (auto& [at, cell] : cells.cells) {
        if (cell.texture.texture) {
            m_retired.push_back(std::move(cell.texture));
        }
    }
    cells = PictureCells();
}

/// What a job made, where there still is a place for it.
void GpuCanvasRenderer::takePieces(Picture& picture, PictureJob& job)
{
    for (PictureJob::Piece& piece : job.pieces) {
        for (PictureCells* cells : {&picture.whole, &picture.cells, &picture.nextWhole,
                                    &picture.nextCells}) {
            if (!cells->level.isNull() && cells->level.matches(piece.level)
                && cells->level.bounds == piece.level.bounds && !cells->has(piece.at)) {
                PictureCell cell;
                cell.pixels = std::move(piece.pixels);
                cell.frame = m_frame;
                cells->cells.emplace(std::pair(piece.at.y(), piece.at.x()), std::move(cell));
                break;
            }
        }
    }
}

void GpuCanvasRenderer::startPictureJob(Picture& picture, const PictureRequest& request,
                                        QVector<PictureJob::Piece> pieces)
{
    const auto job = std::make_shared<PictureJob>();
    job->pieces = std::move(pieces);
    picture.job = job;
    std::shared_ptr<const InsertedObject> copy;
    if (!request.image && !request.paper) {
        copy = request.object->pictureCopy();
    }
    const PictureSource source = sourceOf(request, copy ? copy.get() : request.object);
    const bool bgra = usesBgra();
    m_pictureJobs.append({job, QtConcurrent::run(
        &canvasWorkers(),
        [job, copy, source, bgra, suppressed = request.suppressText, wake = m_wake] {
            if (copy && !suppressed) {
                const QSizeF size = copy->size;
                copy->prepareLayout();
                job->outgrown = copy->size != size;
            }
            for (PictureJob::Piece& piece : job->pieces) {
                if (!job->outgrown) {
                    piece.pixels =
                        source.render(piece.level, piece.level.texture(piece.at), bgra);
                }
            }
            job->done = true;
            wake();
        })});
}

/// Uploads @p cell, or as much of it as this frame has room for. True once it
/// can be drawn.
bool GpuCanvasRenderer::uploadPicture(PictureCell& cell, bool ahead)
{
    if (cell.ready()) {
        return true;
    }
    if (cell.pixels.isNull()) {
        return false;
    }
    Texture& texture = cell.texture;
    const QImage pixels = cell.pixels;
    const qint64 rowBytes = 4ll * pixels.width();
    qint64& room = m_moving || ahead ? m_uploadRoom : m_pictureRoom;
    if (m_wake && room < rowBytes) {
        m_needsFrame = true;
        return false;
    }
    if (!texture.texture) {
        texture = newTexture(pixels.size());
        room -= bytesOf(pixels.size()) / 4;  // see preparePdfImage()
    }
    int rows = pixels.height() - texture.rows;
    if (m_wake) {
        // An edit has room without end: more rows than an int can count
        rows = int(std::min<qint64>(rows, std::max<qint64>(0, room) / rowBytes));
    }
    if (rows > 0) {
        uploadRows(texture, pixels, rows);
        room -= rows * rowBytes;
        m_picturesUploaded += rows * rowBytes;
    }
    if (texture.rows < pixels.height()) {
        m_needsFrame = true;
        return false;
    }
    cell.pixels = QImage();
    return true;
}

/// The scale at which a text box that is resized can be painted in each frame. It
/// stays the same as long as that works out, or the text would flicker.
qreal GpuCanvasRenderer::editScale(const Picture& picture, const PictureRequest& request) const
{
    const QSizeF size = request.levels.whole.bounds.size();
    const qreal nsPerPixel = picture.nsPerPixel > 0.0 ? picture.nsPerPixel : kNsPerPixel;
    const auto ns = [&](qreal scale) {
        return nsPerPixel * size.width() * size.height() * scale * scale;
    };
    if (picture.edited.isValid() && picture.editScale <= request.scale
        && ns(picture.editScale) < 1.5 * m_editNs
        && (ns(picture.editScale) > 0.4 * m_editNs || picture.editScale == request.scale)) {
        return picture.editScale;
    }
    // Still legible: text is, at about 100% on an ordinary screen
    const qreal least = std::min(request.scale, std::max(0.75, request.scale / 4.0));
    const qreal affordable = std::sqrt(m_editNs / ns(1.0));
    return affordable >= request.scale ? request.scale : std::max(least, affordable);
}

/// The picture, as far as it is there, or null if nothing of it can be drawn.
const GpuCanvasRenderer::Picture*
GpuCanvasRenderer::preparePicture(PictureRequest& request)
{
    const bool inView = !request.seen.isNull();
    Picture* picture = m_pictures.find(request.key);
    if (m_zooming && !request.image) {
        // What it was drawn at last, as long as that is sharp and not much too large
        const qreal shown = !picture ? 0.0
            : std::max(picture->whole.level.scale, picture->cells.level.scale);
        const bool keep = shown >= 0.99 * request.scale && shown <= 2.0 * request.scale;
        const qreal use = keep ? shown : PictureLevel::bucket(request.scale);
        if (!PictureLevel::same(use, request.scale)) {
            request.levels = PictureLevels::ofPainted(request.levels.whole.bounds, use);
        }
        m_needsFrame = true;  // at its own scale once the zoom rests
    }

    if (picture && picture->job && picture->job->done) {
        const std::shared_ptr<PictureJob> job = std::move(picture->job);
        picture->job.reset();
        if (job->outgrown && picture->content == request.content) {
            // Another font than where it was written: from now on it has the
            // size its text needs here, as when the CPU renderer draws it.
            request.object->prepareLayout();
            m_pictures.remove(request.key);
            m_needsFrame = true;
            return nullptr;
        }
        if (picture->content == request.content) {
            takePieces(*picture, *job);
        }
    }

    bool edited = false;
    if (picture && picture->content != request.content) {
        // Changed out of view, it can come from the background like a new one
        edited = inView && picture->seen + 1 >= m_frame;
        for (PictureCells* old : {&picture->whole, &picture->cells, &picture->nextWhole,
                                  &picture->nextCells}) {
            retire(*old);
        }
        picture->job.reset();
        picture->content = request.content;
    }
    if (!picture) {
        Picture made;
        made.content = request.content;
        picture = &m_pictures.insert(request.key, std::move(made), 0);
    }
    if (m_wake && request.lifted && edited && !request.image && !m_zooming) {
        picture->editScale = editScale(*picture, request);
        picture->edited.start();
    }
    if (picture->edited.isValid()) {
        if (!inView || m_zooming || picture->edited.elapsed() >= m_restMs) {
            picture->edited.invalidate();
        } else if (picture->editScale < request.scale) {
            request.levels = PictureLevels::ofPainted(request.levels.whole.bounds,
                                                      picture->editScale);
            m_needsFrame = true;  // sharp once the pen rests
        }
    }
    if (inView) {
        if (picture->seen != m_frame) {
            picture->wantedBefore = picture->seen + 1 == m_frame ? picture->wanted : 0.0;
            picture->wanted = 0.0;
            picture->seen = m_frame;
        }
        if (request.image) {
            PictureLevel& cells = request.levels.cells;
            picture->wanted = std::max(picture->wanted, cells.scale);
            const qreal sharpest = std::max(picture->wanted, picture->wantedBefore);
            if (!cells.isNull() && cells.scale < sharpest) {
                cells.scale = sharpest;
            }
        }
    }

    // ----- What is missing -----
    const auto placeFor = [this](PictureCells& shown, PictureCells& next,
                                 const PictureLevel& level) -> PictureCells& {
        if (shown.level.isNull()) {
            shown.level = level;
        }
        if (shown.level.matches(level)) {
            retire(next);
            return shown;
        }
        if (!next.level.matches(level)) {
            retire(next);
            next.level = level;
        }
        return next;
    };
    PictureCells& wantedWhole = placeFor(picture->whole, picture->nextWhole, request.levels.whole);
    const PictureLevel whole = wantedWhole.level;
    QVector<PictureJob::Piece> missing;
    if (!wantedWhole.has(QPoint(0, 0))) {
        missing.append({whole, QPoint(0, 0), {}});
    }
    PictureCells* wantedCells = nullptr;
    QRect visible;
    // Or another object, that shows the same image larger, needs them
    const bool needsCells = std::max(picture->wanted, picture->wantedBefore) > 0.0;
    if (request.levels.cells.isNull()) {
        if (!needsCells) {
            retire(picture->nextCells);
        }
    } else if (inView) {
        wantedCells = &placeFor(picture->cells, picture->nextCells, request.levels.cells);
        const PictureLevel cells = wantedCells->level;
        visible = cells.cellsIn(request.seen);
        const qreal reach = edited || !m_wake ? 0.0 : kReach / cells.scale;
        const QRect near = cells.cellsIn(grown(request.seen, reach));
        for (int row = near.top(); row <= near.bottom(); ++row) {
            for (int column = near.left(); column <= near.right(); ++column) {
                if (!wantedCells->has(QPoint(column, row))) {
                    missing.append({cells, QPoint(column, row), {}});
                }
            }
        }
    }

    // ----- Making it -----
    if (!missing.isEmpty()) {
        qint64 pixels = 0;
        for (const PictureJob::Piece& piece : std::as_const(missing)) {
            pixels += bytesOf(piece.level.texture(piece.at).size()) / 4;
        }
        if (request.image) {
            pixels = std::max(pixels, qint64(whole.bounds.width() * whole.bounds.height()));
        }
        const bool small = inView && !m_moving && !picture->job && pixels <= kSmallPicture
            && !picture->whole.ready(QPoint(0, 0)) && m_meshingNs < kPaintingPerFrameNs;
        if (!m_wake || edited || small) {
            QElapsedTimer timer;
            timer.start();
            if (!request.image && !request.paper && !request.suppressText) {
                const QSizeF size = request.object->size;
                request.object->prepareLayout();
                if (request.object->size != size) {
                    m_pictures.remove(request.key);
                    m_needsFrame = true;
                    return nullptr;  // see above
                }
            }
            const PictureSource source = sourceOf(request, request.object);
            PictureJob now;
            for (PictureJob::Piece& piece : missing) {
                if (piece.level.side == 0 && edited && m_wake && wantedCells) {
                    continue;  // the cells are enough for this frame
                }
                piece.pixels =
                    source.render(piece.level, piece.level.texture(piece.at), usesBgra());
                now.pieces.append(piece);
                ++m_picturesMade;
            }
            takePieces(*picture, now);
            const qint64 ns = timer.nsecsElapsed();
            m_meshingNs += ns;
            if (pixels > 0) {
                picture->nsPerPixel = qreal(ns) / qreal(pixels);
            }
            m_needsFrame |= now.pieces.size() < missing.size();
        } else if (!picture->job) {
            startPictureJob(*picture, request, std::move(missing));
        }
    }

    // ----- Uploading it -----
    const qint64 room = m_pictureRoom;
    const qint64 movingRoom = m_uploadRoom;
    if (edited) {
        m_pictureRoom = m_uploadRoom = std::numeric_limits<qint64>::max() / 2;  // now
    }
    const auto upload = [&](PictureCells& of, const QRect& part) {
        bool all = true;
        for (int row = part.top(); row <= part.bottom(); ++row) {
            for (int column = part.left(); column <= part.right(); ++column) {
                const auto at = of.cells.find({row, column});
                all = at != of.cells.end()
                    && uploadPicture(at->second, !inView) && all;
            }
        }
        return all;
    };
    const bool wholeThere = upload(wantedWhole, QRect(0, 0, 1, 1));
    if (wholeThere && &wantedWhole == &picture->nextWhole) {
        retire(picture->whole);
        std::swap(picture->whole, picture->nextWhole);
    }
    if (!wholeThere && !picture->whole.ready(QPoint(0, 0)) && wantedWhole.has(QPoint(0, 0))) {
        m_picturesWait = true;
    }
    if (wantedCells && m_moving && m_picturesWaited && !edited) {
        m_needsFrame = true;  // one that is missing goes first, sharper ones later
    } else if (wantedCells) {
        const bool allThere = upload(*wantedCells, visible);
        if (allThere && wantedCells == &picture->nextCells) {
            retire(picture->cells);
            std::swap(picture->cells, picture->nextCells);
            wantedCells = &picture->cells;
        }
        if (allThere) {
            // Those next to the view, with what is left
            for (auto& [at, cell] : wantedCells->cells) {
                uploadPicture(cell, true);
            }
        }
    } else if (wholeThere && inView && !needsCells) {
        retire(picture->cells);
    }
    if (edited) {
        m_pictureRoom = room;
        m_uploadRoom = movingRoom;
    }

    // ----- What it takes -----
    qint64 bytes = 0;
    for (PictureCells* of : {&picture->whole, &picture->cells, &picture->nextWhole,
                             &picture->nextCells}) {
        // Also those made for being next to the view
        const QRect near = of->level.isNull() || !inView
            ? QRect() : of->level.cellsIn(grown(request.seen, kReach / of->level.scale));
        for (auto cell = of->cells.begin(); cell != of->cells.end();) {
            const QPoint at(cell->first.second, cell->first.first);
            if (near.contains(at)) {
                cell->second.frame = m_frame;
            }
            if (inView && of->level.side > 0 && m_frame - cell->second.frame > kKeepCell) {
                m_retired.push_back(std::move(cell->second.texture));
                cell = of->cells.erase(cell);
                continue;
            }
            bytes += bytesOf(of->level.texture(at).size());
            ++cell;
        }
    }
    if (picture->job) {
        for (const PictureJob::Piece& piece : std::as_const(picture->job->pieces)) {
            bytes += bytesOf(piece.level.texture(piece.at).size());
        }
    }
    m_pictures.resize(request.key, bytes);

    if (picture->whole.ready(QPoint(0, 0))) {
        return picture;
    }
    const QRect there = picture->cells.level.isNull() || !inView
        ? QRect() : picture->cells.level.cellsIn(request.seen);
    for (int row = there.top(); row <= there.bottom(); ++row) {
        for (int column = there.left(); column <= there.right(); ++column) {
            if (picture->cells.ready(QPoint(column, row))) {
                return picture;
            }
        }
    }
    return nullptr;
}

/// The same image at another size, until the right one is there: the nearest,
/// larger ones first.
const GpuCanvasRenderer::PictureCells*
GpuCanvasRenderer::standIn(const PictureRequest& request)
{
    const int own = request.levels.halvings;
    const qint64 image = qint64(imageKey(qint64(request.key), own));
    for (int far = 1; far <= PictureLevels::kMaxHalvings; ++far) {
        for (const int halvings : {own - far, own + far}) {
            if (halvings < 0 || halvings > PictureLevels::kMaxHalvings) {
                continue;
            }
            const Picture* picture = m_pictures.find(imageKey(image, halvings));
            if (picture && picture->whole.ready(QPoint(0, 0))) {
                return &picture->whole;
            }
        }
    }
    return nullptr;
}

/// @p whole shows where one of the @p cells is missing.
void GpuCanvasRenderer::drawPicture(const PictureCells& whole, const PictureCells& cells,
                                    const PictureRequest& request, const PicturePlace& place)
{
    const PictureLevel& wholeLevel = whole.level;
    const QRectF bounds = request.levels.whole.bounds;
    const auto toPx = [&](const QPointF& units) {
        return QPointF(place.topLeft.x() + units.x() * place.perUnit.width(),
                       place.topLeft.y() + units.y() * place.perUnit.height());
    };
    const QRectF outer(toPx(bounds.topLeft()), toPx(bounds.bottomRight()));
    const auto draw = [&](const PictureCells& of, QPoint at, QRectF units) {
        const PictureCell* cell = of.ready(at);
        if (!cell) {
            return;
        }
        if (!place.clip.isNull()) {
            units &= place.clip;
            if (units.isEmpty()) {
                return;
            }
        }
        QRectF texture = of.level.units(of.level.texture(at));
        if (request.image) {
            units &= bounds;  // its last pixels may reach beyond it
            if (of.level.side == 0) {
                texture = bounds;
            }
        }
        const QRectF px(toPx(units.topLeft()), toPx(units.bottomRight()));
        const QRectF uv((units.x() - texture.x()) / texture.width(),
                        (units.y() - texture.y()) / texture.height(),
                        units.width() / texture.width(), units.height() / texture.height());
        const bool turned = place.rotation != 0.0;
        m_images.append({turned ? ImageDraw::Kind::Turned
                                : place.opaque ? ImageDraw::Kind::Opaque : ImageDraw::Kind::Plain,
                         cell->texture.bindings.get(), int(m_instances.size())});
        const auto corners = [](const QRectF& r, float (&out)[4]) {
            out[0] = float(r.left());
            out[1] = float(r.top());
            out[2] = float(r.right());
            out[3] = float(r.bottom());
        };
        Instance instance;
        corners(px, instance.rect);
        corners(uv, instance.color);
        m_instances.append(instance);
        if (turned) {
            const qreal angle = qDegreesToRadians(place.rotation);
            Instance more{{}, {float(std::cos(angle)), float(std::sin(angle)),
                               float(place.centre.x()), float(place.centre.y())}};
            corners(outer, more.rect);
            m_instances.append(more);
        }
    };

    const PictureLevel& level = cells.level;
    if (request.levels.cells.isNull() && whole.ready(QPoint(0, 0))) {
        draw(whole, QPoint(0, 0), wholeLevel.units(wholeLevel.cell(QPoint(0, 0))));
        return;
    }
    // The whole only shows where a cell is missing: what is translucent must not
    // be drawn twice.
    const QRect visible = level.isNull() ? QRect() : level.cellsIn(request.seen);
    if (visible.isEmpty()) {
        draw(whole, QPoint(0, 0), wholeLevel.units(wholeLevel.cell(QPoint(0, 0))));
        return;
    }
    for (int row = visible.top(); row <= visible.bottom(); ++row) {
        for (int column = visible.left(); column <= visible.right(); ++column) {
            const QPoint at(column, row);
            const bool ready = cells.ready(at);
            draw(ready ? cells : whole, ready ? at : QPoint(0, 0),
                 level.units(level.cell(at)));
        }
    }
}

/// What a pan may show next. The budget is for what is in view, then for the
/// rest of the pages in view, then for those ahead, and only then for what the
/// view has left: a few large pictures fill it.
void GpuCanvasRenderer::preparePicturesAhead(const CanvasScene& scene)
{
    if (!m_wake || !m_zoomSettled) {
        return;
    }
    const qreal scale = scene.zoom * scene.devicePixelRatio;
    const qint64 room = roomIn(m_pictureBudget, &GpuCanvasRenderer::pictureBytes);
    const qint64 budget = room * 3 / 4;
    m_uploadRoom = std::min(m_uploadRoom, kAheadPerFrame);
    /// False once the budget is full
    const auto prepare = [&](const Page& page) {
        for (const auto& object : page.objects) {
            if (!object->visible || object->pictureBounds().isEmpty()
                || dynamic_cast<const LinkObject*>(object.get())) {
                continue;
            }
            // The last one may go beyond, there is a quarter left
            if (m_pictures.usedBytes() >= budget) {
                return false;
            }
            PictureRequest request = requestFor(*object, scale, QPointF());
            request.content = qHashMulti(request.content, false);
            if (m_pictures.isUsed(request.key)) {
                continue;  // in view
            }
            if (!m_pictures.contains(request.key)) {
                if (std::count_if(m_pictureJobs.cbegin(), m_pictureJobs.cend(),
                                  [](const RunningPictures& r) { return !r.job->done; })
                    >= canvasWorkers().maxThreadCount()) {
                    continue;
                }
                const PictureLevel& whole = request.levels.whole;
                m_pictures.trim(room - bytesOf(whole.pixels()), [](Picture&) {});
            }
            preparePicture(request);
        }
        return true;
    };
    for (const SceneContainer& sc : scene.containers) {
        if (sc.container.content && !prepare(*sc.container.content)) {
            return;
        }
    }
    for (const Page* page : scene.upcoming) {  // where the view is heading comes first
        if (!prepare(*page)) {
            return;
        }
    }
}

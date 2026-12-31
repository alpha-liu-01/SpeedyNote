// ============================================================================
// CanvasMap - Implementation
// ============================================================================

#include "CanvasMap.h"

#include "../layers/VectorLayer.h"
#include "../library/PagePicture.h"

#include <QPainter>
#include <QThread>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kTile = Document::EDGELESS_TILE_SIZE;
/// Tiles that are read before the picture is shown in between
constexpr int kAtOnce = 48;

int floorDiv(int a, int level) { return a >> level; }  // also for negative ones

void prepare(QPainter& painter, const QRectF& area)
{
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.scale(CanvasMap::kSide / area.width(), CanvasMap::kSide / area.height());
    painter.translate(-area.topLeft());
}
} // namespace

// ============================================================================
// Making one, in a thread
// ============================================================================

struct CanvasMap::Job {
    /// Noted on the main thread: a loaded tile goes on being changed
    struct Loaded {
        QPointF at;
        bool turned = false;  ///< PaperLook
        struct Layer {
            qreal opacity = 1.0;
            QVector<VectorStroke> strokes;
        };
        QVector<Layer> layers;
    };

    QRectF area;
    Look look;
    QImage work;
    QVector<QPair<QPoint, QImage>> smaller;        ///< Of the level below, by quarter
    QVector<QPair<TileCoord, ContainerRequest>> files;
    PagePicture::Make make;
    QVector<Loaded> loaded;
    /// Objects of the loaded ones, for each layer they lie on, from -1 on. They have pixmaps and
    /// documents of their own, which no other thread may use.
    QVector<QImage> objects;

    bool shows(int layer) const { return layer >= look.layers.size() || layer < 0 || look.layers[layer].shown; }

    QImage draw(const std::atomic_bool& stop)
    {
        if (work.isNull()) {
            work = QImage(kSide, kSide, QImage::Format_RGB32);
            work.fill(look.paper);
        }
        QPainter painter(&work);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        for (const auto& [quarter, image] : std::as_const(smaller)) {
            constexpr int half = kSide / 2;
            painter.drawImage(quarter * half, image.scaled(half, half, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        }
        prepare(painter, area);
        for (const auto& [coord, request] : std::as_const(files)) {
            if (stop) {
                return QImage();
            }
            const std::unique_ptr<Page> tile = PagePicture::read(request, stop, make);
            if (!tile) {
                continue;  // it can't be read, which is said elsewhere
            }
            const QPointF at(coord.first * qreal(kTile), coord.second * qreal(kTile));
            const PaperLook tileLook = PaperLook::of(*tile, look.mode);
            paper(painter, at, tileLook.turned ? DarkPaper::paper(tile->backgroundColor) : tile->backgroundColor);
            painter.translate(at);
            for (int i = -1; i < tile->layerCount(); ++i) {
                if (i >= 0 && shows(i)) {
                    write(painter, tile->layer(i)->opacity, tile->layer(i)->strokes(), tileLook.turned);
                }
                if (shows(i + 1)) {
                    PagePicture::drawObjects(painter, *tile, i, tileLook.turned, false);
                }
            }
            painter.translate(-at);
        }
        for (int i = -1; i < std::max(layersLoaded(), int(objects.size()) - 1); ++i) {
            for (const Loaded& tile : std::as_const(loaded)) {
                if (i >= 0 && i < tile.layers.size() && shows(i)) {
                    painter.translate(tile.at);
                    write(painter, tile.layers.at(i).opacity, tile.layers.at(i).strokes, tile.turned);
                    painter.translate(-tile.at);
                }
            }
            if (const QImage image = objects.value(i + 1); !image.isNull() && shows(i + 1)) {
                painter.drawImage(area, image);
            }
        }
        painter.end();
        return work;
    }

    int layersLoaded() const
    {
        qsizetype most = 0;
        for (const Loaded& tile : loaded) {
            most = std::max(most, tile.layers.size());
        }
        return int(most);
    }

    /// Only where it isn't as everywhere
    void paper(QPainter& painter, const QPointF& at, const QColor& color) const
    {
        if (color.isValid() && color.rgb() != look.paper.rgb() && area.contains(at + QPointF(1, 1))) {
            painter.fillRect(QRectF(at, QSizeF(kTile, kTile)), color);
        }
    }

    static void write(QPainter& painter, qreal opacity, const QVector<VectorStroke>& strokes, bool turned)
    {
        painter.setOpacity(opacity);
        for (const VectorStroke& stroke : strokes) {
            VectorLayer::renderStroke(painter, stroke, turned);
        }
        painter.setOpacity(1.0);
    }
};

QRectF CanvasMap::Key::rect() const
{
    const qreal size = std::ldexp(qreal(kTile), level);
    return QRectF(x * size, y * size, size, size);
}

// ============================================================================
// CanvasMap
// ============================================================================

CanvasMap::CanvasMap(std::function<void()> changed)
    : m_changed(std::move(changed))
    , m_stop(std::make_shared<std::atomic_bool>(false))
{
    // One processor stays free, also where there are only two
    m_threads.setMaxThreadCount(qBound(1, QThread::idealThreadCount() / 2, 3));
    m_threads.setThreadPriority(QThread::LowPriority);
}

CanvasMap::~CanvasMap()
{
    *m_stop = true;
    m_threads.waitForDone();
}

void CanvasMap::setDocument(Document* document)
{
    if (m_running > 0) {
        *m_stop = true;
        PagePicture::waitForFiles();
        m_stop = std::make_shared<std::atomic_bool>(false);
    }
    ++m_round;
    m_running = 0;
    m_document = document;
    m_make = {};
    m_reached.clear();
    m_pieces.clear();
    m_wanted.clear();
    m_listed.clear();
    m_listedLevel = -1;
}

void CanvasMap::tileChanged(TileCoord coord)
{
    if (m_pieces.isEmpty()) {
        return;
    }
    TileReach::Span reach = m_document->tileReach(coord);
    if (const auto before = m_reached.constFind(coord); before != m_reached.cend()) {
        reach.left = std::max(reach.left, before->left);  // a picture that is gone was seen there
        reach.top = std::max(reach.top, before->top);
        reach.right = std::max(reach.right, before->right);
        reach.bottom = std::max(reach.bottom, before->bottom);
    }
    int top = 0;
    for (auto it = m_pieces.cbegin(); it != m_pieces.cend(); ++it) {
        top = std::max(top, it.key().level);
    }
    for (int level = 0; level <= top; ++level) {
        // An object can be much larger than what is kept
        const int left = floorDiv(coord.first - reach.left, level), right = floorDiv(coord.first + reach.right, level);
        const int first = floorDiv(coord.second - reach.top, level), last = floorDiv(coord.second + reach.bottom, level);
        const auto change = [](Piece& piece) {
            piece.whole = false;
            piece.work = QImage();
            piece.left.clear();
            ++piece.version;
        };
        if (left == right && first == last) {
            if (const auto piece = m_pieces.value({level, left, first})) {
                change(*piece);
            }
            continue;
        }
        for (auto it = m_pieces.begin(); it != m_pieces.end(); ++it) {
            const Key& k = it.key();
            if (k.level == level && k.x >= left && k.x <= right && k.y >= first && k.y <= last) {
                change(**it);
            }
        }
    }
}

/// Goes through all tiles, but only when there are other ones or it is another level.
void CanvasMap::listTiles(int level)
{
    if (m_listedLevel == level && m_listedVersion == m_document->tileSetVersion()) {
        return;
    }
    m_listedLevel = level;
    m_listedVersion = m_document->tileSetVersion();
    m_listed.clear();
    m_reached.clear();
    for (const TileCoord& coord : m_document->allKnownTileCoords()) {
        const TileReach::Span reach = m_document->tileReach(coord);
        if (!reach.isNull()) {
            m_reached.insert(coord, reach);
        }
        for (int y = floorDiv(coord.second - reach.top, level); y <= floorDiv(coord.second + reach.bottom, level); ++y) {
            for (int x = floorDiv(coord.first - reach.left, level); x <= floorDiv(coord.first + reach.right, level); ++x) {
                m_listed[{x, y}].append(coord);
            }
        }
    }
}

CanvasMap::Piece* CanvasMap::picture(const Key& key) const
{
    const auto it = m_pieces.constFind(key);
    if (it == m_pieces.cend() || it.value()->picture.isNull()) {
        return nullptr;
    }
    it.value()->seen = m_frame;
    return it.value().get();
}

bool CanvasMap::finer(const Key& key, const QVector<TileCoord>& tiles, int levels, QVector<Key>& out) const
{
    if (key.level == 0 || levels == 0) {
        return false;
    }
    bool all = true;
    for (int i = 0; i < 4; ++i) {
        const Key quarter{key.level - 1, 2 * key.x + (i & 1), 2 * key.y + (i >> 1)};
        const auto isIn = [&](const TileCoord& t) { return floorDiv(t.first, quarter.level) == quarter.x && floorDiv(t.second, quarter.level) == quarter.y; };
        if (const Piece* p = picture(quarter); p && p->whole) {
            out.append(quarter);
        } else if (std::any_of(tiles.cbegin(), tiles.cend(), isIn)) {
            all &= finer(quarter, tiles, levels - 1, out);
        }
    }
    return all;
}

bool CanvasMap::show(CanvasScene& scene, const QRectF& view, qreal scale, const Look& look)
{
    if (!m_document || view.isEmpty() || scale <= 0.0) {
        return true;
    }
    if (!(look == m_look) || !m_make) {
        m_look = look;
        m_make = m_document->tileMaker();
        for (const auto& piece : std::as_const(m_pieces)) {
            piece->whole = false;  // until then as before
            piece->work = QImage();
            piece->left.clear();
            ++piece->version;
        }
    }
    ++m_frame;
    scene.map.paper = look.paper;

    // On the screen a picture is between 0.7 and 1.4 times as large as it is
    const int level = std::max(0, int(std::ceil(std::log2(0.7 * kSide / (kTile * scale)))));
    listTiles(level);
    const qreal size = std::ldexp(qreal(kTile), level);
    const int left = int(std::floor(view.left() / size)), right = int(std::floor(view.right() / size));
    const int top = int(std::floor(view.top() / size)), bottom = int(std::floor(view.bottom() / size));
    QVector<QPair<qreal, Key>> wanted;
    QVector<Key> below, here, above;
    const auto coarser = [this](Key key) {
        constexpr int kLevels = 8;
        for (int i = 0; i < kLevels; ++i) {
            key = key.above();
            if (picture(key)) {
                return key;
            }
        }
        return Key{-1, 0, 0};
    };
    constexpr int kFinerLevels = 3;
    qsizetype inView = 0;
    for (int y = top; y <= bottom; ++y) {
        for (int x = left; x <= right; ++x) {
            const Key key{level, x, y};
            if (!m_listed.contains({x, y})) {
                m_pieces.remove(key);  // nothing is there any more
                continue;
            }
            ++inView;
            const Piece* const piece = picture(key);
            if (piece) {
                here.append(key);
            }
            if (piece && piece->whole) {
                continue;
            }
            const QPointF away = (key.rect().center() - view.center()) / size;
            wanted.append({std::hypot(away.x(), away.y()), key});
            // Others in the meantime
            if (!piece) {
                if (const Key larger = coarser(key); larger.level >= 0 && !below.contains(larger)) {
                    below.append(larger);
                }
            }
            finer(key, m_listed.value({x, y}), kFinerLevels, above);
        }
    }
    std::sort(below.begin(), below.end(), [](const Key& a, const Key& b) { return a.level > b.level; });
    bool settled = true;
    for (const QVector<Key>* keys : {&below, &here, &above}) {
        for (const Key& key : *keys) {
            const std::shared_ptr<Piece> piece = m_pieces.value(key);
            MapScene::Piece shown{key.rect(), piece->picture};
            shown.settled = piece->whole && m_frame >= piece->made + kSettledFrames;
            settled &= shown.settled;
            if (m_frame < piece->made + kUploadFrames) {
                QVector<Key> before;
                const Key larger = coarser(key);
                if (!finer(key, m_listed.value({key.x, key.y}), key.level == level ? kFinerLevels : 0, before)) {
                    before.clear();
                    if (larger.level >= 0) {
                        before.append(larger);
                    }
                }
                for (const Key& other : std::as_const(before)) {
                    shown.instead.append(partOf(other, other.level > level ? key : other));
                }
            }
            scene.map.pieces.append(std::move(shown));
        }
    }
    std::sort(wanted.begin(), wanted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    m_wanted.clear();
    for (const auto& one : std::as_const(wanted)) {
        m_wanted.append(one.second);
    }
    scene.pendingContainers = int(m_wanted.size());
    trim(inView);
    makeNext();
    return m_wanted.isEmpty() && settled;
}

MapScene::Piece CanvasMap::partOf(const Key& key, const Key& of) const
{
    const QRectF all = key.rect(), area = of.rect();
    return {area, m_pieces.value(key)->picture,
            QRectF((area.left() - all.left()) / all.width(), (area.top() - all.top()) / all.height(),
                   area.width() / all.width(), area.height() / all.height())};
}

void CanvasMap::showTile(CanvasScene& scene, TileCoord tile) const
{
    Key key{0, tile.first, tile.second};
    constexpr int kCoarsest = 6;  // eight pixels for the tile
    for (; key.level <= kCoarsest; key = key.above()) {
        const auto piece = m_pieces.value(key);
        if (piece && !piece->picture.isNull()) {
            scene.map.pieces.append(partOf(key, {0, tile.first, tile.second}));
            return;
        }
    }
}

void CanvasMap::makeNext()
{
    for (const Key& key : std::as_const(m_wanted)) {
        if (m_running >= m_threads.maxThreadCount()) {
            return;
        }
        std::shared_ptr<Piece>& piece = m_pieces[key];
        if (!piece) {
            piece = std::make_shared<Piece>();
            piece->seen = m_frame;
        }
        if (!piece->making && !piece->whole) {
            begin(key, *piece);
        }
    }
}

void CanvasMap::begin(const Key& key, Piece& piece)
{
    auto job = std::make_shared<Job>();
    job->area = key.rect();
    job->look = m_look;
    job->make = m_make;
    if (piece.work.isNull()) {
        piece.left = m_listed.value({key.x, key.y});
        for (int i = 0; key.level > 0 && i < 4; ++i) {
            const QPoint quarter(i & 1, i >> 1);
            const Key smaller{key.level - 1, 2 * key.x + quarter.x(), 2 * key.y + quarter.y()};
            const auto there = m_pieces.value(smaller);
            if (!there || !there->whole) {
                continue;
            }
            job->smaller.append({quarter, there->picture.toImage()});
            piece.left.removeIf([&](const TileCoord& tile) {
                return (tile.first >> smaller.level) == smaller.x && (tile.second >> smaller.level) == smaller.y
                    && m_document->tileReach(tile).isNull();
            });
        }
    }
    job->work = piece.work;

    const QVector<TileCoord> now = piece.left.mid(0, kAtOnce);
    piece.left.remove(0, now.size());
    for (const TileCoord& coord : now) {
        const QPointF at(coord.first * qreal(kTile), coord.second * qreal(kTile));
        if (!m_document->isTileLoaded(coord)) {
            job->files.append({coord, m_document->tileRequest(coord)});
            continue;
        }
        const Page& tile = *m_document->getTile(coord.first, coord.second);
        Job::Loaded loaded;
        loaded.at = at;
        const bool turned = PaperLook::of(tile, m_look.mode).turned;
        loaded.turned = turned;
        for (int i = 0; i < tile.layerCount(); ++i) {
            loaded.layers.append({tile.layer(i)->opacity, tile.layer(i)->strokes()});
        }
        for (const auto& [layer, objects] : tile.objectsByAffinity) {
            if (layer < -1 || layer > 1000 || objects.empty()) {
                continue;
            }
            job->objects.resize(std::max<qsizetype>(job->objects.size(), layer + 2));
            QImage& image = job->objects[layer + 1];
            if (image.isNull()) {
                image = QImage(kSide, kSide, QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::transparent);
            }
            QPainter painter(&image);
            prepare(painter, job->area);
            painter.translate(at);
            PagePicture::drawObjects(painter, tile, layer, turned, false);
        }
        job->loaded.append(std::move(loaded));
    }

    piece.making = true;
    ++m_running;
    m_threads.start([this, job, key, version = piece.version, round = m_round, tiles = int(now.size()), stop = m_stop] {
        const QImage work = job->draw(*stop);
        if (!*stop) {
            QMetaObject::invokeMethod(this, [=, this] { made(key, version, round, work, tiles); }, Qt::QueuedConnection);
        }
    });
}

void CanvasMap::made(const Key& key, quint64 version, quint64 round, const QImage& work, int tiles)
{
    if (round != m_round) {
        return;
    }
    --m_running;
    m_tilesDrawn += tiles;
    if (const auto piece = m_pieces.value(key)) {
        piece->making = false;
        if (piece->version == version && !work.isNull()) {
            piece->whole = piece->left.isEmpty();
            // One that was changed stays as it was until all is there again
            if (piece->whole || piece->picture.isNull() || !piece->work.isNull()) {
                piece->picture = QPixmap::fromImage(work);
                piece->made = m_frame;
            }
            piece->work = piece->whole ? QImage() : work;
        }
    }
    m_changed();
}

/// Those that were not seen for the longest time go.
void CanvasMap::trim(qsizetype inView)
{
    const qsizetype most = std::max<qsizetype>(kMostKept, inView + kMostKept / 4);
    if (m_pieces.size() <= most) {
        return;
    }
    QVector<QPair<quint64, Key>> old;
    for (auto it = m_pieces.cbegin(); it != m_pieces.cend(); ++it) {
        if (it.value()->seen != m_frame && !it.value()->making) {
            old.append({it.value()->seen, it.key()});
        }
    }
    std::sort(old.begin(), old.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (qsizetype i = 0; i < old.size() && m_pieces.size() > most; ++i) {
        m_pieces.remove(old.at(i).second);
    }
}

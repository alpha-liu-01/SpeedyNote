#include "InkReader.h"

#include "CjkText.h"
#include "InkWords.h"
#include "ThoroughText.h"
#include "../platform/BackgroundThread.h"

#include <QCryptographicHash>

#include <algorithm>
#include <cmath>
#include <limits>

using InkWords::Span;
using Stroke = InkPieces::Stroke;

/// A line of writing while it is put together
struct InkReader::Line {
    bool math = false;
    double slope = 0, along = 1, across = 0;  ///< Its direction
    QVector<int> strokes;                     ///< In the order they were written
    QVector<QVector<int>> words;              ///< As the network sees them
    const QVector<Stroke>* all = nullptr;

    void setSlope(double value)
    {
        slope = value;
        along = 1 / std::sqrt(1 + slope * slope);
        across = slope * along;
    }
    /// A point, along and across the line
    QPointF turned(const QPointF& p) const { return {p.x() * along + p.y() * across, p.y() * along - p.x() * across}; }
    QPointF back(const QPointF& p) const { return {p.x() * along - p.y() * across, p.x() * across + p.y() * along}; }

    struct Extent {
        double from = std::numeric_limits<double>::max(), to = std::numeric_limits<double>::lowest();
        double top = from, bottom = to;
        double middle() const { return (from + to) / 2; }
        double level() const { return (top + bottom) / 2; }
        void add(const QPointF& p)
        {
            from = std::min(from, p.x());
            to = std::max(to, p.x());
            top = std::min(top, p.y());
            bottom = std::max(bottom, p.y());
        }
        void add(const Extent& o)
        {
            from = std::min(from, o.from);
            to = std::max(to, o.to);
            top = std::min(top, o.top);
            bottom = std::max(bottom, o.bottom);
        }
    };
    Extent extentOf(int stroke) const
    {
        Extent extent;
        for (const StrokePoint& point : (*all)[stroke].ink.points) {
            extent.add(turned(point.pos));
        }
        return extent;
    }
    Extent extentOf(const QVector<int>& list) const
    {
        Extent extent;
        for (const int stroke : list) {
            extent.add(extentOf(stroke));
        }
        return extent;
    }
};

InkReader::InkReader(QObject* parent) : QObject(parent)
{
    m_idle.setSingleShot(true);
    m_idle.setInterval(60000);
    connect(&m_idle, &QTimer::timeout, this, [this] {
        if (m_engine) {
            m_engine->rest();
        }
    });
}

// ============================================================================
// Other threads
// ============================================================================

void InkReader::rest(bool on)
{
    const QMutexLocker lock(&m_mutex);
    m_resting = on;
    m_wake.wakeAll();
}

void InkReader::cancel(int id)
{
    const QMutexLocker lock(&m_mutex);
    m_cancelled = std::max(int(m_cancelled), id);
    m_wake.wakeAll();
}

void InkReader::quit()
{
    const QMutexLocker lock(&m_mutex);
    m_quit = true;
    m_wake.wakeAll();
}

bool InkReader::waitForPen() const
{
    QMutexLocker lock(&m_mutex);
    while (m_resting && !isCancelled()) {
        m_wake.wait(&m_mutex);
    }
    return !isCancelled();
}

// ============================================================================
// The engine
// ============================================================================

void InkReader::initEngine()
{
    BackgroundThread::giveWay();
    setEngine(OcrEngine::createBest());
}

void InkReader::setEngine(std::unique_ptr<OcrEngine> engine)
{
    m_engine = std::move(engine);
    forget();
    if (!m_engine) {
        emit engineReady(false, QString());
        return;
    }
    m_engine->setPause([this] { return waitForPen(); });
    m_engine->setStatusCallback([this](const QString& text) { emit message(text); });
    emit engineReady(m_engine->isAvailable(), name());
}

void InkReader::setAlso(const QStringList& scripts)
{
    if (!m_engine) {
        return;
    }
    const QString before = m_engine->engineId();
    m_engine->setAlso(scripts);
    if (m_engine->engineId() != before) {
        m_segments.clear();
    }
}

QString InkReader::name() const
{
    return QString::number(InkText::kGeneration) + QLatin1Char(' ') + (m_engine ? m_engine->engineId() : QString());
}

void InkReader::learn(const QVector<InkThorough>& said)
{
    for (const InkThorough& piece : said) {
        m_said.insert(piece.ink, new InkThorough(piece));
    }
}

/// The same for the same strokes, in any order
static QByteArray sameStrokes(QStringList ids)
{
    ids.sort();
    return QCryptographicHash::hash(ids.join(QLatin1Char(' ')).toLatin1(), QCryptographicHash::Sha1);
}

void InkReader::remember(const InkText& text)
{
    for (const InkLine& line : text.lines) {
        for (const InkThorough& piece : line.thorough) {
            if (!m_said.contains(piece.ink)) {
                m_said.insert(piece.ink, new InkThorough(piece));
            }
        }
        if (line.thorough.size() == 1 && line.beside.isEmpty()) {
            m_saidOf.insert(sameStrokes(QStringList(line.strokes)), new QString(line.thorough.first().ink));
        }
    }
}

void InkReader::forget()
{
    m_said.clear();
    m_saidOf.clear();
    m_segments.clear();
    m_finders.clear();
}

// ============================================================================
// Jobs
// ============================================================================

void InkReader::start(const Job& job)
{
    m_job = job;
    m_loaded.clear();
    m_absent.clear();
    goOn();
}

void InkReader::give(int id, const std::map<Tile, Source>& tiles)
{
    if (id == m_job.id) {
        m_job.containers.insert(tiles.cbegin(), tiles.cend());
        goOn();
    }
}

void InkReader::goOn()
{
    if (isCancelled()) {
        return;
    }
    if (!m_engine || !m_engine->isAvailable()) {
        Result failed;
        failed.id = m_job.id;
        failed.failure = QStringLiteral("OCR engine not available");
        emit done(failed);
        return;
    }
    setAlso(m_job.also);
    Result result;
    if (!m_job.isCanvas) {
        result = readPage();
    } else {
        QVector<Tile> missing;
        const std::unique_ptr<Result> read = readTiles(missing);
        if (isCancelled()) {
            return;
        }
        if (!read) {
            emit needs(m_job.id, missing);
            return;
        }
        result = *read;
    }
    result.broken = m_engine->broken();
    m_loaded.clear();  // or the page would be copied when the pen comes down
    m_job.containers.clear();
    m_idle.start();
    if (!isCancelled()) {
        emit done(result);
    }
}

InkReader::Result InkReader::readNow(Job job, const std::function<std::map<Tile, Source>(const QVector<Tile>&)>& find)
{
    m_job = std::move(job);
    m_loaded.clear();
    m_absent.clear();
    setAlso(m_job.also);
    if (!m_job.isCanvas) {
        return readPage();
    }
    while (true) {
        QVector<Tile> missing;
        if (const std::unique_ptr<Result> read = readTiles(missing)) {
            return *read;
        }
        const std::map<Tile, Source> more = find(missing);
        m_job.containers.insert(more.cbegin(), more.cend());
    }
}

InkReader::Result InkReader::readPage()
{
    Result result;
    result.id = m_job.id;
    if (m_job.containers.empty()) {
        return result;
    }
    const Container page = m_job.containers.begin()->second();
    m_job.containers.clear();
    if (m_job.onlyOutdated && !page.text.isOutdated(page.ink, m_job.also)) {
        return result;
    }
    remember(page.text);
    const QVector<Stroke> strokes = InkPieces::join({{Tile(0, 0), page}}, false);

    Read read;
    read.page = m_job.page;
    read.savePage = page.savePage;
    read.text.engine = name();
    read.text.ink = page.ink;
    for (const QVector<int>& block : InkPieces::blocks(strokes)) {
        read.text.lines += readBlock(strokes, block, result);
        if (isCancelled() || !result.failure.isEmpty()) {
            return result;
        }
    }
    InkText::sort(read.text.lines);
    if (read.text != page.text) {
        result.read.append(read);
    }
    return result;
}

// ============================================================================
// A canvas
// ============================================================================

std::unique_ptr<InkReader::Result> InkReader::readTiles(QVector<Tile>& missing)
{
    // All that came, before anything is joined
    for (const auto& [tile, source] : std::exchange(m_job.containers, {})) {
        const auto loaded = m_loaded.emplace(tile, source());
        remember(loaded.first->second.text);
    }
    if (std::exchange(m_job.onlyOutdated, false)) {
        m_job.changed.removeIf([this](const Tile& tile) {
            const auto known = m_loaded.find(tile);
            return known != m_loaded.end() && !known->second.text.isOutdated(known->second.ink, m_job.also);
        });
        if (m_job.changed.isEmpty()) {
            auto nothing = std::make_unique<Result>();
            nothing->id = m_job.id;
            return nothing;
        }
    }
    QSet<Tile> wanted;
    // What is known of a tile. Null: it isn't there, or will only be known in the next round
    const auto tileOf = [&](const Tile& tile) -> const Container* {
        if (const auto known = m_loaded.find(tile); known != m_loaded.end()) {
            return &known->second;
        }
        if (!m_absent.contains(tile)) {
            wanted.insert(tile);
        }
        return nullptr;
    };
    const auto ask = [&] {
        for (const Tile& tile : std::as_const(wanted)) {
            missing.append(tile);
            m_absent.insert(tile);  // if it doesn't come now, it isn't there
        }
        std::sort(missing.begin(), missing.end());
        return std::unique_ptr<Result>();
    };
    const auto around = [](const Tile& tile, int by, auto function) {
        for (int x = tile.first - by; x <= tile.first + by; ++x) {
            for (int y = tile.second - by; y <= tile.second + by; ++y) {
                function(Tile(x, y));
            }
        }
    };

    // ----- Which tiles are to be read anew -----
    // Those that were changed, and all that had writing together with them: that may have
    // fallen apart now.
    QSet<Tile> seeds(m_job.changed.cbegin(), m_job.changed.cend());
    for (const Tile& tile : std::as_const(m_job.changed)) {
        const Container* container = tileOf(tile);
        if (container) {
            seeds.unite(QSet<Tile>(container->text.with.cbegin(), container->text.with.cend()));
        }
        // A tile that was empty for a while is a new one, and knows nothing of its neighbours
        const bool isNew = !container || container->text.engine.isEmpty();
        if (isNew || container->text.isWide) {
            around(tile, 1, [&](const Tile& other) {
                const Container* there = tileOf(other);
                if (there && (!isNew || there->text.isWide || there->text.with.contains(tile))) {
                    seeds.insert(other);
                    seeds.unite(QSet<Tile>(there->text.with.cbegin(), there->text.with.cend()));
                }
            });
        }
    }
    if (!wanted.isEmpty()) {
        return ask();
    }

    struct Block {
        QVector<int> strokes;
        bool isWide = false;
    };
    QVector<Stroke> strokes;
    QVector<Block> blocks;
    while (true) {
        for (const Tile& tile : std::as_const(seeds)) {
            tileOf(tile);
        }
        QSet<Tile> goesOn;
        strokes = InkPieces::join(m_loaded, true, &goesOn);
        for (const Tile& tile : std::as_const(goesOn)) {
            tileOf(tile);
        }
        if (!wanted.isEmpty()) {
            return ask();
        }
        if (isCancelled()) {
            return ask();
        }

        // ----- How far the writing goes from there -----
        const InkPieces::Neighbours neighbours(strokes);
        struct Set {
            int parent;
            QSet<Tile> tiles;
            bool isWide = false;
        };
        std::vector<Set> sets(size_t(strokes.size()));
        QVector<char> state(strokes.size(), 0);  // 1: found, 2: looked around as well
        const auto root = [&](int i) {
            while (sets[size_t(i)].parent != i) {
                i = sets[size_t(i)].parent = sets[size_t(sets[size_t(i)].parent)].parent;
            }
            return i;
        };
        QVector<int> queue;
        const auto found = [&](int i) {
            state[i] = 1;
            queue.append(i);
            Set& own = sets[size_t(i)];
            own.parent = i;
            for (const InkPieces::Piece& piece : strokes[i].pieces) {
                own.tiles.insert(piece.tile);
            }
            own.isWide = own.tiles.size() > kMaxTiles;
        };
        const auto isIn = [&](const Stroke& stroke, const QSet<Tile>& tiles) {
            return std::any_of(stroke.pieces.cbegin(), stroke.pieces.cend(), [&](const InkPieces::Piece& piece) { return tiles.contains(piece.tile); });
        };
        for (int i = 0; i < strokes.size(); ++i) {
            if (isIn(strokes[i], seeds)) {
                found(i);
            }
        }
        const qsizetype ofSeeds = queue.size();
        for (qsizetype next = 0; next < queue.size(); ++next) {
            const int i = queue[next];
            if (next >= ofSeeds && sets[size_t(root(i))].isWide) {
                continue;  // it is cut anyway
            }
            if (!strokes[i].isLong) {
                for (const InkPieces::Piece& piece : strokes[i].pieces) {
                    const QRectF box = piece.box.adjusted(-InkPieces::kMaxReach, -InkPieces::kMaxReach, InkPieces::kMaxReach, InkPieces::kMaxReach);
                    const Tile from = InkPieces::tileAt(box.topLeft()), to = InkPieces::tileAt(box.bottomRight());
                    for (int x = from.first; x <= to.first; ++x) {
                        for (int y = from.second; y <= to.second; ++y) {
                            tileOf({x, y});
                        }
                    }
                }
            }
            state[i] = 2;
            const int own = root(i);
            const QVector<int> close = neighbours.of(i, [&](int other) { return state[other] && root(other) == own; });
            for (const int other : close) {
                if (!state[other]) {
                    found(other);
                }
                const int a = root(i), b = root(other);
                if (a != b) {
                    Set& into = sets[size_t(a)];
                    into.tiles.unite(sets[size_t(b)].tiles);
                    into.isWide = into.isWide || sets[size_t(b)].isWide || into.tiles.size() > kMaxTiles;
                    sets[size_t(b)].tiles.clear();
                    sets[size_t(b)].parent = a;
                }
            }
        }
        if (!wanted.isEmpty()) {
            return ask();
        }

        // ----- Writing that is cut: its squares -----
        const auto squareOf = [&](const Stroke& stroke) {
            const Tile tile = stroke.pieces.first().tile;
            return Tile(int(std::floor(double(tile.first) / kSquare)), int(std::floor(double(tile.second) / kSquare)));
        };
        QSet<Tile> squares;
        for (qsizetype next = 0; next < ofSeeds; ++next) {
            if (sets[size_t(root(queue[next]))].isWide) {
                squares.insert(squareOf(strokes[queue[next]]));
            }
        }
        for (const Tile& square : std::as_const(squares)) {
            for (int x = 0; x < kSquare; ++x) {
                for (int y = 0; y < kSquare; ++y) {
                    tileOf({square.first * kSquare + x, square.second * kSquare + y});
                }
            }
        }
        if (!wanted.isEmpty()) {
            return ask();
        }

        // ----- The blocks with something new in them -----
        blocks.clear();
        QHash<int, int> blockOf;  // by set
        for (const int i : std::as_const(queue)) {
            const int set = root(i);
            if (!sets[size_t(set)].isWide) {
                if (!blockOf.contains(set)) {
                    blockOf.insert(set, int(blocks.size()));
                    blocks.append(Block());
                }
                blocks[blockOf[set]].strokes.append(i);
            }
        }
        if (!squares.isEmpty()) {
            QVector<char> done(strokes.size(), 0);
            for (qsizetype next = 0; next < ofSeeds; ++next) {
                const int first = queue[next];
                if (done[first] || !sets[size_t(root(first))].isWide) {
                    continue;
                }
                const Tile square = squareOf(strokes[first]);
                Block block;
                block.isWide = true;
                block.strokes.append(first);
                done[first] = 1;
                for (qsizetype k = 0; k < block.strokes.size(); ++k) {
                    const QVector<int> close = neighbours.of(block.strokes[k], [&](int other) { return done[other] || squareOf(strokes[other]) != square; });
                    for (const int other : close) {
                        done[other] = 1;
                        block.strokes.append(other);
                    }
                }
                blocks.append(block);
            }
        }

        // ----- What was cut and isn't any more, or the other way round, is new as well -----
        QSet<Tile> more;
        for (const Block& block : std::as_const(blocks)) {
            for (const int i : block.strokes) {
                for (const InkPieces::Piece& piece : strokes[i].pieces) {
                    if (!block.isWide && !seeds.contains(piece.tile) && m_loaded[piece.tile].text.isWide) {
                        more.insert(piece.tile);
                    }
                }
            }
        }
        for (const int i : std::as_const(queue)) {
            if (sets[size_t(root(i))].isWide) {
                for (const InkPieces::Piece& piece : strokes[i].pieces) {
                    const InkText& before = m_loaded[piece.tile].text;
                    if (!seeds.contains(piece.tile) && !before.engine.isEmpty() && !before.isWide) {
                        more.insert(piece.tile);
                        more.unite(QSet<Tile>(before.with.cbegin(), before.with.cend()));
                    }
                }
            }
        }
        // And what was changed without anybody noticing, by another device maybe
        if (seeds.size() < 2 * kMaxTiles) {
            for (const auto& [tile, container] : m_loaded) {
                if (!container.text.ink.isEmpty() && container.text.ink != container.ink) {
                    more.insert(tile);
                }
            }
        }
        more.subtract(seeds);
        if (more.isEmpty()) {
            break;
        }
        seeds.unite(more);
    }

    // ----- Reading -----
    auto result = std::make_unique<Result>();
    result->id = m_job.id;
    std::map<Tile, Read> reads;
    const auto readOf = [&](const Tile& tile) -> Read& {
        const auto known = reads.find(tile);
        if (known != reads.end()) {
            return known->second;
        }
        const Container& container = m_loaded[tile];
        Read read;
        read.tile = tile;
        read.savePage = container.savePage;
        if (seeds.contains(tile)) {
            read.text.engine = name();
            read.text.ink = container.ink;  // all of it is read now
        } else {
            read.text = container.text;
            if (read.text.engine.isEmpty()) {
                read.text.engine = name();
            }
            if (read.text.ink != container.ink) {
                read.text.ink.clear();
            }
        }
        return reads.emplace(tile, read).first->second;
    };
    for (const Tile& tile : std::as_const(seeds)) {
        if (m_loaded.count(tile)) {
            readOf(tile);
        }
    }
    QHash<Tile, QSet<QString>> pieces;  // that were read, by tile
    for (Block& block : blocks) {
        std::sort(block.strokes.begin(), block.strokes.end());
        QSet<Tile> tiles;
        for (const int i : std::as_const(block.strokes)) {
            for (const InkPieces::Piece& piece : strokes[i].pieces) {
                tiles.insert(piece.tile);
                pieces[piece.tile].insert(piece.id);
            }
        }
        const QVector<InkLine> lines = readBlock(strokes, block.strokes, *result);
        if (isCancelled() || !result->failure.isEmpty()) {
            return result;
        }
        for (const Tile& tile : std::as_const(tiles)) {
            InkText& text = readOf(tile).text;
            text.isWide = text.isWide || block.isWide;
            for (const Tile& other : std::as_const(tiles)) {
                if (other != tile && !text.with.contains(other)) {
                    text.with.append(other);
                }
            }
            std::sort(text.with.begin(), text.with.end());
        }
        // A line is kept in the tile of its first stroke
        for (InkLine line : lines) {
            QHash<Tile, QVector<QString>> ids;
            Tile home(0, 0);
            double first = std::numeric_limits<double>::max();
            for (const QString& id : std::as_const(line.strokes)) {
                const Stroke& stroke = strokes[int(id.toInt())];
                double from = std::numeric_limits<double>::max();
                for (const StrokePoint& point : stroke.ink.points) {
                    from = std::min(from, line.place(point.pos).x());
                }
                if (from < first) {
                    first = from;
                    home = stroke.pieces.first().tile;
                }
                for (const InkPieces::Piece& piece : stroke.pieces) {
                    ids[piece.tile].append(piece.id);
                }
            }
            line.strokes = ids.take(home);
            line.beside.clear();
            QVector<Tile> others(ids.keyBegin(), ids.keyEnd());
            std::sort(others.begin(), others.end());
            for (const Tile& tile : std::as_const(others)) {
                line.beside += ids.value(tile);
            }
            line.translate({-home.first * InkPieces::kTileSize, -home.second * InkPieces::kTileSize});
            // Marked, as the old lines of other blocks are still to be sorted out
            Read& read = readOf(home);
            read.added.append(line);
        }
    }
    for (auto& [tile, read] : reads) {
        const QSet<QString> gone = pieces.value(tile);
        QSet<QString> there;
        for (const QVector<VectorStroke>& layer : m_loaded[tile].layers) {
            for (const VectorStroke& stroke : layer) {
                there.insert(stroke.id);
            }
        }
        QVector<InkLine>& lines = read.text.lines;
        lines.erase(std::remove_if(lines.begin(), lines.end(), [&](const InkLine& line) {
            return line.strokes.isEmpty() || std::any_of(line.strokes.cbegin(), line.strokes.cend(), [&](const QString& id) {
                return gone.contains(id) || !there.contains(id);
            });
        }), lines.end());
        lines += std::exchange(read.added, {});
        InkText::sort(lines);
        if (read.text != m_loaded[tile].text) {
            result->read.append(read);
        }
    }
    return result;
}

// ============================================================================
// A block
// ============================================================================

InkLineFinder& InkReader::finderFor(const QVector<VectorStroke>& strokes)
{
    QSet<QString> ids;
    ids.reserve(strokes.size());
    for (const VectorStroke& stroke : strokes) {
        ids.insert(stroke.id);
    }
    size_t best = m_finders.size();
    qsizetype most = 0;
    for (size_t i = 0; i < m_finders.size(); ++i) {
        qsizetype common = 0;
        for (const QString& id : std::as_const(m_finders[i].strokes)) {
            common += ids.contains(id);
        }
        if (common > most) {
            most = common;
            best = i;
        }
    }
    Finder finder;
    if (best < m_finders.size()) {
        finder = std::move(m_finders[best]);
        m_finders.erase(m_finders.begin() + std::ptrdiff_t(best));
    } else {
        finder.finder = std::make_unique<InkLineFinder>();
    }
    finder.strokes = ids;
    m_finders.insert(m_finders.begin(), std::move(finder));
    if (m_finders.size() > 8) {
        m_finders.pop_back();
    }
    return *m_finders.front().finder;
}

QVector<InkLine> InkReader::readBlock(const QVector<Stroke>& all, const QVector<int>& block, Result& result)
{
    QVector<VectorStroke> ink;
    ink.reserve(block.size());
    for (const int i : block) {
        ink.append(all[i].ink);
    }
    std::vector<Line> lines;
    QHash<int, int> lineOf;  // by stroke
    const QVector<InkLineFinder::Line> found = finderFor(ink).find(ink);
    for (const InkLineFinder::Line& own : found) {
        Line line;
        line.math = own.math;
        line.all = &all;
        line.setSlope(std::round(own.slope * 1e4) / 1e4);
        for (const int i : own.strokes) {
            line.strokes.append(block[i]);
            lineOf.insert(block[i], int(lines.size()));
        }
        for (const QVector<int>& word : own.words) {
            QVector<int> strokes;
            for (const int i : word) {
                strokes.append(block[i]);
            }
            line.words.append(strokes);
        }
        lines.push_back(line);
    }

    // ----- What a person has typed stands, as long as all of its ink is there -----
    struct Typed {
        QVector<int> strokes;
        int count = 0;
        int line = -1;
        Line::Extent extent;
    };
    std::map<QString, Typed> typed;
    for (const int i : block) {
        if (all[i].says.isValid()) {
            Typed& word = typed[all[i].says.word];
            word.strokes.append(i);
            word.count = all[i].says.strokes;
        }
    }
    QSet<int> isTyped;
    for (auto it = typed.begin(); it != typed.end();) {
        Typed& word = it->second;
        bool stands = word.count == 0 || word.count == word.strokes.size();
        if (stands) {
            // The network may take a dot for something else. Then it goes with the rest
            QMap<int, int> counts;
            for (const int i : std::as_const(word.strokes)) {
                if (const int line = lineOf.value(i, -1); line >= 0) {
                    ++counts[line];
                }
            }
            for (auto count = counts.cbegin(); count != counts.cend(); ++count) {
                if (word.line < 0 || *count > counts[word.line]) {
                    word.line = count.key();
                }
            }
            if (word.line < 0) {
                Line line;
                line.all = &all;
                word.line = int(lines.size());
                lines.push_back(line);
            }
            for (const int i : std::as_const(word.strokes)) {
                word.extent.add(lines[size_t(word.line)].extentOf(i));
            }
        }
        if (!stands) {
            it = typed.erase(it);
            continue;
        }
        for (const int i : std::as_const(word.strokes)) {
            if (const int line = lineOf.value(i, -1); line != word.line) {
                if (line >= 0) {
                    lines[size_t(line)].strokes.removeOne(i);
                }
                lines[size_t(word.line)].strokes.append(i);
                lineOf.insert(i, word.line);
            }
            isTyped.insert(i);
        }
        ++it;
    }
    // The words of a line that was typed stay in one line, whatever was written around it
    // since. (Those that were moved away have another id, see Says::NewWords.)
    QHash<QString, QVector<Typed*>> together;
    for (auto& [id, word] : typed) {
        if (const QString line = all[word.strokes.first()].says.line; !line.isEmpty()) {
            together[line].append(&word);
        }
    }
    QStringList typedLines = together.keys();
    std::sort(typedLines.begin(), typedLines.end());  // the same each time
    for (const QString& id : std::as_const(typedLines)) {
        QVector<Typed*>& words = together[id];
        if (std::all_of(words.cbegin(), words.cend(), [&](const Typed* word) { return word->line == words.first()->line; })) {
            continue;
        }
        Line line;
        line.all = &all;
        const auto level = [&](const Typed* word) { return line.extentOf(word->strokes); };
        // Along what most of them are on: two that are far apart say how it goes
        double best = 0;
        qsizetype most = 0;
        for (const Typed* a : std::as_const(words)) {
            for (const Typed* b : std::as_const(words)) {
                line.setSlope(0);
                const Line::Extent from = level(a), to = level(b);
                const double dx = to.middle() - from.middle();
                if (a != b && (dx <= 0 || std::abs(to.level() - from.level()) > dx)) {
                    continue;
                }
                line.setSlope(a == b ? 0 : std::round((to.level() - from.level()) / dx * 1e4) / 1e4);
                const double middle = level(a).level();
                qsizetype on = 0;
                for (const Typed* word : std::as_const(words)) {
                    const Line::Extent own = level(word);
                    on += std::abs(own.level() - middle) <= std::max(own.bottom - own.top, 8.0) ? word->strokes.size() : 0;
                }
                if (on > most) {
                    most = on;
                    best = line.slope;
                }
            }
        }
        line.setSlope(best);
        const int number = int(lines.size());
        for (Typed* word : std::as_const(words)) {
            for (const int i : std::as_const(word->strokes)) {
                lines[size_t(word->line)].strokes.removeOne(i);
                line.strokes.append(i);
                lineOf.insert(i, number);
            }
            word->line = number;
            word->extent = level(word);
        }
        lines.push_back(line);
    }
    // What is written into the middle of a word later, like a forgotten dot, belongs to it
    for (const auto& [id, word] : typed) {
        const Line& line = lines[size_t(word.line)];
        for (const int i : std::as_const(line.strokes)) {
            if (isTyped.contains(i)) {
                continue;
            }
            const Line::Extent extent = line.extentOf(i);
            if (extent.middle() > word.extent.from && extent.middle() < word.extent.to
                && extent.level() > word.extent.top && extent.level() < word.extent.bottom) {
                isTyped.insert(i);
            }
        }
    }

    // ----- Reading the rest -----
    QVector<InkLine> read;
    for (size_t n = 0; n < lines.size(); ++n) {
        Line& line = lines[n];
        if (line.strokes.isEmpty()) {
            continue;
        }
        std::sort(line.strokes.begin(), line.strokes.end());
        if (!waitForPen()) {
            return read;
        }
        struct Part {
            double at;
            const QString* word;  // or a stroke
            int stroke;
        };
        QVector<Part> parts;
        Line::Extent whole;
        QVector<double> levels;
        for (const int i : std::as_const(line.strokes)) {
            const Line::Extent extent = line.extentOf(i);
            whole.add(extent);
            if (!isTyped.contains(i)) {
                parts.append({extent.middle(), nullptr, i});
            }
            for (const StrokePoint& point : all[i].ink.points) {
                levels.append(line.turned(point.pos).y());
            }
        }
        for (const auto& [id, word] : typed) {
            if (word.line == int(n)) {
                parts.append({word.extent.middle(), &id, -1});
            }
        }
        std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.at < b.at; });
        // Words that lie on top of each other may be in any order then. Those that were typed
        // together keep the one in which they were typed: that is the order of their ids
        QHash<QString, QVector<Part*>> ofLine;
        for (Part& part : parts) {
            if (part.word) {
                if (const QString id = all[typed[*part.word].strokes.first()].says.line; !id.isEmpty()) {
                    ofLine[id].append(&part);
                }
            }
        }
        for (const QVector<Part*>& places : std::as_const(ofLine)) {
            QVector<const QString*> words;
            for (const Part* part : places) {
                words.append(part->word);
            }
            std::sort(words.begin(), words.end(), [](const QString* a, const QString* b) { return *a < *b; });
            for (qsizetype i = 0; i < places.size(); ++i) {
                places[i]->word = words[i];
            }
        }

        InkLine out;
        out.math = line.math;
        m_ofLine.clear();
        QVector<int> free;
        const auto readFree = [&] {
            if (!free.isEmpty()) {
                std::sort(free.begin(), free.end());
                out.words += readWell(line, free, result);
                free.clear();
            }
        };
        for (const Part& part : std::as_const(parts)) {
            if (!part.word) {
                free.append(part.stroke);
                continue;
            }
            readFree();
            const Typed& own = typed[*part.word];
            InkWord word;
            word.text = all[own.strokes.first()].says.text;
            word.from = own.extent.from;
            word.to = own.extent.to;
            word.typed = true;
            out.words.append(word);
        }
        readFree();
        if (isCancelled() || !result.failure.isEmpty()) {
            return read;
        }
        if (out.words.isEmpty()) {
            continue;  // nothing that can be read
        }

        out.thorough = std::exchange(m_ofLine, {});

        // As high as most of it, without the longest tails
        const auto level = [&](double part) {
            const auto at = levels.begin() + qsizetype(part * double(levels.size() - 1));
            std::nth_element(levels.begin(), at, levels.end());
            return *at;
        };
        double top = level(0.03), bottom = level(0.97);
        const double margin = std::max(2.0, (bottom - top) * 0.1);
        top -= margin;
        bottom += margin;
        const auto rounded = [](double value) { return std::round(value * 100) / 100; };
        const QPointF at = line.back({whole.from, (top + bottom) / 2});
        out.at = {rounded(at.x()), rounded(at.y())};
        out.slope = line.slope;
        out.top = rounded(-(bottom - top) / 2);
        out.bottom = -out.top;
        for (InkWord& word : out.words) {
            word.from = rounded(word.from - whole.from);
            word.to = rounded(word.to - whole.from);
            for (double& cut : word.cuts) {
                cut = rounded(cut - whole.from);
            }
            result.words += !word.text.trimmed().isEmpty();
        }
        if (m_job.isCanvas) {
            for (const int i : std::as_const(line.strokes)) {
                out.strokes.append(QString::number(i));  // readTiles() knows their pieces
            }
        } else {
            for (const int i : std::as_const(line.strokes)) {
                out.strokes.append(all[i].ink.id);
            }
        }
        read.append(out);
    }
    return read;
}

// ============================================================================
// A piece of a line
// ============================================================================

/// What is tidied is the same ink, so what was read of it still holds. It has other ids now, and the
/// line isn't slanted any more, but it is known which strokes it was made of
const InkThorough* InkReader::saidOfTidied(const Line& line, const QVector<int>& strokes) const
{
    QStringList now, before;
    bool tidied = false;
    for (const int i : strokes) {
        const InkPieces::Stroke& stroke = (*line.all)[i];
        if (stroke.pieces.size() != 1) {
            return nullptr;
        }
        tidied = tidied || !stroke.ink.was.isEmpty();
        now.append(stroke.ink.id);
        before.append(stroke.ink.was.isEmpty() ? stroke.ink.id : stroke.ink.was.id());
    }
    if (!tidied) {
        return nullptr;
    }
    for (const QStringList& ids : {before, now}) {
        if (const QString* ink = m_saidOf.object(sameStrokes(ids))) {
            return m_said.object(*ink);
        }
    }
    return nullptr;
}

QVector<InkWord> InkReader::readWell(const Line& line, const QVector<int>& strokes, Result& result)
{
    QCryptographicHash hash(QCryptographicHash::Sha1);
    hash.addData(QByteArray::number(line.slope, 'f', 4));
    for (const int i : strokes) {
        for (const InkPieces::Piece& piece : (*line.all)[i].pieces) {
            hash.addData(piece.id.toLatin1());
        }
    }
    // And which of them are one word, as far as the network says
    for (const QVector<int>& word : line.words) {
        hash.addData("|");
        for (const int i : word) {
            if (const qsizetype k = strokes.indexOf(i); k >= 0) {
                hash.addData(QByteArray::number(k) + ' ');
            }
        }
    }
    const QByteArray key = hash.result();
    QVector<InkWord> words = readSegment(line, strokes, key, result);
    if (isCancelled() || !result.failure.isEmpty()) {
        return {};
    }

    const Line::Extent whole = line.extentOf(strokes);
    const QString ink = QString::fromLatin1(key.toHex().left(24));
    const InkThorough* said = m_said.object(ink);
    if (!said) {
        said = saidOfTidied(line, strokes);
    }
    if (said) {
        m_ofLine.append(*said);
        if (!said->text.isEmpty()) {
            ThoroughText::Said text{said->text, {}};
            for (const char sure : said->sure) {
                text.sure.append(float(sure - '0') / 9);
            }
            QVector<Span> spans;
            for (const int i : strokes) {
                const Line::Extent extent = line.extentOf(i);
                spans.append({extent.from - whole.from, extent.to - whole.from});
            }
            words = ThoroughText::lay(text, words, spans, {0, whole.to - whole.from});
        }
    } else if (m_job.thorough && (m_job.only.isEmpty() || std::any_of(strokes.cbegin(), strokes.cend(), [&](int i) {
                   const auto& pieces = (*line.all)[i].pieces;
                   return std::any_of(pieces.cbegin(), pieces.cend(), [&](const InkPieces::Piece& piece) { return m_job.only.contains(piece.id); });
               }))) {
        Wanted wanted;
        wanted.ink = ink;
        for (const int i : strokes) {
            LinePicture::Stroke stroke;
            for (const StrokePoint& point : (*line.all)[i].ink.points) {
                const QPointF p = line.turned(point.pos);
                stroke.push_back({p.x() - whole.from, p.y() - whole.top});
            }
            wanted.strokes.push_back(std::move(stroke));
        }
        InkLine own;
        own.words = words;
        wanted.small = own.text();
        result.wanted.append(wanted);
    }
    for (InkWord& word : words) {
        word.from += whole.from;
        word.to += whole.from;
        for (double& cut : word.cuts) {
            cut += whole.from;
        }
    }
    return words;
}

/// Places from the beginning of the piece
QVector<InkWord> InkReader::readSegment(const Line& line, const QVector<int>& strokes, const QByteArray& key, Result& result)
{
    if (const QVector<InkWord>* known = m_segments.object(key)) {
        return *known;
    }
    const Line::Extent whole = line.extentOf(strokes);

    // Level, and at the same place wherever it is on the canvas
    QVector<VectorStroke> ink;
    QVector<Span> spans;
    QHash<int, int> indexOf;
    for (const int i : strokes) {
        VectorStroke stroke = (*line.all)[i].ink;
        Span span(std::numeric_limits<double>::max(), std::numeric_limits<double>::lowest());
        for (StrokePoint& point : stroke.points) {
            const QPointF p = line.turned(point.pos);
            point.pos = {std::round((p.x() - whole.from) * 64) / 64, std::round((p.y() - whole.top) * 64) / 64};
            span = {std::min(span.first, point.pos.x()), std::max(span.second, point.pos.x())};
        }
        stroke.updateBoundingBox();
        indexOf.insert(i, int(ink.size()));
        ink.append(stroke);
        spans.append(span);
    }
    m_engine->takeFailure();
    m_engine->setOneLine(true);
    m_engine->clearStrokes();
    m_engine->addStrokes(ink);
    QVector<OcrEngine::Result> texts = m_engine->analyze();
    m_engine->clearStrokes();
    if (const QString failure = m_engine->takeFailure(); !failure.isEmpty()) {
        result.failure = failure;
        return {};
    }
    if (isCancelled()) {
        return {};  // only a part of it may have been read
    }
    ++result.lines;
    std::stable_sort(texts.begin(), texts.end(), [](const OcrEngine::Result& a, const OcrEngine::Result& b) { return a.boundingRect.left() < b.boundingRect.left(); });

    QVector<InkWord> words;
    const Span all(0, whole.to - whole.from);
    for (const OcrEngine::Result& text : std::as_const(texts)) {
        const QStringList tokens = InkWords::split(text.text);
        if (tokens.isEmpty()) {
            continue;
        }
        const Span own = texts.size() == 1 ? all : Span(text.boundingRect.left(), text.boundingRect.right());

        // Where the engine sees each character, without spaces
        QVector<Span> characters;
        QString seen;
        QHash<qsizetype, const OcrEngine::Result::WordSegment*> segmentAt;
        for (const auto& segment : text.wordSegments) {
            segmentAt.insert(seen.size(), &segment);
            const QRectF& box = segment.boundingRect;
            const bool each = segment.charBoundingBoxes.size() == segment.text.size();
            for (qsizetype k = 0; k < segment.text.size(); ++k) {
                if (segment.text[k].isSpace()) {
                    continue;
                }
                const double step = box.width() / double(segment.text.size());
                seen += segment.text[k];
                characters.append(each ? Span(segment.charBoundingBoxes[k].left(), segment.charBoundingBoxes[k].right())
                                       : Span(box.left() + step * double(k), box.left() + step * double(k + 1)));
            }
        }
        QString said = text.text;
        said.remove(QLatin1Char(' '));
        const bool hasPlaces = seen == said && (text.wordSegments.size() > 1 || !text.wordSegments.first().charBoundingBoxes.isEmpty());

        QVector<Span> places;
        const bool isLatin = std::none_of(said.cbegin(), said.cend(), isCjkLikeChar);
        QVector<Span> network;
        for (const QVector<int>& word : line.words) {
            Span span(std::numeric_limits<double>::max(), std::numeric_limits<double>::lowest());
            for (const int i : word) {
                if (const int k = indexOf.value(i, -1); k >= 0) {
                    span = {std::min(span.first, spans[k].first), std::max(span.second, spans[k].second)};
                }
            }
            if (span.first <= span.second) {
                network.append(span);
            }
        }
        std::sort(network.begin(), network.end());
        if (isLatin && texts.size() == 1 && network.size() == tokens.size()) {
            places = network;
        } else if (hasPlaces) {
            qsizetype at = 0;
            for (const QString& token : tokens) {
                const qsizetype size = token.endsWith(QLatin1Char(' ')) ? token.size() - 1 : token.size();
                places.append({characters[at].first, characters[at + size - 1].second});
                at += size;
            }
        } else {
            places = InkWords::guess(tokens, spans, own);
        }
        const QVector<Span> rough = places;
        if (places != network) {
            places = InkWords::fitted(places, spans, InkWords::assign(spans, places));
        }
        qsizetype at = 0;
        for (qsizetype k = 0; k < tokens.size(); ++k) {
            InkWord word;
            word.text = tokens[k];
            word.from = std::clamp(places[k].first, all.first, all.second);
            word.to = std::clamp(places[k].second, word.from, all.second);
            if (k > 0 && word.from < words.last().from) {
                word.from = words.last().from;  // in the order it is read
                word.to = std::max(word.to, word.from);
            }
            const qsizetype size = word.text.endsWith(QLatin1Char(' ')) ? word.text.size() - 1 : word.text.size();
            if (hasPlaces && size > 1 && rough[k].second > rough[k].first) {
                // The characters, moved with their word
                const double scale = (word.to - word.from) / (characters[at + size - 1].second - characters[at].first);
                double least = word.from;
                for (qsizetype c = 0; c < word.text.size(); ++c) {
                    const double place = c < size ? word.from + (characters[at + c].first - characters[at].first) * scale : word.to;
                    least = std::clamp(place, least, word.to);
                    word.cuts.append(least);
                }
                word.cuts.append(word.to);
            }
            const auto* segment = hasPlaces ? segmentAt.value(at) : nullptr;
            at += size;
            word.sure = m_engine->providesConfidence() ? double(text.confidence) : 1;
            if (segment && segment->sure >= 0 && segment->text == word.text.trimmed()) {
                word.sure = double(segment->sure);
                word.others = segment->others;
            }
            words.append(word);
        }
    }
    m_segments.insert(key, new QVector<InkWord>(words));
    return words;
}

// ============================================================================
// Ocr - Implementation
// ============================================================================

#include "Ocr.h"

#include "AppState.h"
#include "Settings.h"
#include "../core/ContainerFile.h"
#include "../core/DocumentManager.h"
#include "../core/DocumentSession.h"
#include "../ocr/OldRecognizedText.h"
#include "../ocr/ReadBefore.h"
#include "../platform/PlatformServices.h"

#include <QGuiApplication>
#include <QJsonArray>

#include <algorithm>
#include <iterator>
#include <utility>

namespace {

constexpr int kPowerMs = 60000;  // until the battery is looked at again

} // namespace

Ocr::Ocr(AppState* app, DocumentManager* notebooks, QObject* parent)
    : QObject(parent)
    , m_app(app)
    , m_notebooks(notebooks)
    , m_reader(new InkReader)
{
    qRegisterMetaType<InkReader::Result>();

    m_thread.setObjectName(QStringLiteral("Handwriting"));
    m_reader->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_reader, &QObject::deleteLater);
    // There, as engines of Windows want to be made on the thread that uses them
    connect(&m_thread, &QThread::started, m_reader, &InkReader::initEngine);

    connect(m_reader, &InkReader::engineReady, this, [this](bool available) {
        m_available = available;
        m_started = true;
        emit changed();
        goOn();
        showNotebook();
    });
    connect(m_reader, &InkReader::message, this, [this](const QString& message) { emit told(message, 8000); });
    connect(m_reader, &InkReader::done, this, &Ocr::isRead);
    connect(m_reader, &InkReader::needs, this, [this](int id, const QVector<InkText::Tile>& tiles) {
        Document* doc = notebookBySession(m_work.notebook);
        if (id != m_job) {
            return;
        }
        std::map<InkText::Tile, InkReader::Source> found;
        for (const InkText::Tile& tile : tiles) {
            if (InkReader::Source source = doc ? sourceOf(doc, tile) : InkReader::Source()) {
                found.emplace(tile, std::move(source));
            }
        }
        inReader([reader = m_reader, id, found] { reader->give(id, found); });
    });

    m_readSoon.setSingleShot(true);
    m_readSoon.setInterval(2000);
    connect(&m_readSoon, &QTimer::timeout, this, &Ocr::readChanged);
    m_restSoon.setSingleShot(true);
    connect(&m_restSoon, &QTimer::timeout, this, &Ocr::goOnWithRest);
    const auto soon = [this] {
        m_used.start();
        if (m_available) {
            m_readSoon.start();
        }
    };
    m_app->follow(&DocumentViewport::strokesChanged, this, soon);
    // What comes into view may never have been read, or by an older version
    m_app->follow(&DocumentViewport::panChanged, this, soon);
    m_app->follow(&DocumentViewport::inkCorrected, this, &Ocr::readCorrected);
    m_app->follow(&DocumentViewport::toolChanged, this, [this](ToolType tool) {
        if (tool == ToolType::Highlighter) {
            readChanged();
        }
    });
    connect(m_app, &AppState::viewChanged, this, &Ocr::showNotebook);
    connect(this, &Ocr::changed, m_app, &AppState::changed);  // the shortcuts and menus are switches as well

    // The pen comes first
    m_isPenUp.setInterval(150);
    connect(&m_isPenUp, &QTimer::timeout, this, &Ocr::giveWay);
    m_app->follow(&DocumentViewport::useBegins, this, [this] {
        m_inUse = m_app->view();
        m_used.start();
        if (m_reading) {
            giveWay();
        }
    });
}

void Ocr::start()
{
    if (!m_thread.isRunning()) {
        m_thread.start(QThread::LowPriority);
    }
}

Ocr::~Ocr()
{
    quit();
}

void Ocr::quit()
{
    if (!m_reader) {
        return;
    }
    m_restSoon.stop();
    forgetRest();
    m_reader->quit();
    m_waiting.clear();
    m_run = {};
    if (m_thread.isRunning()) {
        m_thread.quit();
        m_thread.wait();  // it is deleted there
    } else {
        delete m_reader;
    }
    m_reader = nullptr;
}

Document* Ocr::notebook() const
{
    return m_app->notebook();
}

Document* Ocr::notebookBySession(const QString& id) const
{
    if (Document* inUse = notebook(); inUse && inUse->sessionId() == id) {
        return inUse;  // nearly always
    }
    for (int i = 0; i < m_notebooks->documentCount(); ++i) {
        Document* notebook = m_notebooks->documentAt(i);
        if (notebook && notebook->sessionId() == id) {
            return notebook;
        }
    }
    return nullptr;
}

void Ocr::giveWay()
{
    const bool resting = m_reading && m_inUse && m_inUse->isInUse();
    if (m_reader) {
        m_reader->rest(resting);
    }
    resting ? m_isPenUp.start() : m_isPenUp.stop();
}

// ===== The notebook in use =====

void Ocr::showNotebook()
{
    const Document* doc = notebook();
    if (!doc || doc->sessionId() != m_rest.notebook) {
        forgetRest();
    }
    if (doc) {
        if (m_available) {
            m_readSoon.start();
            m_restSoon.start(m_quietMs);
        }
        emit changed();
    }
}

bool Ocr::isAutomatic() { return Settings::get(Option::readsByItself); }

void Ocr::setAutomatic(bool automatic) { Settings::set(Option::readsByItself, automatic); }

void Ocr::settingsChanged()
{
    forgetRest();
    showNotebook();
}

// ===== The rest of it, when there is time =====

void Ocr::forgetRest()
{
    if (m_rest.before) {
        inReader([before = m_rest.before] { before->save(); });
    }
    const bool wasKnown = m_rest.isKnown;
    m_rest = {false, {}, {}, nullptr, m_rest.number + 1};
    if (wasKnown) {
        emit leftChanged();
    }
}

bool Ocr::isQuiet() const
{
    if (m_app->view() && m_app->view()->isInUse()) {
        return false;
    }
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || defined(Q_OS_HARMONY)
    if (QGuiApplication::applicationState() != Qt::ApplicationActive) {
        return false;
    }
#endif
    return !m_used.isValid() || m_used.elapsed() >= m_quietMs;
}

void Ocr::goOnWithRest()
{
    Document* doc = notebook();
    if (!doc || !m_available || !isAutomatic() || doc->isReadOnly() || doc->bundlePath().isEmpty() || (m_rest.isKnown && m_rest.names.isEmpty())) {
        return;  // showNotebook() begins again
    }
    if (!isQuiet() || m_reading || !m_waiting.isEmpty() || m_run.on) {
        m_restSoon.start(m_quietMs);
    } else if (!PlatformServices::instance().power().isPlenty()) {
        m_restSoon.start(kPowerMs);
    } else if (!m_rest.isKnown) {
        findRest();
    } else {
        goOn();
    }
}

void Ocr::findRest()
{
    const Document* doc = notebook();
    m_rest.notebook = doc->sessionId();
    const int number = ++m_rest.number;
    const QString by = (QStringList(QString::number(InkText::kGeneration)) + doc->alsoRead()).join(QLatin1Char(' '));
    inReader([this, number, bundle = doc->bundlePath(), file = ReadBefore::fileFor(doc->id), by] {
        const auto before = std::make_shared<ReadBefore>(bundle, file, by);
        QMetaObject::invokeMethod(this, [this, number, before, names = before->left()] {
            Document* doc = notebook();
            if (number != m_rest.number || !doc) {
                return;
            }
            // What is near comes first. The next one is the last
            const int here = m_app->page();
            QVector<std::pair<qint64, QString>> order;
            order.reserve(names.size());
            for (const QString& name : names) {
                if (doc->isEdgeless()) {
                    const qint64 x = name.section(QLatin1Char(','), 0, 0).toInt(), y = name.section(QLatin1Char(','), 1).toInt();
                    order.append({x * x + y * y, name});
                } else if (const int page = doc->pageIndexByUuid(name); page >= 0) {
                    order.append({qAbs(page - here), name});
                }
            }
            std::sort(order.begin(), order.end(), std::greater<>());
            m_rest.names.clear();
            for (const auto& one : std::as_const(order)) {
                m_rest.names.append(one.second);
            }
            m_rest.before = before;
            m_rest.isKnown = true;
            emit leftChanged();
            goOnWithRest();
        }, Qt::QueuedConnection);
    });
}

bool Ocr::nextOfRest(Work& work)
{
    const Document* doc = notebook();
    if (!doc || !m_rest.isKnown || m_rest.notebook != doc->sessionId() || m_rest.names.isEmpty() || !isAutomatic() || !m_available) {
        return false;
    }
    if (!isQuiet() || !PlatformServices::instance().power().isPlenty()) {
        m_restSoon.start(m_quietMs);
        return false;
    }
    const QString name = m_rest.names.constLast();
    work.why = Work::Rest;
    work.notebook = m_rest.notebook;
    if (doc->isEdgeless()) {
        work.tiles = {{name.section(QLatin1Char(','), 0, 0).toInt(), name.section(QLatin1Char(','), 1).toInt()}};
    } else {
        work.page = name;
    }
    return true;
}

void Ocr::restIsRead(const Work& work, bool failed)
{
    if (work.notebook != m_rest.notebook || m_rest.names.isEmpty()) {
        return;
    }
    if (failed) {
        forgetRest();  // until the notebook is opened again
        m_rest.notebook = work.notebook;
        m_rest.isKnown = true;
        return;
    }
    const QString name = m_rest.names.takeLast();
    inReader([before = m_rest.before, name, isLast = m_rest.names.isEmpty()] {
        before->done(name);
        before->save(!isLast);
    });
    emit leftChanged();
}

// ===== What is to be read =====

void Ocr::add(const Work& work)
{
    if (work.page.isEmpty() && work.tiles.isEmpty()) {
        return;
    }
    for (Work& other : m_waiting) {
        if (other.notebook == work.notebook && other.page == work.page && other.why == work.why && work.why != Work::Look) {
            for (const Document::TileCoord& tile : work.tiles) {
                if (!other.tiles.contains(tile)) {
                    other.tiles.append(tile);
                }
            }
            return;
        }
    }
    // What the user waits for comes first
    const auto place = work.why == Work::Asked || work.why == Work::Look
        ? std::find_if(m_waiting.begin(), m_waiting.end(), [](const Work& other) { return other.why != Work::Asked; })
        : m_waiting.end();
    m_waiting.insert(place, work);
    goOn();
}

void Ocr::readPage()
{
    Document* doc = notebook();
    if (!doc) {
        return;
    }
    emit told(QCoreApplication::translate("MainWindow", "Scanning..."), 0);
    m_page = {};
    Work work;
    work.why = Work::Asked;
    work.notebook = doc->sessionId();
    if (doc->isEdgeless()) {
        work.tiles = m_app->view()->visibleTiles();
        const auto changed = m_app->view()->session()->takeTilesToRead();
        for (const Document::TileCoord& tile : changed) {
            if (!work.tiles.contains(tile)) {
                work.tiles.append(tile);
            }
        }
        if (work.tiles.isEmpty()) {
            emit reported(m_page);
        }
        add(work);
        return;
    }
    QVector<int> pages = m_app->view()->visiblePages();
    if (pages.isEmpty()) {
        pages.append(m_app->page());
    }
    for (const int i : std::as_const(pages)) {
        work.page = doc->pageUuidAt(i);
        add(work);
    }
}

int Ocr::look(const QString& notebook, const QString& page, const QVector<Document::TileCoord>& tiles, const QSet<QString>& only)
{
    Work work;
    work.why = Work::Look;
    work.notebook = notebook;
    work.page = page;
    work.tiles = tiles;
    work.only = only;
    work.number = ++m_looks;
    // (not at once: who asks hasn't got the number yet)
    QMetaObject::invokeMethod(this, [this, work] { add(work); }, Qt::QueuedConnection);
    return work.number;
}

void Ocr::learn(const QVector<InkThorough>& said)
{
    inReader([reader = m_reader, said] { reader->learn(said); });
}

void Ocr::readChanged()
{
    Document* doc = notebook();
    if (!doc || !m_available) {
        return;
    }
    if (m_app->view()->isInUse()) {
        m_readSoon.start();
        return;
    }
    Work work;
    work.notebook = doc->sessionId();
    // Who takes up the highlighter wants to select words
    const bool automatic = isAutomatic() || m_app->tool() == ToolType::Highlighter;
    const QStringList also = doc->alsoRead();
    // Otherwise only what was read before, by less than there is now
    const auto wanted = [automatic, &also](const Page* page) {
        return page && (automatic ? page->inkText.isOutdated(*page, also)
                                  : page->inkText.generation() < InkText::kGeneration && !page->inkText.lines.isEmpty());
    };
    if (doc->isEdgeless()) {
        if (automatic) {
            work.tiles = m_app->view()->session()->takeTilesToRead();
        }
        const auto seen = m_app->view()->visibleTiles();
        for (const Document::TileCoord& tile : seen) {
            if (!work.tiles.contains(tile) && (wanted(doc->getTile(tile.first, tile.second)) || (automatic && doc->isInkOutdated(tile)))) {
                work.tiles.append(tile);
            }
        }
        add(work);
        return;
    }
    QStringList pages;
    if (automatic) {
        pages = m_app->view()->session()->takePagesToRead();
    }
    const auto seen = m_app->view()->visiblePages();
    for (const int i : seen) {
        const QString uuid = doc->pageUuidAt(i);
        if (!pages.contains(uuid) && doc->isPageLoaded(i) && wanted(doc->page(i))) {
            pages.append(uuid);
        }
    }
    for (const QString& page : std::as_const(pages)) {
        work.page = page;
        add(work);
    }
}

void Ocr::readCorrected()
{
    Document* doc = notebook();
    if (!doc || !m_available) {
        return;
    }
    Work work;
    work.notebook = doc->sessionId();
    if (doc->isEdgeless()) {
        work.tiles = m_app->view()->session()->takeTilesToRead();
        add(work);
        return;
    }
    const QStringList pages = m_app->view()->session()->takePagesToRead();
    for (const QString& page : pages) {
        work.page = page;
        add(work);
    }
}

void Ocr::readAll()
{
    const Document* doc = notebook();
    if (!doc) {
        return;
    }
    emit told(QCoreApplication::translate("MainWindow", "Scanning all pages..."), 0);
    m_run = {};
    m_run.on = true;
    m_run.notebook = doc->sessionId();
    m_run.report.what = Report::All;
    m_run.report.notebook = m_run.notebook;
    if (doc->isEdgeless()) {
        m_run.tiles = doc->allKnownTileCoords();
    } else {
        m_run.pages.reserve(doc->pageCount());
        for (int i = 0; i < doc->pageCount(); ++i) {
            m_run.pages.append(doc->pageUuidAt(i));
        }
    }
    emit progressChanged();
    goOn();
}

void Ocr::stopReading()
{
    m_run.pages.clear();
    m_run.tiles.clear();
    m_run.next = 0;
}

qreal Ocr::progress() const
{
    return m_run.on ? (m_run.all() > 0 ? qreal(m_run.next) / m_run.all() : 1.0) : -1;
}

bool Ocr::nextOfAll(Work& work)
{
    Document* doc = notebookBySession(m_run.notebook);
    while (m_run.on && doc && m_run.next < m_run.all()) {
        const int i = m_run.next++;
        work.why = Work::All;
        work.notebook = m_run.notebook;
        if (!m_run.tiles.isEmpty()) {
            work.tiles = {m_run.tiles.at(i)};
            return true;
        }
        const int index = doc->pageIndexByUuid(m_run.pages.at(i));
        if (index < 0) {
            continue;  // deleted meanwhile
        }
        if (!doc->isPageLoaded(index) && !doc->pageNeedsFile(index)) {
            ++m_run.report.read;  // a PDF page with nothing on it
            continue;
        }
        work.page = m_run.pages.at(i);
        return true;
    }
    if (m_run.on) {
        const Report report = m_run.report;
        m_run = {};
        emit progressChanged();
        emit reported(report);
        QString message = QCoreApplication::translate("MainWindow", "OCR complete: %1 pages scanned, %2 with text")
                              .arg(report.read).arg(report.withText);
        if (report.failed > 0) {
            message = QCoreApplication::translate("MainWindow", "%1 pages could not be read: %2").arg(report.failed).arg(report.failure)
                      + QLatin1Char(' ') + message;
        }
        emit told(message, 15000);
    }
    return false;
}

// ===== One after the other =====

InkReader::Source Ocr::sourceOf(Document* doc, Document::TileCoord tile) const
{
    if (doc->isTileLoaded(tile)) {
        const Page* page = doc->getTile(tile.first, tile.second);
        return [container = InkPieces::Container::of(*page)] { return container; };
    }
    if (!doc->tileExistsOnDisk(tile)) {
        return {};
    }
    return [request = doc->tileRequest(tile), make = doc->tileMaker()] {
        ContainerFile file = ContainerFile::read(request, false);
        // Nothing but the ink, and what older versions noted about it
        QJsonArray boxes;
        const QJsonArray objects = file.json.value(QLatin1String("objects")).toArray();
        std::copy_if(objects.cbegin(), objects.cend(), std::back_inserter(boxes), [](const QJsonValue& object) { return OldRecognizedText::isBox(object.toObject()); });
        file.json[QLatin1String("objects")] = boxes;
        const std::unique_ptr<Page> page = file.status == ContainerFile::Status::Ok ? make(std::move(file), request.bundlePath) : nullptr;
        return page ? InkPieces::Container::of(*page) : InkPieces::Container();
    };
}

bool Ocr::begin(const Work& work)
{
    Document* doc = notebookBySession(work.notebook);
    if (!doc) {
        return false;  // closed meanwhile
    }
    InkReader::Job job;
    job.id = m_job + 1;
    job.isCanvas = doc->isEdgeless();
    job.also = doc->alsoRead();
    job.onlyOutdated = work.why == Work::Rest;
    job.thorough = work.why == Work::Look;
    job.only = work.only;
    if (job.isCanvas) {
        job.changed = work.tiles;
        for (const Document::TileCoord& tile : work.tiles) {
            if (InkReader::Source source = sourceOf(doc, tile)) {
                job.containers.emplace(tile, std::move(source));
            }
        }
    } else {
        const int index = doc->pageIndexByUuid(work.page);
        job.page = work.page;
        if (index < 0) {
            return false;
        }
        if (doc->isPageLoaded(index)) {
            job.containers.emplace(InkText::Tile(0, 0), [container = InkPieces::Container::of(*doc->page(index))] { return container; });
        } else if (doc->pageNeedsFile(index)) {
            job.containers.emplace(InkText::Tile(0, 0), [request = doc->pageRequest(index)] {
                ContainerFile file = ContainerFile::read(request, false);
                const QJsonObject sidecar = file.ocr;
                const std::unique_ptr<Page> page = file.status == ContainerFile::Status::Ok
                    ? Page::fromJson(file.json, std::move(file.layers)) : nullptr;
                if (!page) {
                    return InkPieces::Container();
                }
                OldRecognizedText::readSidecar(*page, sidecar, false);
                return InkPieces::Container::of(*page);
            });
        } else {
            return false;
        }
    }
    m_work = work;
    ++m_job;
    m_reading = true;
    giveWay();
    inReader([reader = m_reader, job] { reader->start(job); });
    return true;
}

void Ocr::goOn()
{
    while (m_started && !m_reading) {
        Work work;
        if (!m_waiting.isEmpty()) {
            work = m_waiting.takeFirst();
        } else if (!nextOfAll(work) && !nextOfRest(work)) {
            return;
        }
        const bool begun = begin(work);
        if (!begun && work.why == Work::Rest) {
            restIsRead(work, false);  // a page that is gone
        }
        if (!begun && work.why == Work::Look) {
            emit looked(work.number, {}, 0, QStringLiteral("gone"));
        }
        if (!begun && work.why == Work::Asked && std::none_of(m_waiting.cbegin(), m_waiting.cend(), [](const Work& w) { return w.why == Work::Asked; })) {
            emit reported(m_page);
        }
    }
}

void Ocr::isRead(const InkReader::Result& result)
{
    if (!m_reading || result.id != m_job) {
        return;
    }
    m_reading = false;
    giveWay();
    const Work work = std::exchange(m_work, {});
    Document* doc = notebookBySession(work.notebook);
    if (doc && result.failure.isEmpty()) {
        store(doc, result);
    }
    for (const QString& script : result.broken) {
        emit scriptBroken(script);
    }

    if (work.why == Work::All && m_run.on && work.notebook == m_run.notebook) {
        if (result.failure.isEmpty()) {
            ++m_run.report.read;
            m_run.report.withText += result.words > 0;
        } else {
            ++m_run.report.failed;
            m_run.report.failure = result.failure;
        }
        emit progressChanged();
    } else if (work.why == Work::Asked) {
        m_page.words += result.words;
        if (!result.failure.isEmpty()) {
            ++m_page.failed;
            m_page.failure = result.failure;
        }
        if (std::none_of(m_waiting.cbegin(), m_waiting.cend(), [](const Work& w) { return w.why == Work::Asked; })) {
            emit told(m_page.words > 0 ? QCoreApplication::translate("MainWindow", "Done: %1 words").arg(m_page.words)
                                       : QCoreApplication::translate("MainWindow", "No text was recognized"), 10000);
            emit reported(m_page);
        }
    } else if (work.why == Work::Rest) {
        restIsRead(work, !result.failure.isEmpty());
    } else if (work.why == Work::Look) {
        emit looked(work.number, result.wanted, result.words, result.failure);
    } else if (work.why == Work::Changed && result.failure.isEmpty()) {
        emit changedIsRead(work.notebook, work.page, work.tiles);
    } else if (!result.failure.isEmpty()) {
        Report report;
        report.what = Report::Failed;
        report.failed = 1;
        report.failure = result.failure;
        emit reported(report);
    }
    if (!result.failure.isEmpty() && doc && doc == notebook() && work.why != Work::Rest && work.why != Work::Look) {
        emit told(QCoreApplication::translate("MainWindow", "OCR error: %1").arg(result.failure), 8000);
    }
    goOn();
}

void Ocr::store(Document* doc, const InkReader::Result& result)
{
    const bool keeps = !doc->isReadOnly();  // otherwise only what is open gets its text, for the search
    const auto session = DocumentSession::of(doc);
    for (const InkReader::Read& read : result.read) {
        if (doc->isEdgeless()) {
            // Another one may have been drawn on or unloaded meanwhile. It will be read again then
            if (doc->isTileLoaded(read.tile) || (keeps && read.savePage)) {
                if (Page* tile = doc->getTile(read.tile.first, read.tile.second)) {
                    tile->inkText = read.text;
                    if (keeps) {
                        doc->saveTileOcr(read.tile);
                    }
                }
            } else if (keeps && doc->tileExistsOnDisk(read.tile)) {
                doc->saveTileOcr(read.tile, read.text);
            }
            continue;
        }
        const int index = doc->pageIndexByUuid(read.page);
        if (index < 0) {
            continue;
        }
        if (doc->isPageLoaded(index) || (keeps && read.savePage)) {
            if (Page* page = doc->page(index)) {
                page->inkText = read.text;
                if (keeps) {
                    doc->savePageOcr(read.page, page);
                }
            }
        } else if (keeps) {
            doc->savePageOcr(read.page, read.text);
        }
        session->noteRecognizedText(index);
    }
    if (doc->isEdgeless() && !result.read.isEmpty()) {
        session->noteRecognizedText(-1);
    }
}

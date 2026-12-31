// ============================================================================
// Ocr - Implementation
// ============================================================================

#include "Ocr.h"

#include "AppState.h"
#include "Settings.h"
#include "../core/DocumentManager.h"
#include "../core/DocumentSession.h"
#include "../objects/OcrTextObject.h"
#include "../objects/TextBoxObject.h"
#include "../strokes/Shape.h"

#include <QCoreApplication>
#include <QLocale>

#include <algorithm>
#include <iterator>
#include <utility>

namespace {

QVector<VectorStroke> strokesOf(const Page* page)
{
    QVector<VectorStroke> strokes;
    for (const auto& layer : page->vectorLayers) {
        if (layer && layer->visible) {
            // A box around a word is no letter
            const QVector<VectorStroke>& all = layer->strokes();
            std::copy_if(all.cbegin(), all.cend(), std::back_inserter(strokes), [](const VectorStroke& stroke) { return !Shape::mayBe(stroke); });
        }
    }
    return strokes;
}

/// How recognized text follows the lines or boxes of its page
OcrSnapParams snapOf(const Document* notebook, const Page* page)
{
    OcrSnapParams snap;
    snap.enabled = notebook->ocrSnapToBackground;
    snap.cjkGridMode = notebook->resolveOcrCjkGridMode();
    snap.gridSpacing = page->gridSpacing;
    snap.lineSpacing = page->lineSpacing;
    snap.backgroundIsGrid = page->backgroundType == Page::BackgroundType::Grid;
    snap.backgroundIsLines = page->backgroundType == Page::BackgroundType::Lines;
    return snap;
}

void applySnap(OcrTextObject* text, const OcrSnapParams& snap)
{
    text->ocrSnapEnabled = snap.enabled && (snap.backgroundIsGrid || snap.backgroundIsLines);
    text->ocrCjkGridMode = text->ocrSnapEnabled && snap.backgroundIsGrid && snap.cjkGridMode;
    // The size of the boxes only matters with a character in each
    text->ocrGridSpacing = text->ocrCjkGridMode ? snap.gridSpacing : snap.lineSpacing;
}

QString tileName(const Document::TileCoord& tile)
{
    return QStringLiteral("%1,%2").arg(tile.first).arg(tile.second);
}

/// "notebook's session id|page's UUID or tile's x,y"
QString idOf(const Document* notebook, const QString& page)
{
    return notebook->sessionId() + QLatin1Char('|') + page;
}

template <typename Function>
void forRecognizedText(const Page* page, Function function)
{
    for (const auto& object : page->objects) {
        if (object && object->type() == QLatin1String("ocr_text")) {
            function(static_cast<OcrTextObject*>(object.get()));
        }
    }
}

template <typename Function>
void forLoadedPages(Document* notebook, Function function)
{
    if (notebook->isEdgeless()) {
        for (const auto& tile : notebook->allLoadedTileCoords()) {
            if (Page* page = notebook->getTile(tile.first, tile.second)) {
                function(page, tileName(tile));
            }
        }
    } else {
        for (int i : notebook->loadedPageIndices()) {
            if (Page* page = notebook->page(i)) {
                function(page, page->uuid);
            }
        }
    }
}

} // namespace

Ocr::Ocr(AppState* app, DocumentManager* notebooks, QObject* parent)
    : QObject(parent)
    , m_app(app)
    , m_notebooks(notebooks)
    , m_worker(new OcrWorker)
{
    qRegisterMetaType<QVector<OcrTextBlock>>("QVector<OcrTextBlock>");

    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    // There, as engines of Windows want to be made on the thread that uses them
    connect(&m_thread, &QThread::started, m_worker, &OcrWorker::initEngine);

    connect(m_worker, &OcrWorker::engineReady, this, [this](bool available) {
        m_available = available;
        emit changed();
    });
    connect(m_worker, &OcrWorker::languagesAvailable, this, [this](const QStringList& languages) {
        m_languages = languages;
        emit changed();
    });
    connect(m_worker, &OcrWorker::downloadedLanguagesAvailable, this, [this](const QStringList& languages) {
        m_downloaded = languages;
        emit changed();
    });
    connect(m_worker, &OcrWorker::autoLanguageSupported, this, [this](bool supported) {
        m_findsLanguage = supported;
        emit changed();
    });
    connect(m_worker, &OcrWorker::confidenceSupported, this, [this](bool supported) {
        m_scores = supported;
        showOnLoadedPages();
        emit changed();
    });
    connect(m_worker, &OcrWorker::statusMessage, this, [this](const QString& message) { emit told(message, 8000); });
    connect(m_worker, &OcrWorker::resultsReady, this, &Ocr::pageRead);
    connect(m_worker, &OcrWorker::batchFinished, this, [this](int read, int withText) {
        if (!std::exchange(m_run.waitingForOther, false)) {
            m_run.read += read;
            m_run.withText += withText;
        }
        readNextPages();
    });
    connect(m_worker, &OcrWorker::error, this, [this](const QString& id, const QString& message) {
        const int separator = id.indexOf(QLatin1Char('|'));
        if (m_run.waiting && !m_run.waitingForOther) {
            ++m_run.failed;
            m_run.failure = message;
        } else if (m_asked.contains(id)) {
            ++m_page.failed;
            m_page.failure = message;
            askedIsDone(id);
        } else {
            emit reported({Report::Failed, 0, 0, 0, 1, false, message, {}});
        }
        // Only what went wrong in the notebook the user is looking at
        if (separator <= 0 || (notebook() && notebook()->sessionId() == id.left(separator))) {
            emit told(QCoreApplication::translate("MainWindow", "OCR error: %1").arg(message), 8000);
        }
    });

    m_readSoon.setSingleShot(true);
    m_readSoon.setInterval(5000);
    connect(&m_readSoon, &QTimer::timeout, this, &Ocr::readChanged);
    m_app->follow(&DocumentViewport::strokesChanged, this, [this] {
        if (isAutomatic()) {
            m_readSoon.start();
        }
    });
    connect(m_app, &AppState::viewChanged, this, &Ocr::showNotebook);
    connect(this, &Ocr::changed, m_app, &AppState::changed);  // the shortcuts and menus are switches as well

    Settings::instance().onChange(Option::ocrCjkGridMode, this, [this] { settingsChanged(notebook()); });
}

void Ocr::start()
{
    if (!m_thread.isRunning()) {
        m_thread.start();
    }
}

Ocr::~Ocr()
{
    quit();
}

void Ocr::quit()
{
    m_thread.quit();
    m_thread.wait();
}

Document* Ocr::notebook() const
{
    return m_app->notebook();
}

Document* Ocr::notebookBySession(const QString& id) const
{
    for (int i = 0; i < m_notebooks->documentCount(); ++i) {
        Document* notebook = m_notebooks->documentAt(i);
        if (notebook && notebook->sessionId() == id) {
            return notebook;
        }
    }
    return nullptr;
}

// ===== Languages =====

QString Ocr::anyLanguageName() const
{
    if (m_findsLanguage) {
        return QCoreApplication::translate("MainWindow", "Auto-detect (system default)");
    }
    const QString name = QLocale::system().nativeLanguageName();
    return name.isEmpty() ? QCoreApplication::translate("MainWindow", "System default")
                          : QCoreApplication::translate("MainWindow", "System default (%1)").arg(name);
}

QString Ocr::anyLanguageHint() const
{
    if (m_findsLanguage) {
        return QString();
    }
    return QCoreApplication::translate("MainWindow",
                                       "This engine cannot detect the script it is reading. It uses the "
                                       "handwriting recognizer Windows picked for your language, so "
                                       "choose a language below when writing in another script.");
}

void Ocr::useLanguageOf(const Document* notebook)
{
    const QString language = notebook ? notebook->resolveOcrLanguage() : Settings::get(Option::ocrLanguage);
    inWorker([worker = m_worker, language] { worker->setLanguage(language); });
}

void Ocr::setLanguage(Document* notebook, const QString& language)
{
    if (notebook) {
        notebook->ocrLanguage = language;
        notebook->markModified();
    }
    useLanguageOf(notebook);
}

// ===== The notebook in use =====

void Ocr::showNotebook()
{
    if (!m_app->view()) {
        return;
    }
    settingsChanged(notebook());
    useLanguageOf(notebook());
}

void Ocr::settingsChanged(Document* changedNotebook)
{
    if (!changedNotebook || changedNotebook != notebook()) {
        return;  // it is shown right when it is in use again
    }
    if (!isAutomatic()) {
        m_readSoon.stop();
    }
    showOnLoadedPages();
    emit changed();
}

void Ocr::setAutomatic(bool automatic)
{
    Document* doc = notebook();
    if (doc && doc->ocrAutoRecognize != automatic) {
        doc->ocrAutoRecognize = automatic;
        doc->markModified();
        settingsChanged(doc);
    }
}

void Ocr::setTextShown(bool shown, const QString& session)
{
    Document* doc = session.isEmpty() ? notebook() : notebookBySession(session);
    if (doc && doc->ocrTextVisible() != shown) {
        doc->setOcrTextVisible(shown);
        doc->markModified();
        settingsChanged(doc);
    }
}

void Ocr::setUnsureMarked(bool marked)
{
    Document* doc = notebook();
    if (doc && doc->ocrShowConfidence() != marked) {
        doc->setOcrShowConfidence(marked);  // not kept in the notebook
        settingsChanged(doc);
    }
}

void Ocr::setSnapped(bool snapped)
{
    Document* doc = notebook();
    if (doc && doc->ocrSnapToBackground != snapped) {
        doc->ocrSnapToBackground = snapped;
        doc->markModified();
        settingsChanged(doc);
    }
}

void Ocr::lookChanged()
{
    showOnLoadedPages();
}

void Ocr::showOnLoadedPages()
{
    Document* doc = notebook();
    if (!doc) {
        return;
    }
    const bool shown = isTextShown();
    const bool marked = isUnsureMarked();
    forLoadedPages(doc, [&](Page* page, const QString&) {
        const OcrSnapParams snap = snapOf(doc, page);
        const QColor background = TextBoxObject::defaultBackgroundColor(doc->isInkForDark(*page));
        forRecognizedText(page, [&](OcrTextObject* text) {
            text->visible = shown;
            text->showConfidence = marked;
            text->backgroundColor = background;
            applySnap(text, snap);
        });
    });
    m_app->view()->update();
}

void Ocr::lockAll()
{
    Document* doc = notebook();
    if (!doc) {
        return;
    }
    QVector<QString> locked;
    const auto lock = [&locked](OcrTextObject* text) {
        if (!text->ocrLocked) {
            text->ocrLocked = true;
            locked.append(text->id);
        }
    };
    if (doc->isEdgeless()) {
        forLoadedPages(doc, [&](Page* page, const QString&) { forRecognizedText(page, lock); });
    } else if (const Page* page = doc->page(m_app->page())) {
        forRecognizedText(page, lock);
    }
    if (!locked.isEmpty()) {
        m_app->view()->pushOcrLockUndo(locked, true);
        m_app->view()->update();
    }
}

void Ocr::toggleLock()
{
    DocumentViewport* view = m_app->view();
    if (!view || view->selectedObjects().size() != 1) {
        return;
    }
    if (auto* text = dynamic_cast<OcrTextObject*>(view->selectedObjects().first())) {
        text->ocrLocked = !text->ocrLocked;
        view->pushOcrLockUndo({text->id}, text->ocrLocked);
        view->update();
    }
}

// ===== Reading =====

void Ocr::readPage()
{
    Document* doc = notebook();
    if (!doc) {
        return;
    }
    useLanguageOf(doc);
    emit told(QCoreApplication::translate("MainWindow", "Scanning..."), 0);

    const auto read = [this, doc](const Page* page, const QString& name) {
        if (m_asked.isEmpty()) {
            m_page = {};
        }
        m_asked.insert(idOf(doc, name));
        inWorker([worker = m_worker, id = idOf(doc, name), strokes = strokesOf(page),
                  without = page->suppressedStrokeIds, snap = snapOf(doc, page)] {
            worker->processPage(id, strokes, without, snap);
        });
    };
    if (doc->isEdgeless()) {
        forLoadedPages(doc, [&](Page* page, const QString& name) {
            if (!strokesOf(page).isEmpty()) {
                read(page, name);
            }
        });
        return;
    }
    QVector<int> pages = m_app->view()->visiblePages();
    if (pages.isEmpty()) {
        pages.append(m_app->page());
    }
    for (int i : std::as_const(pages)) {
        if (const Page* page = doc->page(i)) {
            read(page, page->uuid);
        }
    }
}

void Ocr::readChanged()
{
    Document* doc = notebook();
    if (!doc) {
        return;
    }
    useLanguageOf(doc);

    bool any = false;
    const auto read = [&](const Page* page, const QString& name) {
        const QVector<VectorStroke> strokes = strokesOf(page);
        if (strokes.isEmpty() && page->ocrTextBlocks.isEmpty()) {
            return;
        }
        // Without strokes as well, if all of them were erased: that clears the text
        if (!std::exchange(any, true)) {
            emit told(QCoreApplication::translate("MainWindow", "Auto-scanning..."), 0);
        }
        inWorker([worker = m_worker, id = idOf(doc, name), strokes,
                  without = page->suppressedStrokeIds, snap = snapOf(doc, page)] {
            worker->processPageIncremental(id, strokes, without, snap);
        });
    };
    if (doc->isEdgeless()) {
        for (const auto& tile : m_app->view()->session()->takeOcrDirtyTiles()) {
            if (const Page* page = doc->getTile(tile.first, tile.second)) {
                read(page, tileName(tile));
            }
        }
        return;
    }
    auto pages = m_app->view()->session()->takeOcrDirtyPages();
    if (pages.empty()) {
        pages.insert(m_app->page());
    }
    for (int i : pages) {
        if (const Page* page = doc->page(i)) {
            read(page, page->uuid);
        }
    }
}

void Ocr::readAll()
{
    const Document* doc = notebook();
    if (!doc) {
        return;
    }
    useLanguageOf(doc);
    emit told(QCoreApplication::translate("MainWindow", "Scanning all pages..."), 0);

    // If there is a run already, this one goes on after the pages the engine has
    const bool waiting = m_run.waiting;
    m_run = {};
    m_run.notebook = doc->sessionId();
    m_run.waiting = waiting;
    m_run.waitingForOther = waiting;
    if (doc->isEdgeless()) {
        m_run.tiles = doc->allKnownTileCoords();
    } else {
        m_run.pages.reserve(doc->pageCount());
        for (int i = 0; i < doc->pageCount(); ++i) {
            m_run.pages.append(doc->pageUuidAt(i));
        }
    }
    m_run.all = int(m_run.pages.size() + m_run.tiles.size());
    if (!waiting) {
        readNextPages();
    }
    emit progressChanged();
}

void Ocr::stopReading()
{
    m_run.pages.clear();
    m_run.tiles.clear();
    m_run.next = 0;
}

qreal Ocr::progress() const
{
    const qsizetype left = m_run.pages.size() - m_run.next + m_run.tiles.size();
    return m_run.waiting && m_run.all > 0 ? 1.0 - qreal(left) / m_run.all : -1;
}

void Ocr::readNextPages()
{
    // However many pages there are, only these are in memory at a time
    constexpr int kTogether = 8;

    Document* doc = notebookBySession(m_run.notebook);
    QVector<QString> ids;
    QVector<QVector<VectorStroke>> strokes;
    QVector<QSet<QString>> without;
    QVector<OcrSnapParams> snaps;
    const auto add = [&](const QString& name, const Page* page) {
        ids.append(idOf(doc, name));
        strokes.append(strokesOf(page));
        without.append(page->suppressedStrokeIds);
        snaps.append(snapOf(doc, page));
    };

    while (doc && ids.size() < kTogether && !m_run.tiles.isEmpty()) {
        const Document::TileCoord tile = m_run.tiles.takeLast();
        const bool wasLoaded = doc->isTileLoaded(tile);
        const Page* page = doc->getTile(tile.first, tile.second);
        if (page && !strokesOf(page).isEmpty()) {
            add(tileName(tile), page);
        }
        if (!wasLoaded && doc->isLazyLoadEnabled()) {
            doc->evictTile(tile);
        }
    }
    while (doc && ids.size() < kTogether && m_run.next < m_run.pages.size()) {
        const QString uuid = m_run.pages.at(m_run.next++);
        const int index = doc->pageIndexByUuid(uuid);
        if (index < 0) {
            continue;  // deleted meanwhile
        }
        const bool wasLoaded = doc->isPageLoaded(index);
        if (!wasLoaded && !doc->pageNeedsFile(index)) {
            ++m_run.read;  // a PDF page with nothing on it
            continue;
        }
        if (const Page* page = doc->page(index)) {
            add(uuid, page);
        }
        if (!wasLoaded && doc->isLazyLoadEnabled()) {
            doc->evictPage(index);
        }
    }

    m_run.waiting = !ids.isEmpty();
    if (m_run.waiting) {
        inWorker([worker = m_worker, ids, strokes, without, snaps] {
            worker->processBatch(ids, strokes, without, snaps);
        });
        emit progressChanged();
        return;
    }
    emit progressChanged();
    emit reported({Report::All, 0, m_run.read, m_run.withText, m_run.failed,
                   m_run.withText > 0 && doc && !doc->ocrTextVisible(), m_run.failure, m_run.notebook});
    QString message = QCoreApplication::translate("MainWindow", "OCR complete: %1 pages scanned, %2 with text")
                          .arg(m_run.read).arg(m_run.withText);
    if (m_run.failed > 0) {
        message = QCoreApplication::translate("MainWindow", "%1 pages could not be read: %2")
                      .arg(m_run.failed).arg(m_run.failure)
                  + QLatin1Char(' ') + message;
    }
    emit told(message, 15000);
}

// ===== What was read =====

void Ocr::pageRead(const QString& id, const QVector<OcrTextBlock>& blocks)
{
    // Exactly the notebook it was read from, whatever is in use now. It may have
    // been closed meanwhile.
    const int separator = id.indexOf(QLatin1Char('|'));
    Document* doc = separator > 0 ? notebookBySession(id.left(separator)) : nullptr;
    if (!doc) {
        askedIsDone(id);
        return;
    }
    const QString name = id.mid(separator + 1);

    Page* page = nullptr;
    int index = -1;
    Document::TileCoord tile{0, 0};
    bool wasLoaded = false;
    if (doc->isEdgeless()) {
        const QStringList parts = name.split(QLatin1Char(','));
        if (parts.size() != 2) {
            return;
        }
        tile = {parts[0].toInt(), parts[1].toInt()};
        wasLoaded = doc->isTileLoaded(tile);
        page = doc->getTile(tile.first, tile.second);
    } else {
        index = doc->pageIndexByUuid(name);
        wasLoaded = doc->isPageLoaded(index);
        page = doc->page(index);
    }
    if (!page) {
        askedIsDone(id);
        return;
    }

    // Blocks the user has deleted or converted since the engine got the page
    // must not come back.
    QVector<OcrTextBlock> accepted;
    int words = 0;
    for (const OcrTextBlock& block : blocks) {
        if (!isOcrBlockDismissed(block, page->suppressedStrokeIds, page->dismissedOcrBlockKeys)) {
            accepted.append(block);
            words += int(block.text.split(QChar::Space, Qt::SkipEmptyParts).size());
        }
    }
    page->ocrTextBlocks = accepted;
    page->ocrDirty = false;
    setBlocks(doc, page, accepted);
    DocumentSession::of(doc)->noteRecognizedText(index);

    if (doc->isEdgeless()) {
        doc->saveTileOcr(tile);
    } else {
        doc->savePageOcr(name, page);
    }
    if (!wasLoaded && doc->isLazyLoadEnabled()) {
        if (doc->isEdgeless()) {
            doc->evictTile(tile);
        } else {
            doc->evictPage(index);
        }
    }

    // Search finds it either way; on the page nothing changes while the text is hidden
    QString message = words > 0 ? QCoreApplication::translate("MainWindow", "Done: %1 words").arg(words)
                                : QCoreApplication::translate("MainWindow", "No text was recognized");
    if (words > 0 && !doc->ocrTextVisible()) {
        message += QStringLiteral(". ")
                   + QCoreApplication::translate("MainWindow", "Search finds them, \"Show Recognized Text\" shows them.");
    }
    emit told(message, 10000);
    if (m_asked.contains(id)) {
        m_page.words += words;
        m_page.hidden = words > 0 ? !doc->ocrTextVisible() : m_page.hidden;
    }
    askedIsDone(id);
    if (isTextShown()) {
        m_app->view()->update();
    }
}

/// All pages in view are told of at once.
void Ocr::askedIsDone(const QString& id)
{
    if (m_asked.remove(id) && m_asked.isEmpty()) {
        emit reported(m_page);
    }
}

/// Makes the objects that show the text. Locked ones stay, and keep their strokes.
void Ocr::setBlocks(Document* notebook, Page* page, const QVector<OcrTextBlock>& blocks)
{
    QSet<QString> taken;
    QVector<QString> old;
    forRecognizedText(page, [&](const OcrTextObject* text) {
        if (text->ocrLocked) {
            for (const QString& stroke : text->sourceStrokeIds) {
                taken.insert(stroke);
            }
        } else {
            old.append(text->id);
        }
    });
    // One of them may be selected right now
    const auto session = DocumentSession::of(notebook);
    for (const QString& id : std::as_const(old)) {
        if (session) {
            session->forgetObject(id);
        }
        page->removeObject(id);
    }

    const OcrSnapParams snap = snapOf(notebook, page);
    for (const OcrTextBlock& block : blocks) {
        if (block.dirty || block.text.isEmpty()
            || std::any_of(block.sourceStrokeIds.begin(), block.sourceStrokeIds.end(),
                           [&taken](const QString& stroke) { return taken.contains(stroke); })) {
            continue;
        }
        const QColor color = OcrTextObject::dominantStrokeColor(page, block.sourceStrokeIds);
        auto text = OcrTextObject::createFromBlock(block, color, notebook->isInkForDark(*page));
        text->visible = notebook->ocrTextVisible();
        text->showConfidence = m_scores && notebook->ocrShowConfidence();
        text->layerAffinity = OcrTextObject::resolveLayerAffinity(page, block.sourceStrokeIds);
        applySnap(text.get(), snap);
        page->addObject(std::move(text));
    }
}

// ============================================================================
// Document, part 2 - writing the notebook
// ============================================================================
// A save has three steps:
//
//     prepareSave()    notes what is to be written: strokes are shared with the
//                      pages, so this is quick. From then on, nothing is modified.
//     Saving::write()  makes the files. Needs only the Saving, so it can run on
//                      another thread while the user goes on.
//     completeSave()   takes in what came of it. If it failed, everything is
//                      modified again.
//
// saveBundle() does them one after the other, startSaving() and finishSaving()
// leave the second one to another thread. Meanwhile, pages that are being written
// stay in memory, and whoever else wants to change the notebook's files waits
// (finishSaving).
// ============================================================================

#include "Document.h"

#include "BundleSave.h"
#include "ChangeList.h"
#include "DeviceStore.h"
#include "NotebookFile.h"
#include "NotebookHistory.h"
#include "PageSnapshot.h"
#include "StorageCare.h"
#include "../platform/BackgroundThread.h"
#include "../platform/BundleFile.h"

#include <QDirIterator>
#include <QStorageInfo>
#include <QtConcurrent>

#include <algorithm>

namespace {

/// Of the disk, below which "it is full" explains why a save failed.
constexpr qint64 kFullBytes = 8 * 1024 * 1024;
/// Of old versions, that are deleted then.
constexpr qint64 kMakeRoomBytes = 100 * 1024 * 1024;

/// One after the other, for all notebooks: they share the disk.
QThreadPool& savePool()
{
    static QThreadPool pool;
    static const bool once = [] {
        pool.setMaxThreadCount(1);
        pool.setThreadPriority(QThread::LowPriority);
        return true;
    }();
    Q_UNUSED(once)
    return pool;
}

Document::SaveProblem problemOf(const QString& bundlePath)
{
    const QFileInfo folder(bundlePath);
    if (!folder.exists()) {
        return Document::SaveProblem::FolderGone;
    }
    if (StorageCare::freeBytes(bundlePath) < kFullBytes) {
        return Document::SaveProblem::NoSpace;
    }
#ifdef Q_OS_WIN
    const bool readOnlyDisk = QStorageInfo(bundlePath).isReadOnly();
#else
    const bool readOnlyDisk = false;  // isWritable() knows. On macOS, all folders seem to be on the system's disk.
#endif
    if (!folder.isWritable() || readOnlyDisk) {
        return Document::SaveProblem::NoPermission;
    }
    return Document::SaveProblem::Other;
}

} // namespace

/// The main file as it is at one moment. Its list has a line for each page, so it is
/// made where nobody waits for it.
struct Document::MainFile {
    QJsonObject header;  ///< All but the list
    bool edgeless = false;

    std::set<TileCoord> tiles;
    TileReach reach;
    bool reachKnown = false;

    QStringList pages;
    std::map<QString, QSizeF> sizes;
    std::map<QString, int> pdfPages;     ///< For pages without a file
    std::map<QString, QString> pdfs;     ///< Without the primary one

    QHash<QString, QJsonObject> unknown;  ///< Of pages or tiles
    QSet<QString> withFile;               ///< See m_pdfPagesWithFile

    QJsonObject toJson() const;
};

struct Document::Saving {
    explicit Saving(const QString& bundlePath)
        : path(bundlePath)
        , save(bundlePath)
    {
    }

    struct Container {
        QString key;                             ///< See NotebookIndex
        std::shared_ptr<PageSnapshot> snapshot;  ///< Null for a PDF page with nothing on it
        NotebookIndex::Content content;
        NotebookIndex::Stamp stamp;              ///< Afterwards
    };

    // What to do
    QString path;
    BundleSave save;
    std::vector<Container> containers;
    bool needsOldCopy = false;
    QSet<QString> onlyNew;       ///< See NotebookUpgrade::makeOldCopy()
    QString deviceId;            ///< The notebook's, for the view
    QJsonObject view;            ///< Empty if it isn't to be written
    bool upgrading = false;

    // For the history
    QString notebookId;                 ///< Empty: nothing is kept
    qint64 openedAt = 0;
    QHash<QString, OnDisk> before;      ///< By file, as far as it is known
    Revision mainRevision;

    // What to put right if it fails
    QString oldPath;
    std::set<QString> dirtyPages, deletedPages;
    std::set<TileCoord> dirtyTiles, deletedTiles, newTiles;
    bool listChanged = false;
    bool pagesMoved = false;
    bool modified = false;

    // For afterwards
    bool newPlace = false;
    bool hasList = false;      ///< Not only pages, so the notebook is complete afterwards
    bool wroteMain = false;
    QJsonObject header;
    QStringList unusedPdfs;

    // What came of it
    bool ok = false;
    SaveProblem problem = SaveProblem::None;
    bool madeRoom = false;
    NotebookUpgrade::Result oldCopy;
    NotebookIndex::Stamp mainStamp;
    int changedElsewhere = 0;

    void write();
    void keepEarlier(const QStringList& files);
    bool has(const QString& key) const
    {
        return std::any_of(containers.cbegin(), containers.cend(),
                           [&key](const Container& c) { return c.key == key; });
    }
};

/// Whether somebody else has written the file since. Then it isn't what the user saw
/// here, and is to be replaced now.
static bool isChanged(const QString& path, const NotebookIndex::Stamp& stamp, const Revision& revision,
                      const Revision& attempted)
{
    const NotebookIndex::Stamp now = NotebookIndex::Stamp::of(path);
    if (!now.exists() || now == stamp) {
        return false;
    }
    QFile file(path);
    bool ok = file.open(QIODevice::ReadOnly);
    const QJsonObject json = ok ? ContainerFile::withoutStrokes(file.readAll(), ok) : QJsonObject();
    if (!ok) {
        return true;
    }
    const auto same = [](const Revision& a, const Revision& b) {
        return a.number == b.number && a.by == b.by && a.at == b.at;
    };
    const Revision there = Revision::read(json);
    if (there.at.isEmpty()) {  // of 1.x
        return !revision.at.isEmpty() || now.size != stamp.size;
    }
    return !same(there, revision) && !same(there, attempted);
}

void Document::Saving::keepEarlier(const QStringList& files)
{
    changedElsewhere = static_cast<int>(std::count_if(files.cbegin(), files.cend(), [&](const QString& file) {
        const auto it = before.constFind(file);
        return it != before.constEnd()
            && isChanged(path + QLatin1Char('/') + file, it->stamp, it->revision, it->attempted);
    }));
    NotebookHistory::Before about{openedAt, {}};
    if (changedElsewhere > 0) {
        about.kind = NotebookHistory::Kind::Elsewhere;
    }
    NotebookHistory(notebookId, path).replacing(files, about);
}

void Document::Saving::write()
{
    if (!notebookId.isEmpty()) {
        save.setBeforeReplacing([this](const QStringList& files) { keepEarlier(files); });
    }
    if (needsOldCopy) {
        oldCopy = NotebookUpgrade::makeOldCopy(path, nullptr, onlyNew);
        if (!oldCopy.done()) {
            problem = SaveProblem::NoOldCopy;
            return;
        }
    }
    // Until now, the paths of the PDFs were in the old main file only
    if (upgrading && !view.isEmpty()) {
        DeviceStore::saveView(deviceId, path, view);
    }
    ok = save.commit();
    if (!ok) {
        problem = problemOf(path);
        madeRoom = problem == SaveProblem::NoSpace && StorageCare::makeRoom(path, kMakeRoomBytes);
        return;
    }
    if (!upgrading && !view.isEmpty() && !DeviceStore::saveView(deviceId, path, view)) {
        view = {};  // not kept
    }
    for (Container& container : containers) {
        container.stamp = NotebookIndex::Stamp::of(containerPath(path, container.key));
    }
    if (wroteMain) {
        mainStamp = NotebookIndex::Stamp::of(path + QLatin1Char('/') + QLatin1String(NotebookFile::kName));
    }
    if (!notebookId.isEmpty()) {
        NotebookHistory history(notebookId, path);
        if (hasList) {
            history.replaced();
        }
        unusedPdfs.removeIf([&](const QString& file) { return !history.keep(file); });
    }
    for (const QString& file : std::as_const(unusedPdfs)) {
        QFile::remove(path + QLatin1Char('/') + file);  // a leftover at worst
    }
}

void Document::setHistory(Saving& saving) const
{
    if (m_temporary) {
        return;
    }
    saving.notebookId = id;
    saving.openedAt = m_openedAt;
    const auto add = [&](const QString& key, const QString& file) {
        if (const auto it = m_onDisk.constFind(key); it != m_onDisk.constEnd()) {
            saving.before.insert(file, *it);
        }
    };
    const QStringList files = saving.save.files();
    for (const QString& file : files) {
        if (file.endsWith(QLatin1String(".json")) && !file.endsWith(QLatin1String(".ocr.json"))
            && file.contains(QLatin1Char('/'))) {
            add(file.section(QLatin1Char('/'), 1).chopped(5), file);
        }
    }
    add({}, QLatin1String(m_oldFormat ? NotebookFile::kOldName : NotebookFile::kName));
}

// ============================================================================
// Pages and tiles
// ============================================================================

QString Document::containerPath(const QString& bundlePath, const QString& key)
{
    return bundlePath + QLatin1Char('/') + stemOf(key) + QStringLiteral(".json");
}

QString Document::stemOf(const QString& key)
{
    // "x,y" or a uuid
    return (key.contains(QLatin1Char(',')) ? QStringLiteral("tiles/") : QStringLiteral("pages/")) + key;
}

void Document::addContainer(Saving& saving, const QString& key, PageSnapshot&& snapshot,
                            const Page& page) const
{
    const auto shared = std::make_shared<PageSnapshot>(std::move(snapshot));
    const QString stem = stemOf(key);
    saving.save.write(stem + QStringLiteral(".json"), [shared] { return shared->toData(); });
    if (shared->hasOcr()) {
        saving.save.write(stem + QStringLiteral(".ocr.json"), [shared] { return shared->ocrToData(); });
    } else {
        saving.save.remove(stem + QStringLiteral(".ocr.json"));
    }
    if (TileCoord coord; isEdgeless() && coordOfKey(key, coord) && m_tileIndex.count(coord) == 0
        && !m_onDisk.contains(key)) {
        m_onDisk.insert(key, {});  // new, so there is no file yet
    }
    saving.containers.push_back({key, shared, NotebookIndex::Content::of(page, isEdgeless()), {}});
}

bool Document::addTile(Saving& saving, TileCoord coord, const QString& oldBundlePath, bool forOldFormat)
{
    if (!takeInUnreadTile(coord, oldBundlePath)) {
        return false;
    }
    const Page& tile = *m_tiles.at(coord);
    addContainer(saving, tileKey(coord), PageSnapshot::ofTile(tile, coord, forOldFormat), tile);
    return true;
}

void Document::takeSaved(const Saving& saving)
{
    m_changedElsewhere += saving.changedElsewhere;
    for (const Saving::Container& container : saving.containers) {
        const QString& key = container.key;
        m_onDisk.insert(key, {container.stamp,
                              container.snapshot ? container.snapshot->fileState().revision : Revision(), {}});
        Page* page = nullptr;
        if (TileCoord coord; isEdgeless() && coordOfKey(key, coord)) {
            const auto it = m_tiles.find(coord);
            page = it != m_tiles.end() ? it->second.get() : nullptr;
            if (m_tileIndex.count(coord) == 0) {
                if (page && container.snapshot) {  // deleted meanwhile, and drawn on again
                    page->setFileState(container.snapshot->fileState());
                } else if (container.snapshot) {
                    m_statesOfGone.insert(key, container.snapshot->fileState());
                }
                continue;
            }
            m_unread.remove(key);
        } else {
            if (m_pageMetadata.count(key) == 0) {
                if (container.snapshot) {
                    m_statesOfGone.insert(key, container.snapshot->fileState());
                }
                continue;
            }
            const auto it = m_loadedPages.find(key);
            page = it != m_loadedPages.end() ? it->second.get() : nullptr;
        }
        if (page && container.snapshot) {
            page->setFileState(container.snapshot->fileState());
        }
        indexSaved(key, container.stamp, container.content);
    }
}

bool Document::writeBundleFile(const QString& file, const QByteArray& data) const
{
    const QString path = m_bundlePath + QLatin1Char('/') + file;
    BundleFile out(path);
    out.setDirectWriteFallback(false);
    if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !out.open(QIODevice::WriteOnly)
        || out.write(data) != data.size() || !out.commit()) {
        qWarning() << "Cannot write" << path << out.errorString();
        return false;
    }
    return true;
}

bool Document::prepareToWrite()
{
    finishSaving();
    ++m_bundleWrites;  // whatever is being read may be outdated
    if (m_bundlePath.isEmpty() || isReadOnly()) {
        return false;
    }
    // JSON must never reference an asset whose background write has not
    // completed. A failed worker is retried synchronously from in-memory data.
    flushPendingImageWrites();
    // Files of an unfinished save would otherwise replace the ones written now
    return BundleSave::finish(m_bundlePath) && saveUnsavedImages(m_bundlePath) >= 0;
}

bool Document::savePage(int index)
{
    const QString uuid = pageUuidAt(index);
    if (!prepareToWrite() || m_loadedPages.count(uuid) == 0) {
        return false;
    }
    Saving saving(m_bundlePath);
    const Page& page = *m_loadedPages.at(uuid);
    addContainer(saving, uuid, PageSnapshot::ofPage(page, m_oldFormat), page);
    setHistory(saving);
    saving.write();
    if (!saving.ok) {
        return false;
    }
    m_dirtyPages.erase(uuid);
    noteHasFile(uuid, true);
    notePageSize(uuid, page.size);
    takeSaved(saving);
    return true;
}

bool Document::saveTile(TileCoord coord)
{
    if (!prepareToWrite() || !isTileLoaded(coord)) {
        return false;
    }
    Saving saving(m_bundlePath);
    if (!addTile(saving, coord, m_bundlePath, m_oldFormat)) {
        return false;
    }
    setHistory(saving);
    saving.write();
    if (!saving.ok) {
        return false;
    }
    noteTileListed(coord);
    m_dirtyTiles.erase(coord);
    takeSaved(saving);
    return true;
}

bool Document::saveDirtyContainers()
{
    if (!prepareToWrite()) {
        return false;
    }
    // Something may have been moved from one of them to another. Written one by
    // one, a crash in between would lose it.
    Saving saving(m_bundlePath);
    std::set<TileCoord> tiles;
    std::set<QString> pages;
    for (const TileCoord& coord : m_dirtyTiles) {
        if (isTileLoaded(coord)) {
            keepSavedVersion(QStringLiteral("tiles/") + tileKey(coord));
            if (!addTile(saving, coord, m_bundlePath, m_oldFormat)) {
                return false;
            }
            tiles.insert(coord);
        }
    }
    for (const QString& uuid : m_dirtyPages) {
        if (const auto it = m_loadedPages.find(uuid); it != m_loadedPages.end()) {
            keepSavedVersion(QStringLiteral("pages/") + uuid);
            addContainer(saving, uuid, PageSnapshot::ofPage(*it->second, m_oldFormat), *it->second);
            pages.insert(uuid);
        }
    }
    setHistory(saving);
    saving.write();
    if (!saving.ok) {
        return false;
    }
    for (const TileCoord& coord : tiles) {
        noteTileListed(coord);
        m_dirtyTiles.erase(coord);
    }
    for (const QString& uuid : pages) {
        noteHasFile(uuid, true);
        notePageSize(uuid, m_loadedPages.at(uuid)->size);
        m_dirtyPages.erase(uuid);
    }
    takeSaved(saving);
    return true;
}

void Document::noteTileListed(TileCoord coord)
{
    m_listChanged |= m_tileIndex.insert(coord).second;
    m_deletedTiles.erase(coord);  // it was emptied and has content again
    if (m_unread.contains(tileKey(coord))) {
        m_reachToUpdate.insert(coord);
    }
}

void Document::keepSavedVersion(const QString& stem)
{
    const QString folder = m_bundlePath + QLatin1Char('/') + QLatin1String(kUnsavedFolder) + QLatin1Char('/');
    for (const char* suffix : {".json", ".ocr.json"}) {
        const QString file = stem + QLatin1String(suffix);
        if (m_savedVersions.contains(file)) {
            continue;  // that is what was saved; the file is newer
        }
        const QString source = m_bundlePath + QLatin1Char('/') + file;
        const bool exists = QFile::exists(source);
        if (exists) {
            QDir().mkpath(QFileInfo(folder + file).absolutePath());
            QFile::remove(folder + file);
            if (!QFile::copy(source, folder + file)) {
                qWarning() << "Cannot keep the saved version of" << source;
                continue;  // "Discard" cannot bring it back, but nothing else suffers
            }
        }
        m_savedVersions.insert(file, exists);
    }
}

void Document::restoreSavedVersions(const QString& bundlePath)
{
    const QString folder = bundlePath + QLatin1Char('/') + QLatin1String(kUnsavedFolder);
    if (!m_savedVersions.isEmpty()) {
        BundleSave save(bundlePath);
        for (auto it = m_savedVersions.cbegin(); it != m_savedVersions.cend(); ++it) {
            if (it.value()) {
                save.copy(folder + QLatin1Char('/') + it.key(), it.key());
            } else {
                save.remove(it.key());
            }
        }
        if (!save.commit()) {
            qWarning() << "Cannot restore the saved version of" << bundlePath;
        }
        m_savedVersions.clear();
    }
    QDir(folder).removeRecursively();
}

void Document::discardUnsaved()
{
    finishSaving();
    m_discarded = true;
    // Nothing may be written any more until the document is gone
    m_dirtyPages.clear();
    m_dirtyTiles.clear();
    ++m_bundleWrites;
    if (!m_bundlePath.isEmpty()) {
        restoreSavedVersions(m_bundlePath);
    }
}

bool Document::takeInUnreadTile(TileCoord coord, const QString& oldBundlePath)
{
    const QString key = tileKey(coord);
    if (!m_unread.contains(key)) {
        return true;
    }
    // Someone drew here while the tile's file could not be read
    ContainerRequest request = tileRequest(coord);
    request.bundlePath = oldBundlePath;
    ContainerFile file = ContainerFile::read(request);
    const NotebookIndex::Stamp stamp = file.stamp;
    if (file.status == ContainerFile::Status::Ok) {
        if (std::unique_ptr<Page> earlier = tileFromFile(std::move(file))) {
            Page* tile = m_tiles.at(coord).get();
            for (int i = 0; i < tile->layerCount() && i < earlier->layerCount(); ++i) {
                QVector<VectorStroke> strokes = earlier->layer(i)->strokes();
                strokes += tile->layer(i)->strokes();  // the new ones on top
                tile->layer(i)->strokes() = std::move(strokes);
                tile->layer(i)->unknown = earlier->layer(i)->unknown;
                tile->layer(i)->invalidateStrokeCache();
            }
            for (auto& object : earlier->objects) {
                tile->addObject(std::move(object));
            }
            tile->unknown = earlier->unknown;
            tile->unlistedLayers = std::move(earlier->unlistedLayers);
            tile->revision = earlier->revision;
            tile->deleted = earlier->deleted;
            tile->changed = earlier->changed;
            if (oldBundlePath == m_bundlePath) {
                m_onDisk.insert(key, {stamp, earlier->revision, {}});
            }
            ++m_tileLoadVersion;
            m_unread.remove(key);
            m_reachToUpdate.insert(coord);
            return true;
        }
    }
    if (file.status != ContainerFile::Status::Missing) {
        // Damaged, or in use. Keep it next to the new one: it may be repairable.
        const QString path = request.pathStem() + QStringLiteral(".json");
        const QString aside = tileRequest(coord).pathStem() + QStringLiteral(".json.unreadable-")
            + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmmss"));
        const bool kept = QDir().mkpath(QFileInfo(aside).absolutePath())
            && (oldBundlePath == m_bundlePath ? QFile::rename(path, aside)
                                              : BundleSave::copyFile(path, aside));
        if (!kept) {
            qWarning() << "Cannot save tile" << key << "- its file can neither be read nor moved";
            return false;
        }
    }
    return true;  // forgotten once the new file is there
}

void Document::evictWaiting()
{
    const QSet<QString> leaving = std::exchange(m_leaving, {});
    for (const QString& key : leaving) {
        if (TileCoord coord; isEdgeless() && coordOfKey(key, coord)) {
            evictTile(coord);
        } else {
            evictPage(pageIndexByUuid(key));
        }
    }
}

bool Document::mayLeaveMemory(const QString& key, bool dirty)
{
    if (m_saving && m_saving->has(key)) {
        m_leaving.insert(key);
        return false;
    }
    if (!dirty) {
        return true;
    }
    if (m_listener && m_listener->willSaveSoon()) {
        m_leaving.insert(key);
        return false;
    }
    if (!saveDirtyContainers()) {
        qWarning() << "Stays in memory, as it could not be saved:" << key;
        return false;
    }
    return true;
}

// ============================================================================
// Recognized text
// ============================================================================

bool Document::saveOcr(const QString& key, const InkText& text)
{
    ++m_bundleWrites;  // whatever is being read may be outdated
    // Somebody may have moved or deleted it in the file manager. A folder with nothing but this
    // would look as if the notebook were still there
    const auto has = [this](const char* name) { return QFile::exists(m_bundlePath + QLatin1Char('/') + QLatin1String(name)); };
    if (m_bundlePath.isEmpty() || !(has(NotebookFile::kName) || has(NotebookFile::kOldName)) || !BundleSave::finish(m_bundlePath)) {
        return false;
    }
    const QString file = stemOf(key) + QStringLiteral(".ocr.json");
    if (text.isEmpty()) {
        QFile::remove(m_bundlePath + QLatin1Char('/') + file);
        return true;
    }
    return writeBundleFile(file, text.toData());
}

bool Document::savePageOcr(const QString& uuid, const Page* page)
{
    if (!page) {
        return false;
    }
    if (page->saysFromSidecar) {
        markPageDirty(pageIndexByUuid(uuid));  // or what is only in there would be lost
        return true;
    }
    return savePageOcr(uuid, page->inkText);
}

bool Document::savePageOcr(const QString& uuid, const InkText& text)
{
    if (m_saving) {
        m_ocrToSave.insert(uuid, text);  // the same file may be on its way there
        return true;
    }
    return saveOcr(uuid, text);
}

bool Document::saveTileOcr(TileCoord coord)
{
    const auto it = m_tiles.find(coord);
    if (it == m_tiles.end()) {
        return false;
    }
    if (it->second->saysFromSidecar) {
        markTileDirty(coord);
        return true;
    }
    return saveTileOcr(coord, it->second->inkText);
}

bool Document::saveTileOcr(TileCoord coord, const InkText& text)
{
    if (m_saving) {
        m_ocrToSave.insert(tileKey(coord), text);
        return true;
    }
    return saveOcr(tileKey(coord), text);
}

// ============================================================================
// The main file
// ============================================================================

QJsonObject Document::MainFile::toJson() const
{
    QJsonObject json = header;
    QJsonArray list;
    if (edgeless) {
        for (const TileCoord& coord : tiles) {
            const QString key = tileKey(coord);
            QJsonObject entry = unknown.value(key);
            entry[QStringLiteral("id")] = key;
            if (const TileReach::Span span = reach.at(coord); reachKnown && !span.isNull()) {
                entry[QStringLiteral("reach")] = span.toJson();
            }
            list.append(entry);
        }
        json[QStringLiteral("tiles")] = list;
        return json;
    }
    for (const QString& uuid : pages) {
        QJsonObject entry = unknown.value(uuid);
        entry[QStringLiteral("id")] = uuid;
        if (const auto size = sizes.find(uuid); size != sizes.end()) {
            entry[QStringLiteral("width")] = size->second.width();
            entry[QStringLiteral("height")] = size->second.height();
        }
        if (const auto page = pdfPages.find(uuid); page != pdfPages.end()) {
            entry[QStringLiteral("pdf_page")] = page->second;
        }
        if (const auto pdf = pdfs.find(uuid); pdf != pdfs.end() && !pdf->second.isEmpty()) {
            entry[QStringLiteral("pdf")] = pdf->second;
        }
        if (withFile.contains(uuid)) {
            entry[QStringLiteral("has_file")] = true;
        }
        list.append(entry);
    }
    json[QStringLiteral("pages")] = list;
    return json;
}

Document::MainFile Document::mainFile(const std::set<TileCoord>& tiles)
{
    MainFile file;
    file.header = toJson();
    const QDateTime limit = QDateTime::currentDateTimeUtc().addDays(-ChangeList::kKeepDays);
    // Undo may have brought it back
    const auto stillDeleted = [&](QMap<QString, QJsonObject>& gone, const auto& isBack) {
        QJsonArray list;
        for (auto it = gone.begin(); it != gone.end();) {
            if (isBack(it.key())
                || Revision::toDateTime(it->value(QStringLiteral("deleted_at")).toString()) < limit) {
                it = gone.erase(it);
            } else {
                list.append(*it);
                ++it;
            }
        }
        return list;
    };
    QJsonObject deleted = m_deletedUnknown;
    const auto setDeleted = [&](const char* kind, const QJsonArray& list) {
        if (!list.isEmpty()) {
            deleted[QLatin1String(kind)] = list;
        }
    };
    file.edgeless = isEdgeless();
    if (file.edgeless) {
        file.tiles = tiles;
        file.reach = m_reach;
        file.reachKnown = m_reachKnown;
        file.unknown = m_tileUnknown;
        setDeleted("tiles", stillDeleted(m_goneTiles, [&](const QString& key) {
            TileCoord coord;
            return coordOfKey(key, coord) && tiles.count(coord) > 0;
        }));
        QJsonArray layers;  // for good: a tile may be read again only after years
        for (const QJsonObject& entry : std::as_const(m_goneLayers)) {
            layers.append(entry);
        }
        setDeleted("layers", layers);
    } else {
        file.pages = m_pageOrder;
        file.sizes = m_pageMetadata;
        file.pdfPages = m_pagePdfIndex;
        file.pdfs = m_pagePdfSource;
        file.unknown = m_pageMetadataUnknown;
        file.withFile = m_pdfPagesWithFile;
        setDeleted("pages", stillDeleted(m_gonePages, [&](const QString& uuid) {
            return m_pageMetadata.find(uuid) != m_pageMetadata.end();
        }));
    }
    if (!deleted.isEmpty()) {
        file.header[QStringLiteral("deleted")] = deleted;
    }
    QStringList changed = NotebookFile::changes(m_writtenHeader, file.header);
    if (m_pagesMoved) {
        changed.append(QStringLiteral("pages"));
    }
    QString since;  // what was deleted has the time at which that was
    for (const auto* gone : {&m_gonePages, &m_goneTiles, &m_goneLayers}) {
        for (const QJsonObject& entry : *gone) {
            const QString at = entry.value(QStringLiteral("deleted_at")).toString();
            if (entry.value(QStringLiteral("deleted_by")).toString() == DeviceStore::deviceId() && at > m_revision.at
                && (since.isEmpty() || at < since)) {
                since = at;
            }
        }
    }
    m_revision.next(since);
    m_changed = ChangeList::next(m_changed, changed, m_revision.stamp(), [&](const QString& name) {
        return m_gonePages.contains(name) || m_goneLayers.contains(name.section(QLatin1Char('/'), 0, 0));
    });
    if (!m_changed.isEmpty()) {
        file.header[QStringLiteral("changed")] = m_changed;
    }
    m_revision.write(file.header);
    return file;
}

#ifdef SPEEDYNOTE_DEBUG
bool Document::mainFileIsCurrent(const QString& path)
{
    const Revision before = m_revision;
    const QJsonArray changedBefore = m_changed;
    std::set<TileCoord> tiles = m_tileIndex;
    QJsonObject should = mainFile(tiles).toJson();
    m_revision = before;
    m_changed = changedBefore;
    QJsonObject is = NotebookFile::read(path).json;
    for (const char* field : {Revision::kNumber, Revision::kBy, Revision::kAt, Revision::kKnown, "changed"}) {
        should.remove(QLatin1String(field));
        is.remove(QLatin1String(field));
    }
    // Through a file and back, as numbers are kept in different ways
    should = QJsonDocument::fromJson(NotebookFile::toData(should)).object();
    if (should != is) {
        qWarning().noquote() << "Should be:" << NotebookFile::toData(should).left(4000)
                             << "\nis:" << NotebookFile::toData(is).left(4000);
    }
    return should == is;
}
#endif

// ============================================================================
// The whole notebook
// ============================================================================

void Document::copyContainer(BundleSave& save, const QString& oldBundlePath, const QString& stem)
{
    for (const char* suffix : {".json", ".ocr.json"}) {
        const QString file = stem + QLatin1String(suffix);
        const QString source = oldBundlePath + QLatin1Char('/') + file;
        // PDF pages nothing was added to have no file
        if (QFile::exists(source)) {
            save.copy(source, file);
        }
    }
}

void Document::removeContainer(BundleSave& save, const QString& stem)
{
    save.remove(stem + QStringLiteral(".json"));
    save.remove(stem + QStringLiteral(".ocr.json"));
}

void Document::removeContainersOfOthers(BundleSave& save, const std::set<TileCoord>& tiles) const
{
    // Replacing a notebook: files it leaves behind would be taken for ours
    QSet<QString> ours;
    for (const TileCoord& coord : tiles) {
        ours.insert(QStringLiteral("tiles/") + tileKey(coord));
    }
    if (!isEdgeless()) {
        for (const QString& uuid : m_pageOrder) {
            ours.insert(QStringLiteral("pages/") + uuid);
        }
    }
    for (const QString& folder : {QStringLiteral("pages/"), QStringLiteral("tiles/")}) {
        const QStringList files = QDir(m_bundlePath + QLatin1Char('/') + folder)
                                      .entryList({QStringLiteral("*.json")}, QDir::Files);
        for (const QString& file : files) {
            const QString stem = folder + file.left(file.indexOf(QLatin1Char('.')));
            if (!ours.contains(stem)) {
                save.remove(folder + file);
            }
        }
    }
}

bool Document::saveBundle(const QString& path, bool finalize)
{
    finishSaving();
    m_madeRoom = false;
    do {
        const std::shared_ptr<Saving> saving = prepareSave(path, finalize);
        if (!saving) {
            return false;
        }
        saving->write();
        if (completeSave(*saving)) {
            return true;
        }
    } while (m_madeRoom);  // sooner or later, there are no old versions left
    return false;
}

bool Document::canStartSaving()
{
    collectFinishedImageWrites(false);
    return !m_saving && !isReadOnly() && m_pendingImageWrites.isEmpty();
}

QFuture<void> Document::startSaving(const QString& path)
{
    if (!canStartSaving()) {
        return {};
    }
    m_madeRoom = false;
    // Everything else that could be copied from another place needs saveBundle()
    Q_ASSERT(m_bundlePath.isEmpty() || QDir::cleanPath(m_bundlePath) == QDir::cleanPath(path));
    m_saving = prepareSave(path, false);
    if (!m_saving) {
        return {};
    }
    m_savingDone = QtConcurrent::run(&savePool(), [saving = m_saving] {
        BackgroundThread::giveWay();
        saving->write();
    });
    return m_savingDone;
}

bool Document::finishSaving()
{
    if (!m_saving) {
        return m_saveProblem == SaveProblem::None;
    }
    m_savingDone.waitForFinished();
    const std::shared_ptr<Saving> saving = std::exchange(m_saving, nullptr);
    m_savingDone = {};
    const bool saved = completeSave(*saving);
    const QHash<QString, InkText> texts = std::exchange(m_ocrToSave, {});
    for (auto it = texts.cbegin(); it != texts.cend(); ++it) {
        TileCoord coord;
        if (isEdgeless() ? coordOfKey(it.key(), coord) && (isTileLoaded(coord) || tileExistsOnDisk(coord)) : pageIndexByUuid(it.key()) >= 0) {
            saveOcr(it.key(), it.value());
        }
    }
    return saved;
}

std::shared_ptr<Document::Saving> Document::prepareSave(const QString& path, bool finalize)
{
    m_saveProblem = SaveProblem::Other;
    ++m_bundleWrites;  // whatever is being read may be outdated
    // Save old bundle path before overwriting - needed for copying evicted tiles/pages
    QString oldBundlePath = m_bundlePath;
    const bool newPlace = QDir::cleanPath(oldBundlePath) != QDir::cleanPath(path);
    const bool savingToNewLocation = newPlace && !oldBundlePath.isEmpty();
    if (isReadOnly() && (!newPlace || m_readOnly == ReadOnly::NewerVersion)) {
        qWarning() << "Not saved, as it is open for reading only:" << oldBundlePath;
        m_saveProblem = SaveProblem::NoPermission;
        return nullptr;
    }
    // Written again, it would have only the pages that are in memory
    if (!newPlace && m_lazyLoadEnabled && !NotebookFile::exists(path)) {
        qWarning() << "Not saved, as its folder is gone:" << path;
        m_saveProblem = SaveProblem::FolderGone;
        return nullptr;
    }
    // Complete writes against the old bundle before Save As changes the path
    // and before any page/tile JSON is serialized.
    flushPendingImageWrites();
    if (newPlace) {
        IndexWork::stop(path);
    }
    if (!BundleSave::finish(path) || !BundleSave::finish(oldBundlePath)) {
        m_saveProblem = problemOf(path);
        return nullptr;
    }
    m_bundlePath = path;
    const auto fail = [&]() -> std::shared_ptr<Saving> {
        m_bundlePath = oldBundlePath;
        m_saveProblem = problemOf(path);
        return nullptr;
    };

#ifdef Q_OS_HARMONY
    // A regular file can be sitting where the bundle directory needs to go: the
    // system save picker creates an empty file at the chosen path before handing
    // it back, and builds before the picker was bypassed left those behind.
    // Without clearing it, every later save to that name fails on mkpath. The
    // save dialog has already confirmed the overwrite by this point, and the
    // emptiness check keeps this from touching anything that holds data.
    if (QFileInfo(path).isFile() && QFileInfo(path).size() == 0) {
        QFile::remove(path);
    }
#endif

    // From here on, nothing changes in the notebook before save.commit(). The
    // exceptions only ever add files: the marker, images, and bundled PDFs, whose
    // existing pages keep their places.
    const auto saving = std::make_shared<Saving>(path);
    BundleSave& save = saving->save;
    saving->oldPath = oldBundlePath;
    saving->newPlace = newPlace;
    // From then on, 1.x can't open it any more. Usually the DocumentManager has made
    // the copy already, without keeping the user waiting.
    saving->upgrading = m_oldFormat && !newPlace;
    saving->needsOldCopy = saving->upgrading && needsOldCopy();
    saving->onlyNew = filesOnlyNew();

    // Phase O1.6: Create assets directory for object files (images, etc.)
    if (!QDir().mkpath(path + "/assets/images")) {
        qWarning() << "Cannot create assets/images directory" << path;
        return fail();
    }

    // For file managers. (After the folder is made: a new notebook had none until its second save.)
    if (const QString marker = path + QLatin1String("/.snb_marker"); !QFile::exists(marker)) {
        QFile file(marker);
        if (!file.open(QIODevice::WriteOnly)) {
            qWarning() << "Cannot write" << marker;
        }
    }

    // Copy existing assets before saveUnsavedImages(). Otherwise every loaded
    // original-format image appears missing in the new bundle and is needlessly
    // re-encoded from its pixmap, while evicted pages can retain dangling paths
    // if the later best-effort copy fails.
    if (savingToNewLocation) {
        const QDir oldBundle(oldBundlePath);
        QDirIterator assets(oldBundlePath + "/assets", QDir::Files, QDirIterator::Subdirectories);
        while (assets.hasNext()) {
            const QString source = assets.next();
            const QString file = oldBundle.relativeFilePath(source);
            const QString target = path + QLatin1Char('/') + file;
            // Images are named after their content. Anything else, such as the
            // linked notes, may differ from what a replaced notebook had there.
            if (m_waitingAssets.contains(file)) {
                continue;  // a newer note that couldn't be written there
            }
            if (!file.startsWith(QLatin1String("assets/images/"))) {
                save.copy(source, file);
            } else if (!QFile::exists(target) && !BundleSave::copyFile(source, target)) {
                qWarning() << "Failed to copy asset" << source << "to" << target;
                return fail();
            }
        }
        for (auto it = m_goneTiles.cbegin(); it != m_goneTiles.cend(); ++it) {
            if (TileCoord coord; coordOfKey(it.key(), coord) && m_tileIndex.count(coord) == 0
                && m_tiles.count(coord) == 0 && !m_statesOfGone.contains(it.key())) {
                copyContainer(save, oldBundlePath, stemOf(it.key()));  // says what was deleted there
            }
        }
        const QStringList others = unknownFiles(oldBundlePath);
        for (const QString& file : others) {
            save.copy(oldBundle.filePath(file), file);
        }
    }
    
    // Phase O2 (BF.2): Save any unsaved images to assets folder BEFORE saving page JSON.
    // 
    // This is critical for images pasted into a NEW document before first save:
    // - When paste happens, bundlePath is empty, so saveToAssets() is skipped
    // - The image exists only as cachedPixmap with imagePath = ""
    // - Here we finally have a bundle path, so we can save images and set imagePath
    // - Then the serialized page JSON will have the correct imagePath reference
    if (saveUnsavedImages(path) < 0) {
        return fail();
    }

    // Plan A2 / Q7.2: drop any PDF source no page references anymore (e.g. after
    // deleting all pages backed by an imported source, or every primary-PDF page).
    // Done before the relative-path refresh and toJson() below so the serialized
    // pdf_sources[] and legacy pdf_path mirror reflect only live sources.
    // Only a change to the pages can make one unused; looking at all of them each
    // time would take longer the more there are.
    if (m_listChanged || newPlace) {
        saving->unusedPdfs = pruneUnreferencedSources();
    }

    // Save As must carry existing bundled fallbacks to the new bundle before
    // finalization decides that every referenced page is already materialized.
    if (!oldBundlePath.isEmpty()
        && QDir::cleanPath(oldBundlePath) != QDir::cleanPath(path)) {
        for (const PdfSource& source : m_pdfSources) {
            if (!source.bundled || source.bundledFile.isEmpty()) continue;
            const QString oldFile =
                QDir(oldBundlePath).absoluteFilePath(source.bundledFile);
            const QString newFile = QDir(path).absoluteFilePath(source.bundledFile);
            if (!QFileInfo::exists(oldFile) || !QDir().mkpath(QFileInfo(newFile).absolutePath())
                || !BundleSave::copyFile(oldFile, newFile)) {
                qWarning() << "Cannot copy bundled PDF during Save As:" << oldFile;
                return fail();
            }
        }
    }

    // Plan B2 (Q12.1 Option D): on finalize (document close / .snbx export), graft
    // each non-primary imported source's referenced pages into a bundled mini-PDF so
    // the bundle is self-contained. Done before the relative-path refresh and toJson()
    // so the serialized pdf_sources[] carry bundled/bundled_file/page_map. Ordinary
    // saves/autosaves pass finalize=false and skip this entirely.
    if (finalize) {
        QString materializeError;
        materializeSources(&materializeError);
        if (needsMaterialization()) {
            qWarning() << "Cannot finalize bundle PDF sources:" << materializeError;
            return fail();
        }
    }
    
    // Refresh each PDF source's relative path against the bundle location so the
    // serialized pdf_sources[]/pdf_relative_path reflect the current save target.
    {
        QDir bundleDir(path);
        for (PdfSource& s : m_pdfSources) {
            // Once is enough: if its drive is gone, looking for it can take seconds
            if (!newPlace && !s.relativePath.isEmpty() && m_placedPdfs.value(s.id) == s.path) {
                continue;
            }
            // Found only because of where it is from the notebook: it doesn't move along
            if (savingToNewLocation && !s.relativePath.isEmpty() && !QFileInfo::exists(s.path)) {
                const QString found = QDir(oldBundlePath).absoluteFilePath(s.relativePath);
                if (QFileInfo::exists(found)) {
                    s.path = QDir::cleanPath(found);
                }
            }
            // The PDF may be at another place on each device. As long as the path
            // leads to it here, it isn't changed back and forth.
            const bool works = !newPlace && !s.relativePath.isEmpty()
                && QFileInfo::exists(bundleDir.absoluteFilePath(s.relativePath));
            if (!works && !s.path.isEmpty() && (newPlace || QFileInfo::exists(s.path))) {
                s.relativePath = bundleDir.relativeFilePath(s.path);
            }
            m_placedPdfs.insert(s.id, s.path);
        }
    }
    
    // ========== PAGES AND TILES ==========
    if (isEdgeless()) {
        for (const auto& [coord, tile] : m_tiles) {
            const bool isNew = m_tileIndex.count(coord) == 0;
            // When saving to new location: save ALL in-memory tiles
            // When saving to same location: only save dirty/new tiles
            if (!isNew && !newPlace && m_dirtyTiles.count(coord) == 0) {
                continue;
            }
            if (!addTile(*saving, coord, oldBundlePath)) {
                return fail();
            }
            if (isNew) {
                saving->newTiles.insert(coord);
            }
        }
        if (savingToNewLocation) {
            // Tiles on disk but not in memory
            for (const TileCoord& coord : m_tileIndex) {
                if (m_tiles.find(coord) == m_tiles.end()) {
                    copyContainer(save, oldBundlePath, QStringLiteral("tiles/") + tileKey(coord));
                }
            }
        }
        for (const TileCoord& coord : m_deletedTiles) {
            if (m_tileIndex.count(coord) != 0 || saving->newTiles.count(coord) != 0) {
                continue;
            }
            const QString key = tileKey(coord);
            const auto state = m_statesOfGone.constFind(key);
            if (state == m_statesOfGone.cend()) {
                removeContainer(save, stemOf(key));
                continue;
            }
            const auto snapshot = std::make_shared<PageSnapshot>(PageSnapshot::ofEmptyTile(*state, coord));
            save.write(stemOf(key) + QStringLiteral(".json"), [snapshot] { return snapshot->toData(); });
            save.remove(stemOf(key) + QStringLiteral(".ocr.json"));
            saving->containers.push_back({key, snapshot, {}, {}});
        }
    } else {
        for (const auto& [uuid, page] : m_loadedPages) {
            // When saving to new location: save ALL in-memory pages (with content)
            // When saving to same location: only save dirty pages
            const bool isDirty = newPlace || m_dirtyPages.count(uuid) > 0;
            if (!page->isPlainPdfPage()) {
                if (isDirty) {
                    addContainer(*saving, uuid, PageSnapshot::ofPage(*page), *page);
                    noteHasFile(uuid, true);
                }
                continue;
            }
            // PDF pages with nothing on them have no file: they are made from the list
            if (m_pagePdfIndex.count(uuid) == 0
                || (!page->pdfSourceId.isEmpty() && m_pagePdfSource[uuid] != page->pdfSourceId)) {
                m_pagePdfIndex.emplace(uuid, page->pdfPageNumber);
                if (!page->pdfSourceId.isEmpty()) {
                    m_pagePdfSource[uuid] = page->pdfSourceId;
                }
                m_pagesOfPdfKnown = false;
                m_listChanged = true;
            }
            // Its file is from when it had content. If nothing was changed
            // here, there was none, and one that is there now was away.
            if (isDirty) {
                noteHasFile(uuid, false);
                save.remove(QStringLiteral("pages/%1.json").arg(uuid));
                saving->containers.push_back({uuid, nullptr, {}, {}});
            }
        }
        if (savingToNewLocation) {
            for (const QString& uuid : std::as_const(m_pageOrder)) {
                if (m_loadedPages.find(uuid) != m_loadedPages.end()) {
                    continue;
                }
                const QString stem = QStringLiteral("pages/") + uuid;
                if (!QFile::exists(oldBundlePath + QLatin1Char('/') + stem + QStringLiteral(".json"))
                    && m_pagePdfIndex.count(uuid) > 0) {
                    // Nothing on it; an older version of this notebook may differ
                    removeContainer(save, stem);
                } else {
                    copyContainer(save, oldBundlePath, stem);
                }
            }
        }
        for (const QString& uuid : m_deletedPages) {
            removeContainer(save, QStringLiteral("pages/") + uuid);
        }
    }
    std::set<TileCoord> listedTiles = m_tileIndex;
    listedTiles.insert(saving->newTiles.cbegin(), saving->newTiles.cend());
    if (newPlace) {
        std::set<TileCoord> ours = listedTiles;
        for (auto it = m_goneTiles.cbegin(); it != m_goneTiles.cend(); ++it) {
            if (TileCoord coord; coordOfKey(it.key(), coord)) {
                ours.insert(coord);
            }
        }
        removeContainersOfOthers(save, ours);
    }
    
    // ========== MAIN FILE ==========
    // Only if it changed: it has a line for each page, and between devices that
    // share the notebook it is the file that both would change.
    updateReach();
    saving->header = toJson();
    saving->listChanged = m_listChanged || !saving->newTiles.empty();
    saving->wroteMain = newPlace || m_oldFormat || saving->listChanged || saving->header != m_writtenHeader;
#ifdef SPEEDYNOTE_DEBUG
    if (!saving->wroteMain && checkMainFile && !mainFileIsCurrent(path)) {
        qFatal("The list of pages changed, but m_listChanged isn't set");
    }
#endif
    if (saving->wroteMain) {
        const QStringList gone = m_goneTiles.keys();
        MainFile file = mainFile(listedTiles);
        for (const QString& key : gone) {  // long ago
            if (TileCoord coord; !m_goneTiles.contains(key) && coordOfKey(key, coord) && listedTiles.count(coord) == 0
                && !saving->has(key)) {
                removeContainer(save, stemOf(key));
            }
        }
        // Last, for programs that read the folder while it is being changed
        save.write(QLatin1String(NotebookFile::kName),
                   [file = std::move(file)] { return NotebookFile::toData(file.toJson()); });
        saving->mainRevision = m_revision;
        save.remove(QLatin1String(NotebookFile::kOldName));
    }
    if (!m_temporary) {
        saving->deviceId = id;
        saving->view = viewToJson();
        if (!newPlace && !saving->upgrading && saving->view == m_savedView) {
            saving->view = {};
        }
    }
    
    saving->hasList = true;
    if (!newPlace) {
        setHistory(*saving);
    }
    
    // From now on, all of this counts as saved
    saving->modified = modified;
    modified = false;
    m_listChanged = false;
    saving->pagesMoved = std::exchange(m_pagesMoved, false);
    m_tileIndex = std::move(listedTiles);
    ++m_tileSetVersion;
    saving->dirtyPages = std::exchange(m_dirtyPages, {});
    saving->deletedPages = std::exchange(m_deletedPages, {});
    saving->dirtyTiles = std::exchange(m_dirtyTiles, {});
    saving->deletedTiles = std::exchange(m_deletedTiles, {});
    return saving;
}

bool Document::completeSave(const Saving& saving)
{
    ++m_bundleWrites;  // whatever is being read may be outdated
    if (saving.needsOldCopy) {
        m_oldCopy = saving.oldCopy;
    }
    m_saveProblem = saving.problem;
    m_madeRoom = saving.madeRoom;
    if (!saving.ok) {
        qWarning() << "Cannot save bundle" << saving.path;
        if (!saving.newPlace) {  // some of it may be there all the same
            for (const Saving::Container& container : saving.containers) {
                if (const auto it = m_onDisk.find(container.key); it != m_onDisk.end() && container.snapshot) {
                    it->attempted = container.snapshot->fileState().revision;
                }
            }
            m_onDisk[QString()].attempted = saving.mainRevision;
        }
        m_bundlePath = saving.oldPath;
        modified = modified || saving.modified;
        m_listChanged = m_listChanged || saving.listChanged;
        m_pagesMoved = m_pagesMoved || saving.pagesMoved;
        for (const QString& uuid : saving.dirtyPages) {
            if (m_loadedPages.count(uuid) > 0) {
                m_dirtyPages.insert(uuid);
            }
        }
        for (const QString& uuid : saving.deletedPages) {
            if (m_pageMetadata.count(uuid) == 0) {
                m_deletedPages.insert(uuid);
            }
        }
        for (const TileCoord& coord : saving.newTiles) {
            m_tileIndex.erase(coord);
        }
        ++m_tileSetVersion;
        for (const TileCoord& coord : saving.dirtyTiles) {
            if (m_tiles.count(coord) > 0) {
                m_dirtyTiles.insert(coord);
            }
        }
        for (const TileCoord& coord : saving.deletedTiles) {
            if (m_tileIndex.count(coord) == 0) {
                m_deletedTiles.insert(coord);
            }
        }
        return false;
    }
    
    if (saving.wroteMain) {
        m_writtenHeader = saving.header;
        m_oldFormat = false;
    }
    if (saving.newPlace) {
        m_onDisk.clear();
    }
    if (saving.wroteMain) {
        m_onDisk.insert(QString(), {saving.mainStamp, saving.mainRevision, {}});
    }
    for (const QString& uuid : saving.deletedPages) {
        m_onDisk.remove(uuid);
    }
    for (const TileCoord& coord : saving.deletedTiles) {
        m_onDisk.remove(tileKey(coord));
    }
    takeSaved(saving);
    if (saving.newPlace && !saving.oldPath.isEmpty()) {
        restoreSavedVersions(saving.oldPath);  // the original stays as it was saved
    } else {
        m_savedVersions.clear();
        QDir(saving.path + QLatin1Char('/') + QLatin1String(kUnsavedFolder)).removeRecursively();
    }
    m_lazyLoadEnabled = true;
    if (saving.newPlace) {
        m_readOnly = ReadOnly::No;
        m_savedView = {};
    }
    if (!saving.view.isEmpty()) {
        m_savedView = saving.view;
    }
    return true;
}

QSet<QString> Document::filesOnlyNew() const
{
    QSet<QString> files;
    for (auto it = m_savedVersions.cbegin(); it != m_savedVersions.cend(); ++it) {
        if (!it.value()) {
            files.insert(it.key());
        }
    }
    return files;
}

bool Document::makeOldCopy(NotebookUpgrade::Progress* progress)
{
    if (!needsOldCopy()) {
        return true;
    }
    m_oldCopy = NotebookUpgrade::makeOldCopy(m_bundlePath, progress, filesOnlyNew());
    return m_oldCopy.done();
}

bool Document::saveWithoutUpgrade()
{
    // The same as when pages leave memory: after a crash, they are taken in
    return isOldFormat() && saveDirtyContainers();
}

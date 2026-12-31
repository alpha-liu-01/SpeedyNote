#include "NotebookLibrary.h"
#include "NotebookFile.h"
#include "../library/PlaceNames.h"

#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFileInfo>
#include <QSaveFile>
#include <QThreadPool>
#include <QtConcurrent>
#include <algorithm>

/// Writes the list, one time after the other
static QThreadPool& writer()
{
    static QThreadPool pool;
    pool.setMaxThreadCount(1);
    return pool;
}

// Static singleton instance
NotebookLibrary* NotebookLibrary::s_instance = nullptr;

NotebookLibrary::NotebookLibrary(QObject* parent)
    : QObject(parent)
{
    // Set up paths for library data (persistent) and thumbnail cache (clearable)
    QString dataPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QString cachePath = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
#ifdef SPEEDYNOTE_DEBUG
    if (!testFolder.isEmpty()) {
        dataPath = cachePath = testFolder;
    }
#endif
    
    m_libraryFilePath = dataPath + "/notebook_library.json";
    m_thumbnailCachePath = cachePath + "/thumbnails";
    
    // Ensure directories exist
    QDir().mkpath(dataPath);
    QDir().mkpath(m_thumbnailCachePath);
    
    // Set up debounced save timer
    m_saveTimer.setSingleShot(true);
    connect(&m_saveTimer, &QTimer::timeout, this, [this] {
        // With thousands of notebooks this takes a while
        writer().start([path = m_libraryFilePath, books = m_notebooks, starred = m_starredFolderOrder, recent = m_recentFolders] {
            write(path, toData(books, starred, recent));
        });
    });
    
    // Load existing library data
    load();

    // Enforce the cache ceiling once per run. Without this call the limit below was
    // never applied to anything -- and on Android, iOS and HarmonyOS the user cannot
    // open the cache directory to clear it by hand.
    cleanupThumbnailCache();
}

NotebookLibrary* NotebookLibrary::instance()
{
    if (!s_instance) {
        s_instance = new NotebookLibrary();
    }
    return s_instance;
}

// === For the new UI ===

void NotebookInfo::readClassification(const QJsonObject& info)
{
    category = info.value(QLatin1String("category")).toString().trimmed();
    rating = info.value(QLatin1String("rating")).toInt();
    if (rating < 0 || rating > kStars) {
        rating = 0;
    }
}

void NotebookInfo::writeClassification(QJsonObject& info) const
{
    if (!category.isEmpty()) {
        info.insert(QStringLiteral("category"), category);
    }
    if (rating > 0) {
        info.insert(QStringLiteral("rating"), rating);
    }
}

void NotebookLibrary::setClassification(const QStringList& paths, const std::optional<QString>& category, std::optional<int> rating)
{
    if (paths.isEmpty() || (rating && (*rating < 0 || *rating > NotebookInfo::kStars))) {
        return;
    }
    const QSet<QString> selected(paths.cbegin(), paths.cend());
    const QString name = category ? category->trimmed() : QString();
    bool changed = false;
    for (NotebookInfo& book : m_notebooks) {
        if (!selected.contains(book.bundlePath)) {
            continue;
        }
        if (category && book.category != name) {
            book.category = name;
            changed = true;
        }
        if (rating && book.rating != *rating) {
            book.rating = *rating;
            changed = true;
        }
    }
    if (changed) {
        markDirty();
    }
}

/// The star of the old UI, and of 1.x, is the third mark. Nobody has told the notebook.
static void putStarIntoMarks(NotebookInfo& book)
{
    if (book.isStarred != book.marks.contains(NotebookFile::kStar)) {
        if (book.isStarred) {
            book.marks.append(NotebookFile::kStar);
            std::sort(book.marks.begin(), book.marks.end());
        } else {
            book.marks.removeAll(NotebookFile::kStar);
        }
        book.marksHere = true;
    }
}

QString NotebookLibrary::stampOf(const QString& bundlePath)
{
    for (const char* name : {NotebookFile::kName, NotebookFile::kOldName}) {
        const QFileInfo file(bundlePath + QLatin1Char('/') + QLatin1String(name));
        if (file.exists()) {
            return QString::number(file.lastModified().toMSecsSinceEpoch(), 36) + QLatin1Char('.')
                + QString::number(file.size(), 36);
        }
    }
    return {};
}

bool NotebookLibrary::describe(NotebookInfo& nb)
{
    const QString stamp = stampOf(nb.bundlePath);
    const NotebookFile::Contents contents = NotebookFile::read(nb.bundlePath);
    if (!contents.ok()) {
        qWarning() << "NotebookLibrary: Cannot read" << nb.bundlePath << contents.error;
        return false;
    }
    nb.name = PlaceNames::shown(contents.name(), nb.bundlePath);
    nb.documentId = contents.id();
    nb.lastModified = NotebookFile::lastChanged(nb.bundlePath);
    nb.isEdgeless = contents.isEdgeless();
    nb.pages = nb.isEdgeless ? 0 : int(contents.json.value(QLatin1String("pages")).toArray().size());
    nb.pdfFileName = NotebookFile::mainPdfName(contents.json);
    nb.isPdfBased = !nb.pdfFileName.isEmpty();
    nb.pdfs = NotebookFile::pdfPaths(nb.bundlePath, contents);
    nb.pdfHash.clear();
    const QJsonArray pdfs = contents.json.value(QLatin1String("pdfs")).toArray();
    for (const auto& pdf : pdfs) {
        if (pdf.toObject().value(QLatin1String("primary")).toBool()) {
            nb.pdfHash = pdf.toObject().value(QLatin1String("hash")).toString();
        }
    }
    nb.stamp = stamp;
    if (const QList<int> marks = NotebookFile::marksOf(contents.json);
        !nb.marksHere || contents.json.contains(QLatin1String("marks"))) {
        // A star from before isn't in the notebook until that is saved
        nb.marks = marks;
        nb.marksHere = false;
    }
    nb.isStarred = nb.marks.contains(NotebookFile::kStar);
    if (!nb.isStarred) {
        nb.starredFolder.clear();
    }
    return true;
}

void NotebookLibrary::take(const QList<NotebookInfo>& books, const QStringList& gone, const QSet<QString>& away,
                           const QHash<QString, QString>& moved)
{
    if (books.isEmpty() && gone.isEmpty() && away.isEmpty() && moved.isEmpty()) {
        return;
    }
    QHash<QString, qsizetype> places;
    places.reserve(m_notebooks.size());
    for (qsizetype i = 0; i < m_notebooks.size(); ++i) {
        places.insert(m_notebooks[i].bundlePath, i);
    }
    bool changed = !gone.isEmpty() || !moved.isEmpty();
    for (const QString& path : away) {
        if (const auto it = places.constFind(path); it != places.cend() && !m_notebooks[*it].away) {
            m_notebooks[*it].away = true;
            changed = true;
        }
    }
    QHash<QString, NotebookInfo> before;  // of those that somebody else has moved, by their new path
    for (auto it = moved.cbegin(); it != moved.cend(); ++it) {
        if (const auto place = places.constFind(it.key()); place != places.cend()) {
            before.insert(it.value(), m_notebooks[*place]);
        }
    }
    for (NotebookInfo book : books) {
        const auto place = places.constFind(book.bundlePath);
        if (const auto was = before.constFind(book.bundlePath); was != before.cend() && place == places.cend()) {
            book.lastAccessed = was->lastAccessed;
            book.starredFolder = was->starredFolder;
            book.category = was->category;
            book.rating = was->rating;
            if (was->marksHere) {
                book.marks = was->marks;
                book.marksHere = true;
                book.isStarred = was->isStarred;
            }
        }
        if (place == places.cend()) {
            places.insert(book.bundlePath, m_notebooks.size());
            m_notebooks.append(book);
        } else {
            // Meanwhile it may have been opened, or got a mark
            NotebookInfo& now = m_notebooks[*place];
            if (book.lastAccessed < now.lastAccessed) {
                book.lastAccessed = now.lastAccessed;
            }
            book.starredFolder = now.starredFolder;
            // A background scan can have started before the latest edit.
            book.category = now.category;
            book.rating = now.rating;
            if (now.marksHere) {
                book.marks = now.marks;
                book.marksHere = true;
                book.isStarred = now.isStarred;
            }
            if (!book.isStarred) {
                book.starredFolder.clear();
            }
            now = book;
        }
        changed = true;
    }
    QSet<QString> without(gone.cbegin(), gone.cend());
    for (auto it = moved.cbegin(); it != moved.cend(); ++it) {
        without.insert(it.key());
    }
    m_notebooks.removeIf([&](const NotebookInfo& book) { return without.contains(book.bundlePath); });
    if (changed) {
        markDirty();
    }
}

void NotebookLibrary::changeSeveral(const QHash<QString, QString>& moved, const QStringList& removed, const QList<NotebookInfo>& added)
{
    const QSet<QString> without(removed.cbegin(), removed.cend());
    m_notebooks.removeIf([&](const NotebookInfo& book) { return without.contains(book.bundlePath); });
    for (NotebookInfo& book : m_notebooks) {
        if (const auto it = moved.constFind(book.bundlePath); it != moved.cend()) {
            book.name = PlaceNames::shown(book.name, it.value());
            book.bundlePath = it.value();
            book.stamp.clear();  // the next look reads the rest again
        }
    }
    for (const NotebookInfo& book : added) {
        if (!findNotebook(book.bundlePath)) {
            m_notebooks.append(book);
        }
    }
    markDirty();
}

void NotebookLibrary::setMarks(const QStringList& bundlePaths, const std::function<void(NotebookInfo&)>& change)
{
    for (const QString& path : bundlePaths) {
        if (NotebookInfo* book = findNotebook(path)) {
            change(*book);
            std::sort(book->marks.begin(), book->marks.end());
            book->isStarred = book->marks.contains(NotebookFile::kStar);
            if (!book->isStarred) {
                book->starredFolder.clear();
            }
        }
    }
    markDirty();
}

// === Recent Management ===

QList<NotebookInfo> NotebookLibrary::recentNotebooks() const
{
    // Return copy sorted by lastAccessed (newest first)
    QList<NotebookInfo> sorted = m_notebooks;
    std::sort(sorted.begin(), sorted.end(), [](const NotebookInfo& a, const NotebookInfo& b) {
        return a.lastAccessed > b.lastAccessed;
    });
    return sorted;
}

void NotebookLibrary::addToRecent(const QString& bundlePath)
{
    // Check if already exists
    NotebookInfo* existing = findNotebook(bundlePath);
    if (existing) {
        // Update lastAccessed and refresh metadata
        existing->lastAccessed = QDateTime::currentDateTime();
        
        if (existing->stamp != stampOf(bundlePath)) {
            describe(*existing);
        }
        existing->lastModified = NotebookFile::lastChanged(bundlePath);
        existing->away = false;
        
        markDirty();
        return;
    }
    
    NotebookInfo nb;
    nb.bundlePath = bundlePath;
    if (!describe(nb)) {
        return;
    }
    nb.lastAccessed = QDateTime::currentDateTime();
    
    // Add to list
    m_notebooks.append(nb);
    markDirty();
}

bool NotebookLibrary::updateBundlePath(const QString& oldPath, const QString& newPath)
{
    if (oldPath.isEmpty() || newPath.isEmpty()) {
        return false;
    }

    // A second record at the destination would make the path key ambiguous.
    if (oldPath != newPath && findNotebook(newPath)) {
        qWarning() << "NotebookLibrary: Cannot update bundle path; destination is already tracked:"
                   << newPath;
        return false;
    }

    NotebookInfo* notebook = findNotebook(oldPath);
    if (!notebook) {
        // The bundle may not have been in the recent library yet. Track it at
        // its new location so a successful filesystem rename is still visible.
        addToRecent(newPath);
        return findNotebook(newPath) != nullptr;
    }

    notebook->bundlePath = newPath;

    // Library state that is not stored in the notebook (star/folder/access history) and
    // stable document identity remain attached to the existing NotebookInfo.
    describe(*notebook);
    markDirty();
    return true;
}

void NotebookLibrary::removeFromRecent(const QString& bundlePath)
{
    for (int i = 0; i < m_notebooks.size(); ++i) {
        if (m_notebooks[i].bundlePath == bundlePath) {
            m_notebooks.removeAt(i);
            markDirty();
            return;
        }
    }
}

void NotebookLibrary::updateLastAccessed(const QString& bundlePath)
{
    NotebookInfo* nb = findNotebook(bundlePath);
    if (nb) {
        nb->lastAccessed = QDateTime::currentDateTime();
        markDirty();
    }
}

// === Starred Management ===

QList<NotebookInfo> NotebookLibrary::starredNotebooks() const
{
    // Collect starred notebooks grouped by folder
    // Order: folders in m_starredFolderOrder, then unfiled (empty folder)
    QList<NotebookInfo> result;
    
    // First, add notebooks in each folder (in folder order)
    for (const QString& folder : m_starredFolderOrder) {
        for (const auto& nb : m_notebooks) {
            if (nb.isStarred && nb.starredFolder == folder) {
                result.append(nb);
            }
        }
    }
    
    // Then, add unfiled starred notebooks (empty starredFolder)
    for (const auto& nb : m_notebooks) {
        if (nb.isStarred && nb.starredFolder.isEmpty()) {
            result.append(nb);
        }
    }
    
    return result;
}

void NotebookLibrary::setStarred(const QString& bundlePath, bool starred)
{
    NotebookInfo* nb = findNotebook(bundlePath);
    if (!nb) {
        return;
    }
    
    if (nb->isStarred == starred) {
        return; // No change
    }
    
    nb->isStarred = starred;
    putStarIntoMarks(*nb);
    
    // Clear folder assignment when unstarring
    if (!starred) {
        nb->starredFolder.clear();
    }
    
    markDirty();
}

void NotebookLibrary::setStarredFolder(const QString& bundlePath, const QString& folder)
{
    NotebookInfo* nb = findNotebook(bundlePath);
    if (!nb) {
        return;
    }
    
    // Auto-star if assigning to a folder
    if (!folder.isEmpty() && !nb->isStarred) {
        nb->isStarred = true;
        putStarIntoMarks(*nb);
    }
    
    // Validate folder exists (unless unfiled)
    if (!folder.isEmpty() && !m_starredFolderOrder.contains(folder)) {
        qWarning() << "NotebookLibrary: Folder" << folder << "does not exist";
        return;
    }
    
    nb->starredFolder = folder;
    markDirty();
}

QStringList NotebookLibrary::starredFolders() const
{
    return m_starredFolderOrder;
}

QStringList NotebookLibrary::recentFolders() const
{
    // Filter to only include folders that still exist
    QStringList result;
    for (const QString& folder : m_recentFolders) {
        if (m_starredFolderOrder.contains(folder)) {
            result.append(folder);
        }
    }
    return result;
}

void NotebookLibrary::recordFolderUsage(const QString& folder)
{
    if (folder.isEmpty()) {
        return;  // Don't track "Unfiled"
    }
    
    // Remove if already in list (will re-add at front)
    m_recentFolders.removeAll(folder);
    
    // Add to front
    m_recentFolders.prepend(folder);
    
    // Trim to max size
    while (m_recentFolders.size() > MAX_RECENT_FOLDERS) {
        m_recentFolders.removeLast();
    }
    
    // Save (no need to emit libraryChanged - UI doesn't depend on this)
    scheduleSave();
}

// -----------------------------------------------------------------------------
// Bulk Operations (L-007)
// -----------------------------------------------------------------------------

void NotebookLibrary::starNotebooks(const QStringList& bundlePaths)
{
    if (bundlePaths.isEmpty()) {
        return;
    }
    
    bool anyChanged = false;
    
    for (const QString& path : bundlePaths) {
        NotebookInfo* nb = findNotebook(path);
        if (nb && !nb->isStarred) {
            nb->isStarred = true;
            putStarIntoMarks(*nb);
            anyChanged = true;
        }
    }
    
    if (anyChanged) {
        markDirty();
    }
}

void NotebookLibrary::unstarNotebooks(const QStringList& bundlePaths)
{
    if (bundlePaths.isEmpty()) {
        return;
    }
    
    bool anyChanged = false;
    
    for (const QString& path : bundlePaths) {
        NotebookInfo* nb = findNotebook(path);
        if (nb && nb->isStarred) {
            nb->isStarred = false;
            putStarIntoMarks(*nb);
            nb->starredFolder.clear();  // Clear folder assignment when unstarring
            anyChanged = true;
        }
    }
    
    if (anyChanged) {
        markDirty();
    }
}

void NotebookLibrary::moveNotebooksToFolder(const QStringList& bundlePaths, const QString& folder)
{
    if (bundlePaths.isEmpty()) {
        return;
    }
    
    // Validate folder exists (unless unfiled)
    if (!folder.isEmpty() && !m_starredFolderOrder.contains(folder)) {
        qWarning() << "NotebookLibrary: Folder" << folder << "does not exist";
        return;
    }
    
    bool anyChanged = false;
    
    for (const QString& path : bundlePaths) {
        NotebookInfo* nb = findNotebook(path);
        if (!nb) {
            continue;
        }
        
        // Auto-star if assigning to a folder
        if (!folder.isEmpty() && !nb->isStarred) {
            nb->isStarred = true;
            putStarIntoMarks(*nb);
            anyChanged = true;
        }
        
        if (nb->starredFolder != folder) {
            nb->starredFolder = folder;
            anyChanged = true;
        }
    }
    
    if (anyChanged) {
        // Record folder usage for recent folders tracking (L-008)
        if (!folder.isEmpty()) {
            recordFolderUsage(folder);
        }
        markDirty();
    }
}

void NotebookLibrary::removeNotebooksFromFolder(const QStringList& bundlePaths)
{
    if (bundlePaths.isEmpty()) {
        return;
    }
    
    bool anyChanged = false;
    
    for (const QString& path : bundlePaths) {
        NotebookInfo* nb = findNotebook(path);
        if (nb && !nb->starredFolder.isEmpty()) {
            nb->starredFolder.clear();  // Move to unfiled
            anyChanged = true;
        }
    }
    
    if (anyChanged) {
        markDirty();
    }
}

void NotebookLibrary::createStarredFolder(const QString& name)
{
    if (name.isEmpty()) {
        qWarning() << "NotebookLibrary: Cannot create folder with empty name";
        return;
    }
    
    if (m_starredFolderOrder.contains(name)) {
        qWarning() << "NotebookLibrary: Folder" << name << "already exists";
        return;
    }
    
    m_starredFolderOrder.append(name);
    markDirty();
}

void NotebookLibrary::deleteStarredFolder(const QString& name)
{
    qsizetype index = m_starredFolderOrder.indexOf(name);
    if (index < 0) {
        return; // Folder doesn't exist
    }
    
    // Move all notebooks in this folder to unfiled
    for (int i = 0; i < m_notebooks.size(); ++i) {
        if (m_notebooks[i].starredFolder == name) {
            m_notebooks[i].starredFolder.clear();
        }
    }
    
    m_starredFolderOrder.removeAt(index);
    markDirty();
}

void NotebookLibrary::reorderStarredFolder(const QString& name, int newIndex)
{
    qsizetype currentIndex = m_starredFolderOrder.indexOf(name);
    if (currentIndex < 0) {
        return; // Folder doesn't exist
    }
    
    // Clamp newIndex to valid range
    newIndex = qBound(0, newIndex, static_cast<int>(m_starredFolderOrder.size()) - 1);
    
    if (currentIndex == newIndex) {
        return; // No change
    }
    
    // Remove and reinsert at new position
    m_starredFolderOrder.removeAt(currentIndex);
    m_starredFolderOrder.insert(newIndex, name);
    markDirty();
}

// === Search ===

QList<NotebookInfo> NotebookLibrary::search(const QString& query) const
{
    if (query.isEmpty()) {
        return {};
    }
    
    QString lowerQuery = query.toLower();
    
    // Collect matches with scores: 2 = exact match, 1 = contains
    QList<QPair<int, NotebookInfo>> scored;
    
    for (const auto& nb : m_notebooks) {
        int score = 0;
        
        // Check display name
        QString lowerName = nb.displayName().toLower();
        if (lowerName == lowerQuery) {
            score = 2; // Exact match
        } else if (lowerName.contains(lowerQuery)) {
            score = 1; // Contains
        }
        
        // Check PDF filename (if PDF-based and not already exact match)
        if (nb.isPdfBased && !nb.pdfFileName.isEmpty() && score < 2) {
            QString lowerPdf = nb.pdfFileName.toLower();
            if (lowerPdf == lowerQuery) {
                score = 2; // Exact match
            } else if (lowerPdf.contains(lowerQuery) && score < 1) {
                score = 1; // Contains (only if name didn't already match)
            }
        }
        
        if (score > 0) {
            scored.append({score, nb});
        }
    }
    
    // Sort by score descending, then by lastAccessed descending
    std::sort(scored.begin(), scored.end(), 
        [](const QPair<int, NotebookInfo>& a, const QPair<int, NotebookInfo>& b) {
            if (a.first != b.first) {
                return a.first > b.first; // Higher score first
            }
            return a.second.lastAccessed > b.second.lastAccessed; // More recent first
        });
    
    // Extract results
    QList<NotebookInfo> results;
    results.reserve(scored.size());
    for (const auto& pair : scored) {
        results.append(pair.second);
    }
    
    return results;
}

QStringList NotebookLibrary::searchStarredFolders(const QString& query) const
{
    if (query.isEmpty()) {
        return {};
    }
    
    QString lowerQuery = query.toLower();
    QStringList results;
    
    // Case-insensitive substring match on folder names
    for (const QString& folder : m_starredFolderOrder) {
        if (folder.toLower().contains(lowerQuery)) {
            results.append(folder);
        }
    }
    
    return results;
}

// === Thumbnails ===

QString NotebookLibrary::thumbnailPathFor(const QString& bundlePath) const
{
    const NotebookInfo* nb = findNotebook(bundlePath);
    return nb ? thumbnailOf(nb->documentId) : QString();
}

QString NotebookLibrary::thumbnailOf(const QString& documentId) const
{
    const QString cachePath = thumbnailFile(documentId);
    return !documentId.isEmpty() && QFileInfo::exists(cachePath) ? cachePath : QString();
}

void NotebookLibrary::removeThumbnail(const QString& documentId)
{
    if (const QString cached = thumbnailOf(documentId); !cached.isEmpty()) {
        QFile::remove(cached);
    }
}

void NotebookLibrary::saveThumbnail(const QString& bundlePath, const QPixmap& thumbnail)
{
    if (thumbnail.isNull()) {
        return;
    }
    
    // Find the notebook to get its documentId
    const NotebookInfo* nb = findNotebook(bundlePath);
    if (!nb || nb->documentId.isEmpty()) {
        qWarning() << "NotebookLibrary: Cannot save thumbnail - notebook not found or no ID";
        return;
    }
    
    // Ensure cache directory exists
    QDir().mkpath(m_thumbnailCachePath);
    
    QString cachePath = m_thumbnailCachePath + "/" + nb->documentId + ".png";
    
    if (!thumbnail.save(cachePath, "PNG")) {
        qWarning() << "NotebookLibrary: Failed to save thumbnail to" << cachePath;
        return;
    }
    
    // Emit signal for UI update
    emit thumbnailUpdated(bundlePath);
    
    // Check if cache cleanup is needed
    cleanupThumbnailCache();
}

void NotebookLibrary::invalidateThumbnail(const QString& bundlePath)
{
    // Find the notebook to get its documentId
    const NotebookInfo* nb = findNotebook(bundlePath);
    if (!nb || nb->documentId.isEmpty()) {
        return;
    }
    
    QString cachePath = m_thumbnailCachePath + "/" + nb->documentId + ".png";
    
    if (QFile::exists(cachePath)) {
        QFile::remove(cachePath);
        emit thumbnailUpdated(bundlePath);
    }
}

void NotebookLibrary::cleanupThumbnailCache()
{
    QDir cacheDir(m_thumbnailCachePath);
    if (!cacheDir.exists()) {
        return;
    }
    
    // Get all PNG files with their info
    QFileInfoList files = cacheDir.entryInfoList({"*.png"}, QDir::Files);
    
    // Calculate total size
    qint64 totalSize = 0;
    for (const auto& fileInfo : files) {
        totalSize += fileInfo.size();
    }
    
    // If under limit, no cleanup needed
    if (totalSize <= MAX_CACHE_SIZE_BYTES) {
        return;
    }
    
    // Sort by last modified time (oldest first for LRU eviction)
    std::sort(files.begin(), files.end(), 
        [](const QFileInfo& a, const QFileInfo& b) {
            return a.lastModified() < b.lastModified();
        });
    
    // Delete oldest files until under limit
    for (const auto& fileInfo : files) {
        if (totalSize <= MAX_CACHE_SIZE_BYTES) {
            break;
        }
        
        qint64 fileSize = fileInfo.size();
        if (QFile::remove(fileInfo.absoluteFilePath())) {
            totalSize -= fileSize;
            // CR-P.2: Removed qDebug for production code
        }
    }
}

// === Persistence ===

void NotebookLibrary::save()
{
    m_saveTimer.stop();
    writer().waitForDone();
    write(m_libraryFilePath, toData(m_notebooks, m_starredFolderOrder, m_recentFolders));
}

// 1.6.3 reads this file, too. What it doesn't know it leaves out when it writes: then marks
// other than the star are gone if they are only kept here, and the rest is read again.
QByteArray NotebookLibrary::toData(const QList<NotebookInfo>& notebooks, const QStringList& starredFolders,
                                   const QStringList& recentFolders)
{
    QJsonObject root;
    root["version"] = LIBRARY_VERSION;
    QJsonArray notebooksArray;
    for (const auto& nb : notebooks) {
        QJsonObject nbObj;
        nbObj["path"] = nb.bundlePath;
        nbObj["name"] = nb.name;
        nbObj["documentId"] = nb.documentId;
        nbObj["lastModified"] = nb.lastModified.toString(Qt::ISODateWithMs);
        nbObj["lastAccessed"] = nb.lastAccessed.toString(Qt::ISODate);
        nbObj["isStarred"] = nb.isStarred;
        nbObj["starredFolder"] = nb.starredFolder;
        nb.writeClassification(nbObj);
        nbObj["isPdfBased"] = nb.isPdfBased;
        nbObj["isEdgeless"] = nb.isEdgeless;
        nbObj["pdfFileName"] = nb.pdfFileName;
        NotebookFile::setMarks(nbObj, nb.marks);
        if (nb.marksHere) {
            nbObj["marksHere"] = true;
        }
        if (nb.pages > 0) {
            nbObj["pages"] = nb.pages;
        }
        if (!nb.pdfs.isEmpty()) {
            nbObj["pdfs"] = QJsonArray::fromStringList(nb.pdfs);
        }
        if (!nb.pdfHash.isEmpty()) {
            nbObj["pdfHash"] = nb.pdfHash;
        }
        nbObj["stamp"] = nb.stamp;
        notebooksArray.append(nbObj);
    }
    root["notebooks"] = notebooksArray;
    root["starredFolders"] = QJsonArray::fromStringList(starredFolders);
    root["recentFolders"] = QJsonArray::fromStringList(recentFolders);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

bool NotebookLibrary::write(const QString& path, const QByteArray& data)
{
    QSaveFile file(path);
    const bool written = file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
    if (!written) {
        qWarning() << "NotebookLibrary: Failed to save to" << path;
    }
    return written;
}

void NotebookLibrary::load()
{
    m_notebooks.clear();
    m_starredFolderOrder.clear();
    m_recentFolders.clear();
    
    QFile file(m_libraryFilePath);
    if (!file.exists()) {
        return; // No library file yet, start fresh
    }
    
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning() << "NotebookLibrary: Failed to open" << m_libraryFilePath;
        return;
    }
    
    QByteArray data = file.readAll();
    file.close();
    
    QJsonParseError parseError;
    QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        qWarning() << "NotebookLibrary: JSON parse error:" << parseError.errorString();
        return;
    }
    
    QJsonObject root = doc.object();
    
    // Check version for future compatibility
    int version = root["version"].toInt(1);
    if (version > LIBRARY_VERSION) {
        qWarning() << "NotebookLibrary: File version" << version 
                   << "is newer than supported version" << LIBRARY_VERSION;
    }
    
    // Load starred folders first (order matters)
    QJsonArray foldersArray = root["starredFolders"].toArray();
    for (const auto& folderVal : foldersArray) {
        m_starredFolderOrder.append(folderVal.toString());
    }
    
    // Load recent folders (L-008)
    QJsonArray recentFoldersArray = root["recentFolders"].toArray();
    for (const auto& folderVal : recentFoldersArray) {
        QString folder = folderVal.toString();
        // Only add if folder still exists
        if (m_starredFolderOrder.contains(folder)) {
            m_recentFolders.append(folder);
        }
    }
    
    // Load notebooks, validating that paths still exist
    QJsonArray notebooksArray = root["notebooks"].toArray();
    int staleCount = 0;
    
    for (const auto& nbVal : notebooksArray) {
        QJsonObject nbObj = nbVal.toObject();
        QString path = nbObj["path"].toString();
        
        // Validate path exists (is a directory with .snb_marker or the main file)
        QFileInfo pathInfo(path);
        if (!looksLater && (!pathInfo.exists() || !pathInfo.isDir())) {
            staleCount++;
            continue; // Skip stale entries
        }
        
        if (!looksLater && !QFileInfo::exists(path + "/.snb_marker") && !NotebookFile::exists(path)) {
            staleCount++;
            continue; // Not a valid .snb bundle
        }
        
        NotebookInfo nb;
        nb.bundlePath = path;
        nb.name = nbObj["name"].toString();
        nb.documentId = nbObj["documentId"].toString();
        nb.lastModified = QDateTime::fromString(nbObj["lastModified"].toString(), Qt::ISODate);
        nb.lastAccessed = QDateTime::fromString(nbObj["lastAccessed"].toString(), Qt::ISODate);
        nb.isStarred = nbObj["isStarred"].toBool();
        nb.starredFolder = nbObj["starredFolder"].toString();
        nb.readClassification(nbObj);
        nb.isPdfBased = nbObj["isPdfBased"].toBool();
        nb.isEdgeless = nbObj["isEdgeless"].toBool();
        nb.pdfFileName = nbObj["pdfFileName"].toString();
        nb.marks = NotebookFile::marksOf(nbObj);
        nb.marksHere = nbObj["marksHere"].toBool();
        nb.pages = nbObj["pages"].toInt();
        nb.pdfs = nbObj["pdfs"].toVariant().toStringList();
        nb.pdfHash = nbObj["pdfHash"].toString();
        nb.stamp = nbObj["stamp"].toString();
        putStarIntoMarks(nb);  // 1.x may have changed it
        
        m_notebooks.append(nb);
    }
    
    if (staleCount > 0) {
        #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "NotebookLibrary: Removed" << staleCount << "stale entries";
        #endif
        // Save to remove stale entries from disk
        scheduleSave();
    }
}

void NotebookLibrary::scheduleSave()
{
    // Restart the timer (debounce)
    m_saveTimer.start(SAVE_DEBOUNCE_MS);
}

void NotebookLibrary::markDirty()
{
    emit libraryChanged();
    scheduleSave();
}

// === Private Helpers ===

NotebookInfo* NotebookLibrary::findNotebook(const QString& bundlePath)
{
    for (int i = 0; i < m_notebooks.size(); ++i) {
        if (m_notebooks[i].bundlePath == bundlePath) {
            return &m_notebooks[i];
        }
    }
    return nullptr;
}

const NotebookInfo* NotebookLibrary::findNotebook(const QString& bundlePath) const
{
    for (const auto& nb : m_notebooks) {
        if (nb.bundlePath == bundlePath) {
            return &nb;
        }
    }
    return nullptr;
}


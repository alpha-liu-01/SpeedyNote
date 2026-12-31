// ============================================================================
// DocumentManager Implementation
// ============================================================================
// Part of the SpeedyNote document architecture (Phase 3.0.1)
// ============================================================================

#include "DocumentManager.h"
#include "../app/Settings.h"
#include "AutoSave.h"
#include "BundleSave.h"
#include "DeviceStore.h"
#include "NewId.h"
#include "StorageCare.h"
#include "NotebookFile.h"
#include "NotebookHistory.h"
#include "NotebookLock.h"
#include "Document.h"
#include "DocumentSession.h"
#include "NotebookLibrary.h"
#include "../library/NotesFolders.h"
#include "../library/PlaceNames.h"
#include "../sharing/NotebookImporter.h"

#include <utility>

#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QStandardPaths>
#include <QDateTime>
#include <QRegularExpression>
#include <QDebug>
#include <QtConcurrent>

#include <algorithm>

namespace {
constexpr int kWaitForSyncMs = 10 * 1000;
constexpr int kWaitToSaveMs = 2000;
}

// ============================================================================
// Constructor / Destructor
// ============================================================================

DocumentManager::DocumentManager(QObject* parent)
    : QObject(parent)
{
    m_autoSave = new AutoSave(this);
    m_copying.setMaxThreadCount(1);
    loadRecentFromSettings();
}

DocumentManager::~DocumentManager()
{
    while (!m_documents.isEmpty()) {
        remove(m_documents.last());
    }
    finishCopying();
    IndexWork::finish();
}

// ============================================================================
// Document Lifecycle
// ============================================================================

Document* DocumentManager::add(std::unique_ptr<Document> document, const QString& path)
{
    Document* const doc = document.get();
    const std::shared_ptr<DocumentSession> session = DocumentSession::open(std::move(document));
    connect(session.get(), &DocumentSession::changed, this, [this, doc] {
        holdsLock(doc);
        m_autoSave->changed(doc);
        emit documentModified(doc);
    });
    session->setSaver([this, doc] { return m_autoSave->saveSoon(doc); });
    m_documents.append(doc);
    m_sessions.insert(doc, session);
    setPath(doc, path);
    return doc;
}

void DocumentManager::setPath(Document* doc, const QString& path)
{
    m_documentPaths[doc] = path;
    // Nobody else writes to it as long as it is open here
    path.isEmpty() ? void(m_locks.remove(doc)) : void(m_locks[doc] = NotebookLock::take(path));
}

bool DocumentManager::holdsLock(Document* doc, int waitMs)
{
    const auto lock = m_locks.find(doc);
    if (lock != m_locks.end() && !*lock) {
        *lock = NotebookLock::take(documentPath(doc), waitMs);
        return *lock != nullptr;
    }
    return true;
}

Document* DocumentManager::createDocument(const QString& name)
{
    // Create a new document with default settings
    auto docPtr = Document::createNew(name.isEmpty() ? freeName(tr("Untitled")) : name);
    
    if (!docPtr) {
        qWarning() << "DocumentManager::createDocument: Failed to create document";
        return nullptr;
    }
    
    Document* doc = add(std::move(docPtr));  // it has no path yet
    m_fresh.insert(doc);
    
    emit documentCreated(doc);
    return doc;
}

Document* DocumentManager::createEdgelessDocument(const QString& name)
{
    // Create a new edgeless (infinite canvas) document
    auto docPtr = Document::createNew(
        name.isEmpty() ? freeName(tr("Untitled Canvas")) : name,
        Document::Mode::Edgeless
    );
    
    if (!docPtr) {
        qWarning() << "DocumentManager::createEdgelessDocument: Failed to create document";
        return nullptr;
    }
    
    Document* doc = add(std::move(docPtr));  // it has no path yet
    m_fresh.insert(doc);
    
    // Without a folder, tiles can't leave memory. Autosave gives it one soon enough.
    if (!AutoSave::isOn()) {
        m_onlyTemporary.insert(doc);
        doc->setTemporary(true);
        if (!doc->saveBundle(placeFor(doc))) {
            qWarning() << "DocumentManager: No folder for a new canvas, all of it stays in memory";
        }
    }
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "DocumentManager: Created edgeless document" << doc->name;
#endif
    
    emit documentCreated(doc);
    return doc;
}

Document* DocumentManager::loadDocument(const QString& path, QString* error)
{
    if (path.isEmpty()) {
        qWarning() << "DocumentManager::loadDocument: Empty path";
        return nullptr;
    }
    
    QFileInfo fileInfo(path);
    if (!fileInfo.exists()) {
        qWarning() << "DocumentManager::loadDocument: File does not exist:" << path;
        return nullptr;
    }
    
    QString suffix = fileInfo.suffix().toLower();
    
    // Handle PDF files - create document for PDF annotation
    if (suffix == "pdf") {
        auto docPtr = Document::createForPdf(fileInfo.baseName(), path);
        if (!docPtr) {
            qWarning() << "DocumentManager::loadDocument: Failed to load PDF:" << path;
            return nullptr;
        }
        
        Document* doc = add(std::move(docPtr));  // it has no path yet
        m_fresh.insert(doc);
        
        addToRecent(path);
        emit documentLoaded(doc);
        return doc;
    }
    
    // Handle .snbx packages - extract and load the contained notebook
    if (suffix == "snbx") {
        // Determine extraction destination
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
        // On Android/iOS, extract to app-private notebooks directory
        QString destDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/notebooks";
#else
        // On desktop, extract next to the .snbx file
        QString destDir = fileInfo.absolutePath();
#endif
        
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "DocumentManager: Importing .snbx package" << path << "to" << destDir;
#endif
        
        auto importResult = NotebookImporter::importPackage(path, destDir);
        if (!importResult.success) {
            qWarning() << "DocumentManager::loadDocument: Failed to import .snbx:" << importResult.errorMessage;
            if (error) *error = importResult.errorMessage;
            return nullptr;
        }
        
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "DocumentManager: Extracted to" << importResult.extractedSnbPath;
        if (!importResult.embeddedPdfPath.isEmpty()) {
            qDebug() << "DocumentManager: Embedded PDF at" << importResult.embeddedPdfPath;
        }
#endif
        
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
        // Clean up the source .snbx file from /imports/ directory
        // This prevents disk space leaks from accumulated imports
        // Note: Only do this on Android/iOS where we control the import copy location
        QString appDataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        QString importsDir = appDataDir + "/imports";
        if (path.startsWith(importsDir)) {
            QFile::remove(path);
#ifdef SPEEDYNOTE_DEBUG
            qDebug() << "DocumentManager: Cleaned up imported .snbx file:" << path;
#endif
        }
#endif
        
        // Recursively load the extracted .snb bundle
        // The dual-path system in Document::loadBundle() will resolve the PDF
        return loadDocument(importResult.extractedSnbPath, error);
    }
    
    // Handle .snb bundle directories - edgeless documents with O(1) tile loading
    if (suffix == "snb" || fileInfo.isDir()) {
        // `speedynote sync` may be merging it right now, which doesn't take long. If it
        // does, the notebook opens anyway: what is changed below it is noticed.
        const NotebookLock::Held lock = NotebookLock::take(path, kWaitForSyncMs);
        // Its first save may have been interrupted when only the list was missing
        BundleSave::finish(path);
        // After a crash, unsaved changes are kept, not what they replaced
        QDir(path + QLatin1Char('/') + QLatin1String(Document::kUnsavedFolder)).removeRecursively();
        if (!NotebookFile::exists(path)) {
            if (suffix == "snb") {
                qWarning() << "DocumentManager::loadDocument: Invalid bundle (no manifest):" << path;
                return nullptr;
            }
            // Not a bundle directory, fall through to other handlers
        } else {
            auto docPtr = Document::loadBundle(path, error);
            if (!docPtr) {
                qWarning() << "DocumentManager::loadDocument: Failed to load bundle:" << path;
                return nullptr;
            }
            
            Document* doc = add(std::move(docPtr), path);
            
            // It may have been renamed in a file manager, and have marks that only the list
            // knows. Both go into the notebook when it is saved for another reason.
            doc->name = PlaceNames::shown(doc->name, path);
            if (const NotebookInfo* known = NotebookLibrary::instance()->find(path); known && known->marksHere) {
                doc->marks = known->marks;
            }
            
            // Copies for 1.x are not among the user's notebooks
            if (doc->readOnly() != Document::ReadOnly::OldCopy) {
                addToRecent(path);
                NotebookLibrary::instance()->addToRecent(path);
            }
            
            emit documentLoaded(doc);
            return doc;
        }
    }
    
    qWarning() << "DocumentManager::loadDocument: Unsupported file format:" << suffix;
    return nullptr;
}

bool DocumentManager::saveDocument(Document* doc)
{
    if (!doc) {
        qWarning() << "DocumentManager::saveDocument: Null document";
        return false;
    }
    
    QString path = documentPath(doc);
    if (path.isEmpty()) {
        qWarning() << "DocumentManager::saveDocument: Document has no path, use saveDocumentAs";
        return false;
    }
    
    return doSave(doc, path);
}

bool DocumentManager::saveInPlace(Document* doc)
{
    if (doc && m_newPlace && isOnlyTemporary(doc)) {
        // It had a folder only for its tiles
        const QString folder = newFolder();
        return doSave(doc, folder.isEmpty() ? placeFor(doc) : PlaceNames::freePath(folder, doc->name));
    }
    return doc && doSave(doc, placeFor(doc));
}

bool DocumentManager::saveDocumentAs(Document* doc, const QString& path)
{
    if (!doc) {
        qWarning() << "DocumentManager::saveDocumentAs: Null document";
        return false;
    }
    
    if (path.isEmpty()) {
        qWarning() << "DocumentManager::saveDocumentAs: Empty path";
        return false;
    }
    
    if (doSave(doc, path)) {
        setPath(doc, path);
        return true;
    }
    
    return false;
}

void DocumentManager::closeDocument(Document* doc)
{
    if (!doc) {
        return;
    }
    
    qsizetype index = m_documents.indexOf(doc);
    if (index < 0) {
        qWarning() << "DocumentManager::closeDocument: Document not found";
        return;
    }
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "DocumentManager::closeDocument: Closing document" << doc 
             << "remaining=" << (m_documents.size() - 1);
#endif
    
    // Emit signal before deletion so receivers can clean up
    // Phase P.2.8: the window should connect to this signal to save thumbnail
    // via NotebookLibrary::instance()->saveThumbnail(path, thumbnail)
    emit documentClosed(doc);
    
    remove(doc);
}

void DocumentManager::remove(Document* doc)
{
    m_autoSave->forget(doc);
    doc->finishSaving();
    const QString path = documentPath(doc);
    const QString id = doc->id;
    // One that never was saved, or in which nothing is, needs no place
    const bool leavesNothing = (isInUnnamedFolder(path) || (m_fresh.contains(doc) && !path.isEmpty()))
        && ((m_discarded.contains(doc) && isOnlyTemporary(doc)) || doc->isBlank() || !NotebookFile::exists(path));
    
    // Model-based cleanup is safe only when it matches persisted JSON. If the
    // user discarded edits, leave the existing bundle untouched.
    if (leavesNothing) {
        doc->setTemporary(true);  // nothing is to be kept about it
    } else {
        doc->saveView();
        if (!hasUnsavedChanges(doc)) {
            doc->cleanUpInBackground();
            if (m_inLibrary.contains(doc)) {
                NotebookLibrary::instance()->addToRecent(path);  // when it was changed
            }
        }
    }
    
    m_documents.removeOne(doc);
    m_documentPaths.remove(doc);
    m_inLibrary.remove(doc);
    m_discarded.remove(doc);
    m_onlyTemporary.remove(doc);
    m_fresh.remove(doc);
    m_sessions.take(doc)->close();
    m_locks.remove(doc);
    if (leavesNothing) {
        removeFolder(id, path);
    }
}

void DocumentManager::discardChanges(Document* doc)
{
    doc->discardUnsaved();
    m_discarded.insert(doc);
}

// ============================================================================
// Document Access
// ============================================================================

Document* DocumentManager::documentAt(int index) const
{
    if (index < 0 || index >= m_documents.size()) {
        return nullptr;
    }
    return m_documents.at(index);
}

int DocumentManager::documentCount() const
{
    return static_cast<int>(m_documents.size());
}

int DocumentManager::indexOf(Document* doc) const
{
    return static_cast<int>(m_documents.indexOf(doc));
}

// ============================================================================
// Document State
// ============================================================================

bool DocumentManager::hasUnsavedChanges(Document* doc) const
{
    if (!doc) {
        return false;
    }
    return doc->modified;
}

QString DocumentManager::documentPath(Document* doc) const
{
    if (!doc) {
        return QString();
    }
    return m_documentPaths.value(doc);
}

void DocumentManager::setDocumentPath(Document* doc, const QString& path)
{
    if (!doc || !m_documents.contains(doc)) {
        return;
    }
    
    QString oldPath = m_documentPaths.value(doc);
    if (oldPath != path) {
        setPath(doc, path);
        
        // Also update the document's internal bundle path if it's a .snb bundle
        if (path.endsWith(".snb", Qt::CaseInsensitive) || QFileInfo(path).isDir()) {
            doc->setBundlePath(path);
        }
    }
}

// ============================================================================
// Recent Documents
// ============================================================================

QStringList DocumentManager::recentDocuments() const
{
    return m_recentPaths;
}

void DocumentManager::addToRecent(const QString& path)
{
    if (path.isEmpty()) {
        return;
    }
    
    // Remove existing entry (if any) to move it to front
    m_recentPaths.removeAll(path);
    
    // Add to front
    m_recentPaths.prepend(path);
    
    // Trim to max size
    while (m_recentPaths.size() > MAX_RECENT) {
        m_recentPaths.removeLast();
    }
    
    saveRecentToSettings();
    emit recentDocumentsChanged();
}

void DocumentManager::clearRecentDocuments()
{
    if (m_recentPaths.isEmpty()) {
        return;
    }
    
    m_recentPaths.clear();
    saveRecentToSettings();
    emit recentDocumentsChanged();
}

void DocumentManager::removeFromRecent(const QString& path)
{
    if (m_recentPaths.removeAll(path) > 0) {
        saveRecentToSettings();
        emit recentDocumentsChanged();
    }
}

// ============================================================================
// Private Methods
// ============================================================================

void DocumentManager::loadRecentFromSettings()
{
    m_recentPaths = Settings::get(Option::recentDocuments);
    
    // Validate paths - remove non-existent files
    QStringList validPaths;
    for (const QString& path : m_recentPaths) {
        if (QFileInfo::exists(path)) {
            validPaths.append(path);
        }
    }
    
    if (validPaths.size() != m_recentPaths.size()) {
        m_recentPaths = validPaths;
        saveRecentToSettings();
    }
}

void DocumentManager::saveRecentToSettings()
{
    Settings::set(Option::recentDocuments, m_recentPaths);
}

bool DocumentManager::doSave(Document* doc, const QString& path)
{
    if (!doc || path.isEmpty()) {
        return false;
    }
    
    // ========== UNIFIED BUNDLE FORMAT (.snb) - Phase O1.7.6 ==========
    // ALL documents (paged and edgeless) now use the bundle format.
    // This enables:
    // - Lazy loading for paged mode (pages loaded on demand)
    // - Asset folder for images/objects
    // - Consistent O(1) save/load for large documents
    
    QString bundlePath = path;
    // Ensure .snb extension
    if (!bundlePath.endsWith(".snb", Qt::CaseInsensitive)) {
        bundlePath += ".snb";
    }
    
    // Saved elsewhere while the original stays: that makes two notebooks. (One that
    // gets its name moves there, and so does nothing else.)
    doc->finishSaving();
    const QString oldId = doc->id;
    const QString oldPath = doc->bundlePath();
    const bool getsName = isInUnnamedFolder(oldPath);
    const bool samePlace = QDir::cleanPath(oldPath) == QDir::cleanPath(bundlePath);
    m_saveCancelled = false;
    if (samePlace && doc->isOldFormat()) {
        if (!hasUnsavedChanges(doc)) {
            return true;  // that is no reason to upgrade it
        }
        if (!prepareUpgrade(doc)) {
            m_saveCancelled = true;
            return false;
        }
    }
    const bool upgrading = samePlace && doc->isOldFormat();
    if (samePlace) {
        holdsLock(doc, kWaitToSaveMs);  // without it, saving is still better than not
    }
    const bool wasTemporary = isOnlyTemporary(doc);
    doc->setTemporary(false);
    if (getsName && !samePlace) {
        IndexWork::stop(oldPath);
        // Its history moves along. That knows what changes at one place, not that the
        // new one starts with something else.
        if (!wasTemporary && hasUnsavedChanges(doc) && !doc->saveBundle(oldPath)) {
            NotebookHistory(oldId, oldPath).clear();
        }
        DeviceStore::moved(oldId, oldPath, bundlePath);
    } else if (!oldPath.isEmpty() && QFileInfo::exists(oldPath)
        && !samePlace) {
        doc->id = NewId::make();
    }
    
    if (!doc->saveBundle(bundlePath)) {
        qWarning() << "DocumentManager::doSave: Failed to save bundle:" << bundlePath;
        doc->id = oldId;
        if (getsName && !samePlace) {
            DeviceStore::moved(oldId, bundlePath, oldPath);
        }
        doc->setTemporary(wasTemporary);
        return false;
    }
    
    // Update state
    m_onlyTemporary.remove(doc);
    setPath(doc, bundlePath);
    m_autoSave->saved(doc);
    addToRecent(bundlePath);
    
    // Phase P.2.8: Update NotebookLibrary for launcher
    if (getsName && !samePlace) {
        NotebookLibrary::instance()->updateBundlePath(oldPath, bundlePath);
        removeUnnamed(QString(), oldPath);
    }
    NotebookLibrary::instance()->addToRecent(bundlePath);
    m_inLibrary.insert(doc);
    if (m_newPlace && isFresh(doc)) {
        copyPdfOf(doc);
    }
    
    emit documentSaved(doc);
    if (upgrading) {
        emit notebookUpgraded(doc);
    }
    return true;
}

bool DocumentManager::prepareUpgrade(Document* doc)
{
    if (!doc->needsOldCopy() || !m_upgradeHandler) {
        return true;  // or saveBundle() makes the copy
    }
    const bool before = std::exchange(m_askingAboutUpgrade, true);
    m_heldByHandler = false;
    const bool goOn = m_upgradeHandler(doc);
    m_askingAboutUpgrade = m_heldByHandler || before;
    return goOn;
}

bool DocumentManager::finalizeSources(Document* doc)
{
    if (!doc || doc->bundlePath().isEmpty() || doc->isReadOnly()
        || (doc->isOldFormat() && !hasUnsavedChanges(doc)) || !doc->needsMaterialization()) {
        return true;
    }
    if (!prepareUpgrade(doc)) {
        return false;
    }
    return doc->saveBundle(doc->bundlePath(), /*finalize=*/true);
}

// ============================================================================
// Notebooks without a name
// ============================================================================

QString DocumentManager::unnamedFolder()
{
#ifdef SPEEDYNOTE_DEBUG
    // Unnamed notebooks belong with the isolated library when running save and restore tests.
    if (!NotebookLibrary::testFolder.isEmpty()) {
        return NotebookLibrary::testFolder + QStringLiteral("/unnamed notebooks");
    }
#endif
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/unnamed notebooks");
}

bool DocumentManager::isInUnnamedFolder(const QString& bundlePath)
{
    return !bundlePath.isEmpty()
        && QDir::cleanPath(QFileInfo(bundlePath).absolutePath()) == QDir::cleanPath(unnamedFolder());
}

bool DocumentManager::isUnnamed(Document* doc) const
{
    const QString path = documentPath(doc);
    return doc && (path.isEmpty() || isInUnnamedFolder(path));
}

QString DocumentManager::freeName(const QString& name) const
{
    const QString folder = m_newPlace ? newFolder() : QString();
    const auto isUsed = [&](const QString& candidate) {
        if (!folder.isEmpty() && !PlaceNames::existing(folder, PlaceNames::toFile(candidate) + QStringLiteral(".snb")).isEmpty()) {
            return true;
        }
        return QFileInfo::exists(unnamedFolder() + QLatin1Char('/') + candidate + QStringLiteral(".snb"))
            || std::any_of(m_documents.cbegin(), m_documents.cend(),
                           [&](const Document* doc) { return doc->name == candidate; });
    };
    QString candidate = name;
    for (int i = 2; isUsed(candidate); ++i) {
        candidate = QStringLiteral("%1 %2").arg(name).arg(i);
    }
    return candidate;
}

QString DocumentManager::placeFor(Document* doc)
{
    if (const QString path = documentPath(doc); !path.isEmpty()) {
        return path;
    }
    if (const QString folder = m_newPlace && !isOnlyTemporary(doc) ? newFolder() : QString(); !folder.isEmpty()) {
        const QString name = !PlaceNames::toFile(doc->name).isEmpty() ? doc->name
            : doc->isEdgeless() ? tr("Untitled Canvas") : tr("Untitled");
        const QString path = PlaceNames::freePath(folder, name, QStringLiteral(".snb"), m_documentPaths.values());
        doc->name = PlaceNames::shown(name, path);
        setPath(doc, path);
        return path;
    }
    QString name = doc->name;
    // Not allowed in file names on one platform or another
    static const QRegularExpression notAllowed(QStringLiteral(R"([/\\:*?"<>|\x00-\x1f])"));
    name = name.replace(notAllowed, QStringLiteral("_")).trimmed().left(100);
    while (name.startsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char('.'))) {
        name = name.startsWith(QLatin1Char('.')) ? name.mid(1) : name.chopped(1);
    }
    if (name.isEmpty()) {
        name = doc->isEdgeless() ? tr("Untitled Canvas") : tr("Untitled");
    }
    QString path = unnamedFolder() + QLatin1Char('/') + name + QStringLiteral(".snb");
    const QList<QString> taken = m_documentPaths.values();
    for (int i = 2; QFileInfo::exists(path) || taken.contains(path); ++i) {
        path = unnamedFolder() + QStringLiteral("/%1 %2.snb").arg(name).arg(i);
    }
    setPath(doc, path);
    return path;
}

QString DocumentManager::unnamedNotebookOf(const QString& pdfPath)
{
    const QFileInfo pdf(pdfPath);
    QString found;
    QDateTime foundTime;
    const QList<NotebookInfo> notebooks = NotebookLibrary::instance()->recentNotebooks();
    for (const NotebookInfo& notebook : notebooks) {
        if (notebook.pdfFileName != pdf.fileName() || !isInUnnamedFolder(notebook.bundlePath)
            || !NotebookFile::exists(notebook.bundlePath)
            || (!found.isEmpty() && notebook.lastModified < foundTime)) {
            continue;
        }
        const QJsonObject paths = DeviceStore::view(notebook.documentId, notebook.bundlePath)
                                      .value(QStringLiteral("pdf_paths")).toObject();
        if (std::any_of(paths.begin(), paths.end(), [&](const QJsonValue& path) {
                return QFileInfo(path.toString()) == pdf;
            })) {
            found = notebook.bundlePath;
            foundTime = notebook.lastModified;
        }
    }
    return found;
}

// ============================================================================
// New notebooks in a folder of the user's
// ============================================================================

QString DocumentManager::newFolder() const
{
    const QString folder = m_newPlace ? m_newPlace() : QString();
    // A folder that has gone (a USB stick) isn't made again under the same name
    return !folder.isEmpty() && (folder == NotesFolders::usual() ? QDir().mkpath(folder) : QFileInfo(folder).isDir())
            && QFileInfo(folder).isWritable()
        ? folder : QString();
}

void DocumentManager::setName(Document* doc, const QString& name)
{
    m_fresh.remove(doc);
    if (doc->name != name) {
        doc->name = name;
        if (!doc->isOldFormat() || hasUnsavedChanges(doc)) {
            doc->markModified();
        }
    }
}

QString DocumentManager::notebookOf(const QString& pdfPath)
{
    const QString pdf = QDir::cleanPath(QFileInfo(pdfPath).absoluteFilePath());
    const QString hash = Document::computePdfHash(pdf);
    const NotebookInfo* found = nullptr;
    const QList<NotebookInfo>& notebooks = NotebookLibrary::instance()->all();
    for (const NotebookInfo& notebook : notebooks) {
        if (notebook.isPdfBased && !notebook.away
            && (notebook.pdfs.contains(pdf) || (!hash.isEmpty() && notebook.pdfHash == hash))
            && (!found || notebook.when() > found->when()) && NotebookFile::exists(notebook.bundlePath)) {
            found = &notebook;
        }
    }
    return found ? found->bundlePath : QString();
}

bool DocumentManager::aboutToMove(Document* doc)
{
    doc->finishSaving();
    if (hasUnsavedChanges(doc) && !doc->isReadOnly() && !saveInPlace(doc)) {
        return false;
    }
    doc->closePdfs();
    return true;
}

bool DocumentManager::moved(Document* doc, const QString& to, const QHash<QString, QString>& pdfs)
{
    // It would be saved over that one
    if (const QString there = Document::peekBundleId(to); !there.isEmpty() && there != doc->id) {
        qWarning() << "DocumentManager: another notebook is at" << to;
        return false;
    }
    m_recentPaths.removeAll(documentPath(doc));
    addToRecent(to);
    setPath(doc, to);
    doc->setBundlePath(to);
    doc->pdfsMoved(pdfs);
    emit documentSaved(doc);  // it is somewhere else, for everybody who cares
    return true;
}

/// A PDF in Downloads is gone as soon as somebody tidies up there, and sync only takes what is
/// in the folder. So a new notebook gets its own copy (#381).
void DocumentManager::copyPdfOf(Document* doc)
{
    const QString pdf = QDir::cleanPath(doc->pdfPath());
    const QString bundle = documentPath(doc);
    if (doc->pdfPath().isEmpty() || !QFileInfo(pdf).isFile() || !NotesFolders::rootOf(pdf).isEmpty()
        || NotesFolders::rootOf(bundle).isEmpty() || m_beingCopied.contains(bundle)) {
        return;
    }
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return;  // the picker has made one already
#else
    const auto isIn = [&pdf](const QString& folder) { return !folder.isEmpty() && NotesFolders::isInside(pdf, folder); };
    const bool passing = isIn(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation))
        || isIn(QDir::tempPath()) || isIn(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
        || isIn(QStringLiteral("/tmp")) || isIn(QStringLiteral("/run/user"));  // what a sandbox is lent
    if (!passing && !Settings::get(Option::copyPdfs)) {
        return;
    }
    m_beingCopied.append(bundle);
    m_copying.start([this, id = doc->id, bundle, pdf] {
        const QFileInfo file(pdf);
        const QString folder = QFileInfo(bundle).path();
        const QString suffix = QLatin1Char('.') + file.suffix();
        const QString part = folder + QStringLiteral("/.") + PlaceNames::toFile(file.completeBaseName()) + suffix + QStringLiteral(".part");
        QString copy;
        if (BundleSave::copyFile(pdf, part)) {
            copy = PlaceNames::freePath(folder, file.completeBaseName(), suffix);
            if (!QFile::rename(part, copy)) {
                QFile::remove(part);
                copy.clear();
            }
        }
        QMetaObject::invokeMethod(this, [=, this] { pdfCopied(id, bundle, pdf, copy); }, Qt::QueuedConnection);
    });
#endif
}

void DocumentManager::pdfCopied(const QString& notebookId, const QString& bundlePath, const QString& from, const QString& to)
{
    m_beingCopied.removeAll(bundlePath);
    if (to.isEmpty()) {
        qWarning() << "DocumentManager: no copy of" << from << "next to" << bundlePath;
        return;
    }
    const auto open = std::find_if(m_documents.cbegin(), m_documents.cend(), [&](const Document* doc) { return doc->id == notebookId; });
    if (open != m_documents.cend()) {
        (*open)->closePdfs();
        (*open)->pdfsMoved({{from, to}});
        (*open)->noteCopiedPdf(to);
        return;
    }
    // It was closed meanwhile, or even moved
    const NotebookLibrary& library = *NotebookLibrary::instance();
    const auto known = std::find_if(library.all().cbegin(), library.all().cend(), [&](const NotebookInfo& book) { return book.documentId == notebookId; });
    const QString place = known != library.all().cend() ? known->bundlePath : bundlePath;
    if (!NotebookFile::exists(place)) {
        QFile::remove(to);  // nothing was written on it
        return;
    }
    QJsonObject view = DeviceStore::view(notebookId, place);
    QJsonObject paths = view.value(QStringLiteral("pdf_paths")).toObject();
    QHash<QString, QString> places;
    QJsonArray copied = view.value(QStringLiteral("copied_pdfs")).toArray();
    for (auto it = paths.begin(); it != paths.end(); ++it) {
        if (QDir::cleanPath(it.value().toString()) == from) {
            it.value() = to;
            places.insert(it.key(), to);
            copied.append(it.key());
        }
    }
    view[QStringLiteral("pdf_paths")] = paths;
    view[QStringLiteral("copied_pdfs")] = copied;
    DeviceStore::saveView(notebookId, place, view);
    Document::setPdfPlaces(place, places);
}

QStringList DocumentManager::copiedPdfs(const QString& notebookId, const QString& bundlePath)
{
    const QJsonObject view = DeviceStore::view(notebookId, bundlePath);
    const QJsonObject paths = view.value(QStringLiteral("pdf_paths")).toObject();
    QStringList pdfs;
    for (const auto& id : view.value(QStringLiteral("copied_pdfs")).toArray()) {
        const QString pdf = QDir::cleanPath(paths.value(id.toString()).toString());
        if (QFileInfo(pdf).isFile() && QFileInfo(pdf).path() == QFileInfo(bundlePath).path()) {
            pdfs += pdf;
        }
    }
    return pdfs;
}

void DocumentManager::finishCopying()
{
    if (!m_beingCopied.isEmpty()) {
        m_copying.waitForDone();
        QCoreApplication::sendPostedEvents(this, QEvent::MetaCall);
    }
}

void DocumentManager::removeUnnamed(const QString& notebookId, const QString& bundlePath)
{
    if (isInUnnamedFolder(bundlePath)) {
        removeFolder(notebookId, bundlePath);
    }
}

void DocumentManager::removeFolder(const QString& notebookId, const QString& bundlePath)
{
    IndexWork::stop(bundlePath);
    if (!notebookId.isEmpty()) {
        NotebookLibrary* library = NotebookLibrary::instance();
        library->invalidateThumbnail(bundlePath);
        library->removeFromRecent(bundlePath);
        DeviceStore::remove(notebookId, bundlePath);
    }
    if (QFileInfo::exists(bundlePath) && !QDir(bundlePath).removeRecursively()) {
        qWarning() << "DocumentManager: Cannot delete" << bundlePath;
    }
}

void DocumentManager::recoverLeftovers()
{
    const QStringList leftovers = StorageCare::leftovers(
        QStandardPaths::writableLocation(QStandardPaths::TempLocation), QDateTime::currentDateTime().addDays(-1));
    for (const QString& path : leftovers) {
        BundleSave::finish(path);
        if (!QDir().mkpath(unnamedFolder())
            || !BundleSave::moveFolder(path, unnamedFolder() + QLatin1Char('/') + QFileInfo(path).fileName())) {
            qWarning() << "DocumentManager: Cannot recover" << path;
        }
    }
}

void DocumentManager::findUnnamed()
{
    NotebookLibrary* library = NotebookLibrary::instance();
    QSet<QString> known;
    const QList<NotebookInfo> notebooks = library->recentNotebooks();
    for (const NotebookInfo& notebook : notebooks) {
        known.insert(QDir::cleanPath(notebook.bundlePath));
    }
    const QFileInfoList folders = QDir(unnamedFolder()).entryInfoList({QStringLiteral("*.snb")}, QDir::Dirs);
    for (const QFileInfo& folder : folders) {
        const QString path = folder.absoluteFilePath();
        BundleSave::finish(path);
        if (!NotebookFile::exists(path)) {
            removeUnnamed(QString(), path);  // the first save didn't get far enough to count
        } else if (!known.contains(QDir::cleanPath(path))) {
            library->addToRecent(path);
        }
    }
}

// ============================================================================
// Saving without being asked
// ============================================================================

bool DocumentManager::showsUnsaved(Document* doc) const
{
    return (hasUnsavedChanges(doc) || doc->isSaving())  // that may fail again
        && (!AutoSave::isOn() || m_autoSave->problem(doc) != Document::SaveProblem::None);
}

void DocumentManager::noteAutoSaved(Document* doc, bool upgraded)
{
    m_onlyTemporary.remove(doc);
    // The launcher is told once. Later saves only change the time, which it gets when
    // the notebook is closed.
    if (!m_inLibrary.contains(doc)) {
        m_inLibrary.insert(doc);
        NotebookLibrary::instance()->addToRecent(documentPath(doc));
        if (m_newPlace && isFresh(doc)) {
            copyPdfOf(doc);
        }
    }
    emit documentAutoSaved(doc);
    if (upgraded) {
        emit notebookUpgraded(doc);
    }
}

void DocumentManager::saveAllSoon()
{
    for (Document* doc : std::as_const(m_documents)) {
        m_autoSave->saveNow(doc);
    }
}

int DocumentManager::saveAll()
{
    int savedCount = 0;
    for (Document* doc : std::as_const(m_documents)) {
        doc->finishSaving();
        if (!hasUnsavedChanges(doc) || doc->isReadOnly()) {
            continue;
        }
        // The app may be closed at any moment from now on, and a copy for 1.x takes
        // time. If there is no space for one, this is all: the user is asked the
        // next time they save.
        const bool upgrading = doc->isOldFormat();
        if (upgrading) {
            doc->saveWithoutUpgrade();
            if (m_askingAboutUpgrade) {
                continue;  // the copy is being made right now
            }
        }
        if (m_newPlace && isOnlyTemporary(doc)) {
            savedCount += saveInPlace(doc) ? 1 : 0;
            continue;
        }
        doc->setTemporary(false);
        if (!doc->saveBundle(placeFor(doc))) {
            doc->setTemporary(isOnlyTemporary(doc));
            qWarning() << "DocumentManager: Failed to save" << documentPath(doc);
            continue;
        }
        m_autoSave->saved(doc);
        m_inLibrary.remove(doc);
        noteAutoSaved(doc, upgrading);
        ++savedCount;
    }
    
    // Flush NotebookLibrary to disk immediately
    // Critical: without this, the library changes won't persist if app is killed
    // Always save, even if savedCount is 0, to flush any pending library changes
    // (e.g., documents opened during the session)
    NotebookLibrary::instance()->save();
    
    return savedCount;
}

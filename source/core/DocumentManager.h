#pragma once

// ============================================================================
// DocumentManager - Centralized document lifecycle management
// ============================================================================
// Part of the SpeedyNote document architecture (Phase 3.0.1)
//
// DocumentManager is responsible for:
// - Creating new Documents
// - Loading Documents from files (.snb bundles and .pdf)
// - Saving Documents to files (.snb bundles)
// - Tracking which Documents have unsaved changes
// - Managing recent documents list
//
// DocumentManager holds the DocumentSession of every open document. When a document
// is closed, it is deleted; views only refer to it.
// ============================================================================

#include <QHash>
#include <QObject>
#include <QVector>
#include <QMap>
#include <QSet>
#include <QStringList>
#include <QThreadPool>

#include <functional>
#include <memory>

class AutoSave;
class Document;
class DocumentSession;
class NotebookLock;

/**
 * @brief Centralized manager for Document lifecycle.
 * 
 * DocumentManager owns all Document instances and handles file I/O.
 * It provides signals for UI updates when documents are created, loaded, 
 * saved, closed, or modified.
 */
class DocumentManager : public QObject {
    Q_OBJECT

public:
    explicit DocumentManager(QObject* parent = nullptr);
    ~DocumentManager() override;

    // =========================================================================
    // Document Lifecycle
    // =========================================================================

    /**
     * @brief Create a new blank document.
     * @param name Optional name for the document (default: "Untitled").
     * @return Pointer to the newly created document.
     * 
     * The document is owned by DocumentManager.
     * Creates a document with one blank page.
     * Emits documentCreated() signal.
     */
    Document* createDocument(const QString& name = QString());
    
    /**
     * @brief Create a new edgeless (infinite canvas) document.
     * @param name Optional name for the document (default: tr("Untitled Canvas")).
     * @return Pointer to the newly created document.
     * 
     * The document is owned by DocumentManager.
     * Creates an edgeless document with no tiles (tiles created on-demand).
     * Emits documentCreated() signal.
     */
    Document* createEdgelessDocument(const QString& name = QString());

    // =========================================================================
    // Notebooks without a name
    // =========================================================================

    /**
     * @brief Whether the user hasn't given it a name and a place yet.
     *
     * Such a notebook gets a folder in unnamedFolder() with its first save, and is in
     * the launcher like any other. Saving it by hand asks for the name and moves it.
     */
    bool isUnnamed(Document* doc) const;
    /// It has a folder only because the tiles of a canvas need one, without autosave.
    /// It goes away with the document unless that is saved.
    bool isOnlyTemporary(Document* doc) const { return m_onlyTemporary.contains(doc); }
    /// In the app's data. On tablets, the user can't get at it other than with the app.
    static QString unnamedFolder();
    static bool isInUnnamedFolder(const QString& bundlePath);
    /// After a crash, there may be some that the launcher doesn't know. To be called
    /// when the app starts. Also removes what is left of ones that never were saved.
    static void findUnnamed();
    /// Up to 2.0.0-alpha1, unnamed notebooks were in the temporary folder of the system,
    /// where nobody finds them after a crash. Moves them to unnamedFolder(). Before
    /// findUnnamed().
    static void recoverLeftovers();
    /// The last one that was started by opening this PDF. Empty if there is none.
    static QString unnamedNotebookOf(const QString& pdfPath);
    /// Where the notebook is saved. A new one gets a folder now.
    QString placeFor(Document* doc);

    // =========================================================================
    // New notebooks in a folder of the user's (the new UI)
    // =========================================================================

    /**
     * @brief New notebooks go to the folder that @p folder names, with their first change.
     *
     * Then none are unnamed: "Untitled 2" is a name like any other. If that folder can't be
     * written to, unnamedFolder() takes them. One with nothing in it leaves no folder.
     */
    void setNewPlace(std::function<QString()> folder) { m_newPlace = std::move(folder); }
    /// Made since the app was started, and the user hasn't given it a name.
    bool isFresh(const Document* doc) const { return m_fresh.contains(doc); }
    /// The user has given it a name. If it has no folder yet, that gets it, too.
    void setName(Document* doc, const QString& name);
    /// The notebook that was made for this PDF, or for a copy of it. The one opened last;
    /// empty if there is none.
    static QString notebookOf(const QString& pdfPath);
    /**
     * @brief The folder of an open notebook was moved, with these PDFs (from, to).
     *
     * Call aboutToMove() before that: it is saved then, or that returns false, and none of
     * its files is open. moved() is false, and changes nothing, if another notebook is there.
     */
    bool aboutToMove(Document* doc);
    bool moved(Document* doc, const QString& to, const QHash<QString, QString>& pdfs);
    /// Next to the notebook, and put there by the app, not by the user. Any thread.
    static QStringList copiedPdfs(const QString& notebookId, const QString& bundlePath);
    /// The PDFs of new notebooks are copied next to them in the background. Waits for it.
    void finishCopying();

    // =========================================================================
    // Saving without being asked
    // =========================================================================

    AutoSave* autoSave() const { return m_autoSave; }
    /// Whether the user should know that there is something unsaved: not if it is
    /// saved in a moment anyway.
    bool showsUnsaved(Document* doc) const;

    /**
     * @brief Saves all modified documents and waits for it.
     * @return Number of documents saved.
     *
     * For when the app may be ended without another word: on Android and iOS as soon
     * as it goes to the background. Asks nothing.
     */
    int saveAll();
    /// The same in the background, for when the user turns to something else.
    void saveAllSoon();

    /// Like saveDocument(), but a new notebook gets a folder rather than an error.
    bool saveInPlace(Document* doc);
    /// It is about to be closed, and goes back to how it was when it was saved last.
    void discardChanges(Document* doc);
    /// Whether nobody else writes to it now. If `speedynote sync` had it when it was
    /// opened, this is where it is taken as soon as that is done.
    bool holdsLock(Document* doc, int waitMs = 0);
    /// What is in memory isn't what is saved.
    bool isDiscarded(Document* doc) const { return m_discarded.contains(doc); }

    /**
     * @brief Load a document from a file.
     * @param path Path to the file (.snb bundle or .pdf).
     * @param error Gets a text for the user, if there is more to say than that it failed.
     * @return Pointer to the loaded document, or nullptr on failure.
     * 
     * The document is owned by DocumentManager.
     * Emits documentLoaded() signal on success.
     * Adds the path to recent documents on success.
     */
    Document* loadDocument(const QString& path, QString* error = nullptr);

    /**
     * @brief Save a document to its current path.
     * @param doc Document to save.
     * @return True on success, false on failure.
     * 
     * If the document has no path, returns false (use saveDocumentAs).
     * Emits documentSaved() signal on success.
     */
    bool saveDocument(Document* doc);

    /**
     * @brief Makes the copy for 1.x before a notebook is upgraded, with the user looking on.
     *
     * Calls Document::makeOldCopy() and asks what to do if that fails. Returns false
     * if the notebook is not to be saved now. Without a handler, saving makes the
     * copy itself, and fails without one.
     */
    void setUpgradeHandler(std::function<bool(Document*)> handler) { m_upgradeHandler = std::move(handler); }
    /// Nothing is saved by itself while the handler, which may have returned already, is at it.
    void holdSaving(bool on) { m_askingAboutUpgrade = m_heldByHandler = on; }
    /// Whether the last save was called off by the user, who needs no error message.
    bool wasSaveCancelled() const { return m_saveCancelled; }

    /**
     * @brief Puts the pages of other PDFs into the notebook (Document::saveBundle with
     * finalize), when closing or exporting it.
     * @return False if that was necessary, but failed.
     *
     * Leaves notebooks alone that can't be changed, or are only being read and
     * would be upgraded by it. NotebookExporter takes care of those itself.
     */
    bool finalizeSources(Document* doc);

    /**
     * @brief Save a document to a new path.
     * @param doc Document to save.
     * @param path Path to save to.
     * @return True on success, false on failure.
     * 
     * Updates the document's path on success.
     * Emits documentSaved() signal on success.
     * Adds the path to recent documents on success.
     */
    bool saveDocumentAs(Document* doc, const QString& path);

    /**
     * @brief Close a document and release its resources.
     * @param doc Document to close.
     * 
     * The document is deleted. Any pointers to it become invalid.
     * Emits documentClosed() signal before deletion.
     */
    void closeDocument(Document* doc);

    // =========================================================================
    // Document Access
    // =========================================================================

    /**
     * @brief Get a document by index.
     * @param index 0-based index.
     * @return Pointer to the document, or nullptr if index is out of range.
     */
    Document* documentAt(int index) const;

    /**
     * @brief Get the number of open documents.
     */
    int documentCount() const;

    /**
     * @brief Get the index of a document.
     * @param doc Document to find.
     * @return Index, or -1 if not found.
     */
    int indexOf(Document* doc) const;

    // =========================================================================
    // Document State
    // =========================================================================

    /**
     * @brief Check if a document has unsaved changes.
     * @param doc Document to check.
     * @return True if the document has been modified since last save.
     */
    bool hasUnsavedChanges(Document* doc) const;

    /**
     * @brief Get the file path of a document.
     * @param doc Document to check.
     * @return File path, or empty string if document is new (never saved).
     */
    QString documentPath(Document* doc) const;

    /**
     * @brief Update the file path of a document.
     * @param doc Document to update.
     * @param path New file path.
     * 
     * Use this when a document has been renamed externally (e.g., in the Launcher)
     * but is still open in a tab. This keeps the path tracking in sync.
     */
    void setDocumentPath(Document* doc, const QString& path);

    // =========================================================================
    // Recent Documents
    // =========================================================================

    /**
     * @brief Get the list of recently opened documents.
     * @return List of file paths, most recent first.
     */
    QStringList recentDocuments() const;

    /**
     * @brief Add a path to the recent documents list.
     * @param path Path to add.
     * 
     * If the path already exists, it's moved to the front.
     * Emits recentDocumentsChanged() signal.
     */
    void addToRecent(const QString& path);

    /**
     * @brief Clear the recent documents list.
     * 
     * Emits recentDocumentsChanged() signal.
     */
    void clearRecentDocuments();

    /**
     * @brief Remove a path from the recent documents list.
     * @param path Path to remove.
     * 
     * Use when a file no longer exists.
     * Emits recentDocumentsChanged() signal if removed.
     */
    void removeFromRecent(const QString& path);

signals:
    /**
     * @brief Emitted when a new document is created.
     * @param doc The newly created document.
     */
    void documentCreated(Document* doc);

    /**
     * @brief Emitted when a document is loaded from file.
     * @param doc The loaded document.
     */
    void documentLoaded(Document* doc);

    /**
     * @brief Emitted when a document is saved.
     * @param doc The saved document.
     */
    void documentSaved(Document* doc);

    /**
     * @brief Emitted when a save changed a notebook of 1.x to the new format.
     *
     * Document::oldCopy() says where the copy for 1.x is.
     */
    void notebookUpgraded(Document* doc);

    /**
     * @brief Emitted just before a document is closed.
     * @param doc The document being closed.
     * 
     * After this signal, the document pointer becomes invalid.
     */
    void documentClosed(Document* doc);

    /// A new notebook got a folder, or was saved without being asked.
    void documentAutoSaved(Document* doc);

    /// With every change, whoever made it.
    void documentModified(Document* doc);

    /**
     * @brief Emitted when the recent documents list changes.
     */
    void recentDocumentsChanged();

private:
    // Open documents, which their sessions own
    QVector<Document*> m_documents;
    QMap<Document*, std::shared_ptr<DocumentSession>> m_sessions;
    Document* add(std::unique_ptr<Document> document, const QString& path = QString());

    // Document metadata (keyed by Document pointer)
    QMap<Document*, QString> m_documentPaths;     // Document → file path
    QMap<Document*, std::shared_ptr<NotebookLock>> m_locks;
    void setPath(Document* doc, const QString& path);
    QSet<Document*> m_discarded;                  // See discardChanges()
    QSet<Document*> m_onlyTemporary;              // See isOnlyTemporary()
    QSet<Document*> m_inLibrary;                  // Saved since they were opened, and the launcher knows

    // Recent documents
    QStringList m_recentPaths;
    static const int MAX_RECENT = 10;

    // Load/save recent documents from/to QSettings
    void loadRecentFromSettings();
    void saveRecentToSettings();

    std::function<QString()> m_newPlace;
    QSet<const Document*> m_fresh;
    QStringList m_beingCopied;                    // The notebooks whose PDFs are
    QThreadPool m_copying;
    QString newFolder() const;                    // Empty: there is none, or it can't be written to
    void copyPdfOf(Document* doc);
    void pdfCopied(const QString& notebookId, const QString& bundlePath, const QString& from, const QString& to);

    std::function<bool(Document*)> m_upgradeHandler;
    bool m_saveCancelled = false;
    bool m_askingAboutUpgrade = false;
    bool m_heldByHandler = false;
    bool prepareUpgrade(Document* doc);

    // Internal: actually perform the save
    bool doSave(Document* doc, const QString& path);
    
    friend class AutoSave;
    AutoSave* m_autoSave;
    void noteAutoSaved(Document* doc, bool upgraded);
    /// Takes it out of all lists and deletes it.
    void remove(Document* doc);
    bool isAskingAboutUpgrade() const { return m_askingAboutUpgrade; }
    /// Not used by another open or unnamed notebook.
    QString freeName(const QString& name) const;
    /// Deletes the folder of an unnamed notebook, and what is known about it.
    static void removeUnnamed(const QString& notebookId, const QString& bundlePath);
    static void removeFolder(const QString& notebookId, const QString& bundlePath);
};

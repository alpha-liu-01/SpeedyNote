#pragma once

// ============================================================================
// DocumentSession - a document that is open, whoever is looking at it
// ============================================================================
// There is one for each open document. It holds what all views of the document
// share: the document with its loaded pages, the undo history, and the background
// job that brings its index up to date. A view (DocumentViewport) keeps only what is
// its own: position, zoom, tool, selection.
//
// - The document reports every change to it (DocumentListener), and it passes them
//   on: to the views, which show them, and with signals to everybody else.
// - A page or tile stays in memory as long as any view needs it, whoever asks for it
//   to be unloaded.
// - Before an object is freed, every view lets go of it.
//
// See docs/private/ALPHA2_NOTEBOOKS_SUBPLAN.md, Phase 7.
// ============================================================================

#include "Document.h"
#include "DocumentListener.h"
#include "IndexReader.h"
#include "UndoAction.h"

#include <QObject>
#include <QSet>
#include <QStack>
#include <QStringList>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <vector>

class SessionView;

struct DocumentChange {
    enum class Kind {
        Content,   ///< Strokes, objects, layers or the background of a page or tile
        PageList,  ///< Pages were added, removed, moved or got another size
        Settings,  ///< Not on a page: settings, the layers of the canvas
    };
    enum class Origin {
        View,     ///< Drawn, or changed with a tool or command
        Undo,     ///< Undo or redo
        Ocr,      ///< Text recognition
        Program,  ///< Many places at once, by a command for the whole document
        Sync,     ///< Came from another device
    };

    Kind kind = Kind::Settings;
    Origin origin = Origin::View;
    /// The view it was made in. That one shows it already. Null: none has yet.
    const SessionView* view = nullptr;
    int page = -1;                          ///< Content of a paged document
    int firstPage = 0;                      ///< PageList: those before it are as they were
    Document::TileCoord tile = {0, 0};      ///< Content of an edgeless one
    bool onlyInk = false;                   ///< Content: strokes were drawn or erased. Not always known
};

/// What a session wants of the views of its document.
class SessionView {
public:
    /// The change may still be going on: only take note of it.
    virtual void documentChanged(const DocumentChange& change) = 0;
    /// Something can be undone or redone, or no longer.
    virtual void historyChanged() = 0;
    /// The recognized text of a page is new. -1: of any
    virtual void recognizedTextChanged(int pageIndex) = 0;
    /// Links and objects on pages that aren't loaded are known now.
    virtual void indexRead() = 0;

    /// End what isn't in the document yet, like the text box being typed in.
    virtual void finishEditing() = 0;
    /// It will be freed: drop every pointer to it.
    virtual void objectGoingAway(const QString& objectId) = 0;
    /// The same for all objects of a page or tile, which may only be unloaded.
    virtual void containerGoingAway(Page* container) = 0;

    virtual bool needsPage(int index) const = 0;
    virtual bool needsTile(Document::TileCoord coord) const = 0;

protected:
    ~SessionView() = default;
};

class DocumentSession final : public QObject,
                              public std::enable_shared_from_this<DocumentSession>,
                              private DocumentListener {
    Q_OBJECT

public:
    using Origin = DocumentChange::Origin;

    /// Opens a session that owns the document.
    static std::shared_ptr<DocumentSession> open(std::unique_ptr<Document> document);
    /// The session the document is open in, or else a new one, which doesn't own it.
    static std::shared_ptr<DocumentSession> of(Document* document);
    ~DocumentSession() override;

    /// Null after close().
    Document* document() const { return m_document; }
    /// Frees the document, if the session owns it.
    void close();

    // ===== Views =====

    void addView(SessionView* view);
    void removeView(SessionView* view);
    /// Changes come from this one from now on, unless a ChangeFrom says otherwise.
    void setActiveView(SessionView* view);
    bool hasSeveralViews() const { return m_views.size() > 1; }

    struct From {
        Origin origin = Origin::View;
        const SessionView* view = nullptr;
    };
    /// As long as it exists, changes have this origin. @p view shows them itself.
    class ChangeFrom {
    public:
        ChangeFrom(DocumentSession& session, Origin origin, const SessionView* view = nullptr);
        ~ChangeFrom();
        ChangeFrom(const ChangeFrom&) = delete;
        ChangeFrom& operator=(const ChangeFrom&) = delete;
    private:
        std::shared_ptr<DocumentSession> m_session;
        std::optional<From> m_before;
    };

    /// Somebody else sees to saving: called when something that isn't saved is to leave
    /// memory. It returns whether a save is about to start.
    void setSaver(std::function<bool()> saveSoon) { m_saveSoon = std::move(saveSoon); }

    // ===== Undo history: one for the whole document =====

    /// Adds a step that was just done. Pages are remembered by what they are, not
    /// where: they may move until it is undone.
    void push(UndoAction action);

    /// What undo() and redo() did.
    struct Step {
        UndoAction action;
        bool pageList = false;  ///< Pages came or went
        int focusPage = -1;     ///< Where to look; -1 if edgeless
    };
    /// @p view shows the result itself. Nothing if there is nothing to undo.
    std::optional<Step> undo(SessionView* view = nullptr) { return step(true, view); }
    std::optional<Step> redo(SessionView* view = nullptr) { return step(false, view); }

    bool canUndo() const { return !m_undoStack.isEmpty(); }
    bool canRedo() const { return !m_redoStack.isEmpty(); }
    void clearHistory();
    /// Another number with each step, back or forth. For "Undo" beside a message, which
    /// is about that one step.
    quint64 historyState() const { return m_historyState; }

    // ===== Changes =====

    /// Removes an object from a page or tile and frees it. The caller takes care of
    /// its own view, and of markPageDirty() or markTileDirty().
    void removeObject(Page* container, const QString& objectId);
    /// The object is about to be freed: every view lets go of it.
    void forgetObject(const QString& objectId);
    /// The recognized text of a page is new. -1: of any
    void noteRecognizedText(int pageIndex);

    /// Puts a text box in place of recognized text.
    void applyOcrConversion(const UndoAction& action);

    // Each is one step in the history.
    bool appendPage();
    bool insertPage(int index);
    /// @p to: where it is afterwards.
    bool movePage(int from, int to);
    /// Next to each other, in the order they had, before the page that is at
    /// @p before now (the number of pages: to the end).
    /// @return Where the first one is, -1 if nothing could be moved.
    int movePages(const QList<int>& indices, int before);
    /// At least one page has to be left.
    /// @return Where to look, -1 if nothing was deleted.
    int deletePages(const QList<int>& indices);
    /// Behind the last of them.
    /// @return Where the first copy is, -1 if there is none.
    int duplicatePages(const QList<int>& indices);
    /// Copies pages of another document.
    /// @return Where the first one is, -1 if there is none.
    int importPages(Document* source, const QStringList& pageUuids, int destIndex);

    /// The paper of the whole document, except PDF and custom backgrounds: also of those that
    /// aren't loaded, which are loaded one after the other for it.
    struct Paper {
        Page::BackgroundType type = Page::BackgroundType::None;
        QColor color;
        QColor gridColor;
        int gridSpacing = 0;
        int lineSpacing = 0;
    };
    /// Each page that isn't loaded is also written, about 3 ms on a fast disk:
    /// @p progress is told now and then how many are done.
    void setPaperOfAllPages(const Paper& paper,
                            const std::function<void(int done, int total)>& progress = {});
    /// The same in parts, for whoever has something else to do in between.
    struct PaperChange {
        Paper paper;
        int next = 0;                        ///< How many are done
        int total = -1;
        QVector<Document::TileCoord> tiles;  ///< Of a canvas
    };
    /// Limit newly loaded pages per turn. Saving before close can use larger batches.
    /// @return False once all are done.
    bool changePaper(PaperChange& change, int pageBatch = 50);

    // ===== Waiting for text recognition =====

    void markOcrDirtyPage(int pageIndex);
    void markOcrDirtyTile(Document::TileCoord tile) { m_ocrDirtyTiles.insert(tile); }
    /// Those since the last call.
    std::set<int> takeOcrDirtyPages();
    std::set<Document::TileCoord> takeOcrDirtyTiles();

signals:
    void changed(const DocumentChange& change);
    /// One was opened or closed. That one may be half gone: connect it queued.
    void viewsChanged();

private:
    explicit DocumentSession(Document* document);

    // DocumentListener
    void pageChanged(int index, bool onlyInk) override;
    void tileChanged(TileCoord coord, bool onlyInk) override;
    void pageListChanged(int firstChanged) override;
    void settingsChanged() override;
    bool isPageNeeded(int index) const override;
    bool isTileNeeded(TileCoord coord) const override;
    bool willSaveSoon() override { return !m_writeAtOnce && m_saveSoon && m_saveSoon(); }
    void containerGoingAway(Page* container) override;
    void documentGoingAway() override;

    void report(DocumentChange change);
    /// Views may come and go while they are told something.
    template <typename Tell> void tellViews(Tell tell)
    {
        const std::vector<SessionView*> views = m_views;
        for (SessionView* view : views) {
            if (std::find(m_views.cbegin(), m_views.cend(), view) != m_views.cend()) {
                tell(view);
            }
        }
    }
    void finishEditing(SessionView* last);

    /// Many changes of the page list are reported as one, when the last of these ends.
    class PageListChanges {
    public:
        explicit PageListChanges(DocumentSession& session) : m_session(session) { ++session.m_batches; }
        ~PageListChanges();
    private:
        DocumentSession& m_session;
    };

    // DocumentUndo.cpp
    std::optional<Step> step(bool back, SessionView* view);
    void trimHistory();
    void apply(UndoAction& action, bool back);
    void pushInserted(int first, int count);
    void removePages(UndoAction& action);
    void movePages(const QVector<UndoAction::MovedPage>& where);
    void restorePages(UndoAction& action);
    void applyOcrLock(const UndoAction& action, bool locked);
    void revertOcrConversion(const UndoAction& action);
    void saveRecognizedText(Page* container, const UndoAction& action);

    Document* m_document = nullptr;
    std::unique_ptr<Document> m_owned;
    IndexReader m_indexReader;

    std::function<bool()> m_saveSoon;
    bool m_writeAtOnce = false;  ///< Going through more than fits into memory

    std::vector<SessionView*> m_views;
    SessionView* m_activeView = nullptr;
    std::optional<From> m_from;  ///< If a ChangeFrom exists
    int m_batches = 0;
    int m_firstChanged = -1;  ///< In a batch; -1 = nothing yet

    QStack<UndoAction> m_undoStack;
    QStack<UndoAction> m_redoStack;
    quint64 m_historyState = 0;

    std::set<Document::TileCoord> m_ocrDirtyTiles;
    QSet<QString> m_ocrDirtyPages;  ///< UUIDs

    friend class DocumentViewport;     // its tests look at the stacks
    friend class EdgelessBorderTests;  // waits for the index
    friend class DocumentSessionTests;
};

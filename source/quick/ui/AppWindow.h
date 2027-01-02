#pragma once

// ============================================================================
// AppWindow - the new UI: one window with launcher and notebook as pages (alpha3 7.5)
// ============================================================================
// `App` in QML. It has the open notebooks, each on a canvas of its own, and opens, saves
// and closes them. What the window looks like is in the .qml files next to this one.
//
// Beside it in QML: `Form` (what kind of window this is), `Talk` (sheets, messages, long
// work), `Tools`, `Theme`, `Library`, `Options` (what the settings page needs).
//
// Nothing here waits for the user: a question is a sheet in the window, and what comes
// after it is called with the answer.
//
// Tabs of the last time are only names until somebody looks at them, so the start takes as
// long with thirty as with one.
//
// There can be two panes, side by side or on top of each other, each with tabs of its own. One of
// them is in use: `canvas()`, `view()` and AppState are about that one. A notebook may be in two
// tabs; its canvases are views of one DocumentSession, and it is closed with the last of them.
//
// The notebook has objects of its own there: `Pages`, `Headings`, `Find`, `Layers`, `Ocr`.
// ============================================================================

#include "../../core/NotebookUpgrade.h"
#include "../../library/NotebookMover.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

#include <functional>
#include <memory>
#include <vector>

class AppState;
class CanvasItem;
class Document;
class DocumentManager;
class DocumentViewport;
class FindModel;
class DebugText;
class HeadingsModel;
class HistoryModel;
class NotebookOptions;
class PdfsModel;
class LayersModel;
class LibraryModel;
class AlsoRead;
class Thorough;
class Remake;
class Ocr;
class Pane;
class PagesModel;
class Shelf;
class QQmlEngine;
class QQuickItem;
class QuickTheme;
class QuickTools;
class QuickInk;
class QuickWords;
class QuickWindow;
class FormFactor;
class QuickCards;
class QuickOptions;
class QuickOwn;
class Talk;

class AppWindow final : public QObject
{
    Q_OBJECT

    // ----- Pages -----
    Q_PROPERTY(QString page READ page NOTIFY pageChanged)  ///< "launcher" or "notebook"
    /// What covers both of them: "settings", "welcome", or nothing
    Q_PROPERTY(QString cover READ cover NOTIFY coverChanged)
    /// Which part of the settings. Empty: the first one, or the list of them on a phone.
    Q_PROPERTY(QString part READ part WRITE setPart NOTIFY coverChanged)
    /// The menu that is open, by a name QML gives it. Empty: none.
    Q_PROPERTY(QString panel READ panel WRITE setPanel NOTIFY panelChanged)
    /// The window can cover the whole screen, and does
    Q_PROPERTY(bool canFillScreen READ canFillScreen CONSTANT)
    Q_PROPERTY(bool fillsScreen READ fillsScreen NOTIFY fullScreenChanged)
    Q_PROPERTY(bool tabsHidden READ tabsHidden WRITE setTabsHidden NOTIFY tabsHiddenChanged)
    /// The screen goes dark soon here, if nobody prevents it
    Q_PROPERTY(bool canKeepAwake READ canKeepAwake CONSTANT)
    /// Pages of the notebook, beside it
    Q_PROPERTY(bool sidebar READ isSidebarOpen WRITE setSidebarOpen NOTIFY sidebarChanged)
    /// The panel with the layers, beside the page. On phones it is a sheet instead.
    Q_PROPERTY(qreal covered READ covered WRITE setCovered NOTIFY coveredChanged)
    Q_PROPERTY(bool layersOpen READ areLayersOpen WRITE setLayersOpen NOTIFY sidebarChanged)
    /// The edge that the tray sticks to, and whether it gets small while writing
    Q_PROPERTY(QString trayEdge READ trayEdge WRITE setTrayEdge NOTIFY trayChanged)
    Q_PROPERTY(bool trayFolds READ trayFolds WRITE setTrayFolds NOTIFY trayChanged)

    // ----- Notebooks -----
    Q_PROPERTY(QStringList tabs READ tabs NOTIFY tabsChanged)
    Q_PROPERTY(int tab READ tab WRITE setTab NOTIFY tabsChanged)

    // ----- Panes (AppWindowPanes.cpp) -----
    Q_PROPERTY(QVariantList panes READ panes CONSTANT)          ///< Two, see Pane.h
    Q_PROPERTY(QObject* pane READ pane NOTIFY panesChanged)     ///< The one in use
    Q_PROPERTY(QObject* cards READ cards NOTIFY panesChanged)   ///< Its annotations
    Q_PROPERTY(int side READ side WRITE setSide NOTIFY panesChanged)
    /// There are two, and both have room
    Q_PROPERTY(bool split READ isSplit NOTIFY panesChanged)
    /// The second one is below the first
    Q_PROPERTY(bool stacked READ isStacked NOTIFY panesChanged)
    /// There is room for two
    Q_PROPERTY(bool canSplit READ canSplit NOTIFY panesChanged)
    /// The first one's part of both, 0 to 1
    Q_PROPERTY(qreal share READ share WRITE setShare NOTIFY panesChanged)
    /// Kept free between two that are stacked, for the tabs of the second one
    Q_PROPERTY(qreal between READ between NOTIFY panesChanged)
    /// Pages of the sidebar would be dropped there, see dropFor()
    Q_PROPERTY(QVariantMap drop READ drop NOTIFY dropChanged)

    // ----- The one in use -----
    Q_PROPERTY(bool paged READ isPaged NOTIFY changed)
    Q_PROPERTY(int pageNumber READ pageNumber NOTIFY changed)  ///< From 1
    Q_PROPERTY(int pageCount READ pageCount NOTIFY changed)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY changed)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY changed)
    Q_PROPERTY(bool canPaste READ canPaste NOTIFY changed)
    Q_PROPERTY(bool readOnly READ isReadOnly NOTIFY changed)
    /// Its folder. Empty: it has none yet, as nothing has been written in it.
    Q_PROPERTY(QString path READ path NOTIFY changed)
    Q_PROPERTY(QString name READ name NOTIFY tabsChanged)
    /// Something the user should know about it. Empty: nothing, or they have closed it.
    Q_PROPERTY(QString notice READ notice NOTIFY changed)
    /// What can be done about that, for a button. Empty: nothing.
    Q_PROPERTY(QString noticeAction READ noticeAction NOTIFY changed)
    /// Around what is selected, in the window. Empty: nothing is.
    Q_PROPERTY(QRectF selection READ selection NOTIFY selectionChanged)
    /// What that is: `kind` ("strokes", "objects" or "text"), and for a single object
    /// `type` and `keepsShape` (a picture). `ink`: words of the handwriting
    Q_PROPERTY(QVariantMap selected READ selected NOTIFY selectionChanged)
    Q_PROPERTY(bool writing READ isWriting NOTIFY writingChanged)
    /// ... or rather a finger moves something selected
    Q_PROPERTY(bool moving READ isMoving NOTIFY writingChanged)
    /// F12, and F10
    Q_PROPERTY(bool debugs READ isDebugging NOTIFY debugChanged)
    Q_PROPERTY(bool measures READ isMeasuring NOTIFY debugChanged)

public:
    explicit AppWindow(QObject* parent = nullptr);
    ~AppWindow() override;

    /// Makes `import SpeedyNote 1.0` known to QML, with App, Theme, Tools and Library.
    static void registerTypes();

    /// False if the UI can't be made; the old one works then.
    bool start();
    void raise();
    QuickWindow& window() { return *m_window; }
    QQuickItem* root() const;
    AppState& state() { return *m_app; }
    DocumentManager& documents() { return *m_documents; }

    Talk& talk() { return *m_talk; }
    /// Of the notebook in use, or null
    CanvasItem* canvas() const { return current() ? current()->canvas : nullptr; }
    FormFactor& form() { return *m_form; }

    // ----- Pages -----
    QString page() const { return m_atNotebook ? QStringLiteral("notebook") : QStringLiteral("launcher"); }
    Q_INVOKABLE void showLauncher();
    Q_INVOKABLE void showNotebook();
    /// One step back: a sheet, a menu, the settings, what was begun on the canvas, the notebook.
    /// @return false if there is nothing left.
    Q_INVOKABLE bool back();

    QString cover() const { return m_cover; }
    QString part() const { return m_part; }
    void setPart(const QString& part);
    Q_INVOKABLE void openSettings(const QString& part = {});
    Q_INVOKABLE void closeCover();

    QString panel() const { return m_panel; }
    void setPanel(const QString& panel);
    static bool canFillScreen();
    static bool canKeepAwake();
    /// Something was held long enough: felt under the finger, where a device can do that
    Q_INVOKABLE void tick();
    bool fillsScreen() const;
    bool tabsHidden() const { return m_tabsHidden; }
    void setTabsHidden(bool hidden);
    bool isSidebarOpen() const { return m_sidebar; }
    void setSidebarOpen(bool open);
    /// So many pixels of the canvas are under the tray or the search, from its upper edge
    qreal covered() const { return m_covered; }
    void setCovered(qreal pixels);
    bool areLayersOpen() const { return m_layersOpen; }
    void setLayersOpen(bool open);
    QString trayEdge() const;
    void setTrayEdge(const QString& edge);
    bool trayFolds() const;
    void setTrayFolds(bool on);

    // ----- Notebooks -----
    /// A notebook, or a PDF to write on
    Q_INVOKABLE void openNotebook(const QString& path);
    /// What the app was started with, or gets from another one: also an exported notebook
    /// @p temporary: a copy that nobody needs afterwards, if the notebook is unpacked from it
    void openFile(const QString& path, bool temporary = false);
    /// What was open the last time, or the launcher.
    void restoreTabs();
    Q_INVOKABLE void newNotebook(bool edgeless);
    Q_INVOKABLE void openPdf();
    Q_INVOKABLE void closeTab(int index);
    /// Of the one in use
    Q_INVOKABLE void giveName();
    QStringList tabs() const;
    int tab() const { return m_current; }
    void setTab(int index);
    /// Does @p then once all are saved and closed, or never if the user wants to stay.
    void closeAll(std::function<void()> then);
    /// Closes everything and ends the app.
    void quit();

    // ----- Panes -----
    QVariantList panes() const;
    QObject* pane() const;
    QObject* cards() const;
    int side() const;
    void setSide(int side);
    bool isSplit() const { return m_areas[1].isValid() && m_areas[0].isValid(); }
    bool isStacked() const { return m_stackedNow; }
    bool canSplit() const { return m_canSplit; }
    qreal share() const { return m_share; }
    void setShare(qreal share);
    qreal between() const { return m_between; }
    /// `name`, `index` (as of `tabs`), `side` and `shown` of those on this side, or with -1 of both
    Q_INVOKABLE QVariantList tabsOf(int side) const;
    /// There is room for two like that
    Q_INVOKABLE bool fits(bool stacked) const { return stacked ? m_fitsBelow : m_fitsBeside; }
    /// Opens the menu of a tab. @p at: where that is in the window
    Q_INVOKABLE void askAboutTab(int index, const QPointF& at, qreal width);
    /// Pages are dragged to this place in the window: `target` (as for Pages.copyTo), `after`, `mark` (where in the
    /// window they would go), `text`. Null if nothing can come there.
    Q_INVOKABLE QVariant dropFor(const QPointF& at) const;
    /// Shows it. Null: no more
    Q_INVOKABLE void showDrop(const QVariant& where);
    QVariantMap drop() const { return m_drop; }
    /// Which tab this side shows, or -1
    Q_INVOKABLE int shownOn(int side) const;
    /// To this side, and there before the tab @p before (-1: as the last one). It is shown then.
    Q_INVOKABLE void moveTab(int index, int side, int before = -1);
    /// To the other side. If it is the only one, its notebook gets a second view there.
    Q_INVOKABLE void openBeside(int index);
    /// Its notebook once more, on the other side
    Q_INVOKABLE void openTwice(int index);
    /// Dropped at an edge of the page: "left", "right", "top" or "bottom"
    Q_INVOKABLE void dropAt(int index, const QString& edge);
    /// All tabs in one pane again
    Q_INVOKABLE void mergePanes();
    /// Side by side, or on top of each other
    Q_INVOKABLE void turnPanes();
    /// A notebook from the launcher, beside the one in use
    Q_INVOKABLE void openNotebookBeside(const QString& path);

    // ----- The one in use -----
    bool isPaged() const;
    int pageNumber() const;
    int pageCount() const;
    bool canUndo() const;
    bool canRedo() const;
    bool canPaste() const;
    bool isReadOnly() const;
    QString path() const;
    QString name() const;
    QString notice() const { return currentNotice().text; }
    QString noticeAction() const { return currentNotice().action; }
    Q_INVOKABLE void actOnNotice();
    /// It comes back when there is something else to say.
    Q_INVOKABLE void closeNotice();
    QRectF selection() const { return m_selection; }
    QVariantMap selected() const { return m_selected; }
    bool isWriting() const;
    /// The pen, or a tap, just goes to the other side. What isn't needed to write can wait.
    bool isChangedByPress() const { return m_byPress; }
    bool isMoving() const;
    /// By name, as shortcuts do (Actions).
    Q_INVOKABLE void run(const QString& action);
    Q_INVOKABLE void recolorSelection(const QColor& color);
    /// Of the one shape that is selected
    Q_INVOKABLE void setShapeWidth(qreal width);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE void focusCanvas();
    Q_INVOKABLE void goToPage(int number);
    /// Can be taken back for a moment.
    Q_INVOKABLE void removePen(int index);

    /// Of the menu that the canvas asked for: which entry, or -1.
    Q_INVOKABLE void chooseFromMenu(int index);


    /// All pages get the paper that new ones have.
    Q_INVOKABLE void usePaperForAll();
    bool isDebugging() const { return m_debugs; }
    bool isMeasuring() const { return m_measures; }
    Q_INVOKABLE QString debugText();

    // ===== For Pages, Find and others (AppWindowNotebook.cpp) =====

    /// `id`, `name`, `open` (or only one of those used last), `pages` (0: nobody knows)
    QVariantList copyTargets() const;
    /// Loaded in a tab, but not shown. Null if it can't take pages; the user knows why then.
    DocumentViewport* openForCopy(const QString& id);
    void showNotebookOf(const Document* notebook);
    void givePages(const QString& range);
    /// Of the notebook in use. It is closed for that and opened again at the same place.
    /// @p page: only this one. Empty: all of it
    void restoreVersion(qint64 point, const QString& page);
    /// Nothing reads them any more, until pdfsChanged().
    void aboutToChangePdfs();
    void pdfsChanged(Document* notebook);

    // ===== For Shelf: notebooks that are open (AppWindowShelf.cpp) =====

    /// In a tab, and not only as its name
    bool isLoaded(const QString& path) const;
    /// Saves those of them that are open. @p then only if all could be.
    void saveTabs(const QStringList& paths, std::function<void()> then);
    /// Those of them that are open are saved and closed. @p then only if the user agrees to all.
    void closeTabs(const QStringList& paths, std::function<void()> then);
    /// Saved and closed, but their tabs stay. They are opened again when somebody looks.
    /// @p instead: if one of them can't be closed
    void parkTabs(const QStringList& paths, std::function<void()> then, std::function<void()> instead);
    /// On the same disk only, at once.
    NotebookMover::Result moveOpen(NotebookMover::Move move);
    /// Nothing holds its files any more, until hasMoved(). False: it can't be saved.
    bool aboutToMove(const QString& path);
    /// @p to: the same as before if it wasn't moved
    void hasMoved(const QString& path, const QString& to, const QHash<QString, QString>& pdfs = {});
    /// Tabs that are only names: they lead to the new place.
    void tabsMoved(const QHash<QString, QString>& places);
    /// False if it isn't open
    bool setMarks(const QString& path, const QList<int>& marks);
    bool isQuitting() const { return m_quitting; }
    /// Lets the user choose a name and a folder, or only a name where the app has the folder.
    void askForPlace(const QString& title, const QString& name, std::function<void(const QString& path)> then);

signals:
    void pageChanged();
    void coverChanged();
    void panelChanged();
    void fullScreenChanged();
    void tabsHiddenChanged();
    void sidebarChanged();
    void coveredChanged();
    void trayChanged();
    void tabsChanged();
    void panesChanged();
    void dropChanged();
    void tabMenuRequested(int index, const QPointF& at, qreal width);
    void changed();
    void selectionChanged();
    void writingChanged();
    void debugChanged();
    /// The user wants to type what to look for.
    void findRequested();
    /// Something is touched on the canvas: what is open closes.
    void canvasPressed();
    /// Colours and widths of the pen in use, please
    void colorsWanted();
    void penHovers(const QPointF& at);
    /// @p at: in the window
    void menuRequested(const QVariantList& entries, const QPointF& at);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void colorTitleBar();
    void keepAwake(bool on);
    friend class AppWindowTests;
    friend class AppShellTests;
    friend class LauncherTests;
    friend class NotebookPageTests;
    friend class PaneTests;

    struct Open {
        QString path;                  ///< Until it is loaded, and what it is called
        QString name;
        Document* notebook = nullptr;
        CanvasItem* canvas = nullptr;  ///< Belongs to the item for all of them
        bool drawnSince = true;        ///< since the picture for the launcher was made
        int side = 0;                  ///< Which pane it is in. All of the first one come first.
        bool shown = false;            ///< by its pane, if that is there
        int was = -1;                  ///< Its number the last time
        quint64 used = 0;              ///< When, as a count
        // If the page was made smaller to fit into the pane
        qreal zoomBefore = 0.0;
        qreal zoomMade = 0.0;
        /// If it is in both panes: the layer in use on pages this view had, by UUID ("": on a canvas)
        QHash<QString, QString> layers;
    };

    /// Null if none is, or it isn't loaded yet.
    Open* current();
    const Open* current() const;
    DocumentViewport* view() const;
    /// The first of its tabs, but rather one that is seen
    int indexOf(const Document* notebook) const;
    /// All of its tabs
    std::vector<Open*> viewsOf(const Document* notebook);
    void commitWords(const Document* notebook);
    void keepPosition(Document* notebook);
    /// The one of this side that was in use last, other than @p but. -1: none
    int lastUsedOn(int side, int but) const;
    /// Puts it at the end of its side. @return where that is
    int insert(Open open);
    void add(Document* notebook, bool isNew);
    bool load(int index);
    void equip(Open& open, Document* notebook, bool isNew);
    void show(int index);
    void applyLook(CanvasItem& canvas);
    void lookAtPictures();
    /// The tab goes away. m_current is the one to be shown now.
    void drop(int index);
    /// Its canvas, without the tab; and its notebook, if no other tab has that
    void release(Open& open);
    int indexOfPath(const QString& path) const;
    QString pathOf(const Open& open) const;
    bool sayIfMoving(const QString& path);
    /// Somebody else has moved it.
    void follow(const QString& from, const QString& to);
    /// @p again: a PDF that was written on before, but in another notebook now
    void openNotebook(const QString& path, bool again);
    void finish(Document* notebook);
    void showNext();
    void keepSession();

    // ----- Panes -----
    QuickCards* cardsInUse() const;
    /// Which tabs are seen, and where. After every change of tabs, sizes and sides.
    void place();
    void placeCanvas(const Open& open, const QRectF& area);
    /// The other pane shows a tab of the last time.
    void loadAside();
    DocumentViewport* asideView() const;
    /// Pages that were seen as a whole still are.
    void fitPages();
    void providePaneActions();
    void restorePanes();
    void keepLayers(Open& open);
    void takeLayers(Open& open);
    void layerRenamed(const QString& before, const QString& name);
    void setCover(const QString& name);
    void updateKeys();

    // ----- Saving (AppWindowSaving.cpp) -----
    /// Of a notebook that is about to be closed. @p lost: without what isn't saved
    using Closed = std::function<void(bool lost)>;
    void saveFirst(Document* notebook, Closed then);
    void trySaving(Document* notebook, Closed then);
    void saveFailed(Document* notebook, Closed then);
    void stay();
    void closeNext(size_t index, std::shared_ptr<QSet<Document*>> lost, std::function<void()> then);
    void saveAs(Document* notebook, const QString& path, std::function<void()> then = nullptr);
    void keepOldCopy(Document* notebook);
    /// If saving it only waits for the copy for 1.x: does @p then afterwards.
    bool waitsForCopy(Document* notebook, std::function<void()> then);
    void oldCopyDone(bool done);
    void tellAboutUpgrade(const QString& name, const NotebookUpgrade::Result& copy);

    void makePictures();
    void keepPositions();
    void saveNow();
    void updateSelection();
    // Writing with a finger: offered once where no pen has ever been seen, and over when one comes
    bool mayOfferFinger() const;
    void fingerScribbles();
    void penArrived();
    bool m_fingerStays = false;
    void updateShown();
    void provideActions();

    // ----- The notebook in use (AppWindowNotebook.cpp) -----
    struct Notice {
        QString text;
        QString action;
        std::function<void()> run;
    };
    Notice currentNotice() const;
    void setMeasuring(bool on);
    void provideNotebookActions();
    void followOcr();
    void askForPage();
    void showOverview();
    void showLayers();
    void find();

    std::unique_ptr<QuickWindow> m_window;
    std::unique_ptr<QQmlEngine> m_engine;
    AppState* m_app;
    DocumentManager* m_documents;
    FormFactor* m_form;
    Talk* m_talk;
    QuickTheme* m_theme;
    QuickTools* m_tools;
    QuickWords* m_words;
    QuickInk* m_ink;
    LibraryModel* m_library;
    Shelf* m_shelf;
    QuickOptions* m_options;
    QuickOwn* m_own;
    PagesModel* m_pages;
    HeadingsModel* m_headings;
    FindModel* m_find;
    LayersModel* m_layers;
    Ocr* m_ocr;
    AlsoRead* m_alsoRead;
    Thorough* m_thorough;
    Remake* m_remake;
    int m_remakes = 0;  ///< Number of that work in Talk
    NotebookOptions* m_notebookOptions;
    PdfsModel* m_pdfs;
    HistoryModel* m_history;
    Pane* m_panes[2];             ///< Last: they follow the others
    int m_readsAll = 0;           ///< Handwriting of the whole notebook: its number in Talk
    QList<int> m_filesComing;     ///< Numbers in Talk
    void endFileComing();
    bool m_cannotDraw = false;    ///< And has been told so
    QPointer<QQuickItem> m_root;
    QPointer<QQuickItem> m_canvases;  ///< Has the canvases in it; from QML
    std::vector<Open> m_open;
    int m_current = -1;
    quint64 m_uses = 0;
    bool m_stacked = false;       ///< What the user wants
    bool m_stackedNow = false;    ///< and what there is room for
    bool m_canSplit = false;
    bool m_fitsBeside = false;
    bool m_fitsBelow = false;
    QVariantMap m_drop;
    qreal m_share = 0.5;
    qreal m_between = 0.0;
    QSizeF m_room;               ///< Of both, the last time they were placed
    bool m_onlyLower = false;
    qreal m_coveredBelow = 0.0;   ///< As m_covered, but of the second one when they are stacked
    QRectF m_areas[2];
    QString m_besideAt;           ///< Of the last time, until that tab is loaded
    QStringList m_layersAt;       ///< So are these: of the one in use, and of the other
    QTimer m_sessionSoon;
    QTimer m_tabsSoon;
    bool m_byPress = false;
    QString m_newPlace;           ///< The folder for new notebooks, as it was when the last one was made
    bool m_atNotebook = false;
    bool m_watching = false;      ///< Folders are looked at every few seconds
    bool m_closing = false;
    bool m_quitting = false;      ///< What is closed now was open
    bool m_asksToClose = false;   ///< One question about a notebook that is to be closed at a time
    bool m_hurry = false;         ///< The app may be ended without another word
    QString m_cover;
    QString m_part;
    QString m_panel;
    bool m_sidebar = false;
    bool m_tabsHidden = false;
    bool m_layersOpen = false;
    qreal m_covered = 0.0;
    bool m_isAwake = false;     ///< The screen stays on
    QTimer m_awake;             ///< until then, unless something is touched
    QSet<QString> m_closedNotices;  ///< With the notebook they are about
    bool m_debugs = false;
    bool m_measures = false;
    std::unique_ptr<DebugText> m_debugText;
    QRectF m_selection;
    QVariantMap m_selected;
    QTimer m_pictures;

    /// The copy for SpeedyNote 1.x that is being made
    struct OldCopy {
        Document* notebook = nullptr;
        NotebookUpgrade::Progress progress;
        std::vector<std::function<void()>> then;
        int work = 0;  ///< In Talk
    };
    std::shared_ptr<OldCopy> m_oldCopy;
    std::function<void()> m_instead;  ///< What parkTabs() does if a notebook stays open
};

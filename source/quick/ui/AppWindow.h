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
// Unfinished, and only behind a switch (Option::newUi, or --new-ui): there is no search,
// layers or export yet. The old UI has them.
// ============================================================================

#include "../../core/NotebookUpgrade.h"
#include "../../library/NotebookMover.h"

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
class LibraryModel;
class Shelf;
class QQmlEngine;
class QQuickItem;
class QuickTheme;
class QuickTools;
class QuickWindow;
class FormFactor;
class QuickOptions;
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
    Q_PROPERTY(bool fillsScreen READ fillsScreen NOTIFY panelChanged)
    /// Pages of the notebook, beside it
    Q_PROPERTY(bool sidebar READ isSidebarOpen WRITE setSidebarOpen NOTIFY sidebarChanged)
    /// The edge that the tray sticks to, and whether it gets small while writing
    Q_PROPERTY(QString trayEdge READ trayEdge WRITE setTrayEdge NOTIFY trayChanged)
    Q_PROPERTY(bool trayFolds READ trayFolds WRITE setTrayFolds NOTIFY trayChanged)

    // ----- Notebooks -----
    Q_PROPERTY(QStringList tabs READ tabs NOTIFY tabsChanged)
    Q_PROPERTY(int tab READ tab WRITE setTab NOTIFY tabsChanged)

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
    /// Something the user should know about it. Empty: nothing.
    Q_PROPERTY(QString notice READ notice NOTIFY changed)
    /// Around the selected strokes, in the window. Empty: none are.
    Q_PROPERTY(QRectF selection READ selection NOTIFY selectionChanged)
    Q_PROPERTY(bool writing READ isWriting NOTIFY writingChanged)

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
    bool fillsScreen() const;
    bool isSidebarOpen() const { return m_sidebar; }
    void setSidebarOpen(bool open);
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
    QString notice() const;
    QRectF selection() const { return m_selection; }
    bool isWriting() const;
    /// By name, as shortcuts do (Actions).
    Q_INVOKABLE void run(const QString& action);
    Q_INVOKABLE void recolorSelection(const QColor& color);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE void focusCanvas();
    Q_INVOKABLE void goToPage(int number);
    /// Can be taken back for a moment.
    Q_INVOKABLE void removePen(int index);

    /// Of the menu that the canvas asked for: which entry, or -1.
    Q_INVOKABLE void chooseFromMenu(int index);

    Q_INVOKABLE void useOldUi();

    // ===== For Shelf: notebooks that are open (AppWindowShelf.cpp) =====

    /// In a tab, and not only as its name
    bool isLoaded(const QString& path) const;
    /// Saves those of them that are open. @p then only if all could be.
    void saveTabs(const QStringList& paths, std::function<void()> then);
    /// Those of them that are open are saved and closed. @p then only if the user agrees to all.
    void closeTabs(const QStringList& paths, std::function<void()> then);
    /// Saved and closed, but their tabs stay. They are opened again when somebody looks.
    void parkTabs(const QStringList& paths, std::function<void()> then);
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
    void sidebarChanged();
    void trayChanged();
    void tabsChanged();
    void changed();
    void selectionChanged();
    void writingChanged();
    /// Something is touched on the canvas: what is open closes.
    void canvasPressed();
    void penHovers(const QPointF& at);
    /// @p at: in the window
    void menuRequested(const QVariantList& entries, const QPointF& at);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    friend class AppWindowTests;
    friend class AppShellTests;
    friend class LauncherTests;

    struct Open {
        QString path;                  ///< Until it is loaded, and what it is called
        QString name;
        Document* notebook = nullptr;
        CanvasItem* canvas = nullptr;  ///< Belongs to the item for all of them
        bool drawnSince = true;        ///< since the picture for the launcher was made
    };

    /// Null if none is, or it isn't loaded yet.
    Open* current();
    const Open* current() const;
    DocumentViewport* view() const;
    int indexOf(const Document* notebook) const;
    void add(Document* notebook, bool isNew);
    bool load(int index);
    void equip(Open& open, Document* notebook, bool isNew);
    void show(int index);
    void applyLook(CanvasItem& canvas);
    void drop(int index);
    /// Its canvas and its notebook, without the tab
    void release(Open& open);
    int indexOfPath(const QString& path) const;
    /// Somebody else has moved it.
    void follow(const QString& from, const QString& to);
    /// @p again: a PDF that was written on before, but in another notebook now
    void openNotebook(const QString& path, bool again);
    void finish(Document* notebook);
    void keepSession();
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
    void updateShown();
    void provideActions();

    std::unique_ptr<QuickWindow> m_window;
    std::unique_ptr<QQmlEngine> m_engine;
    AppState* m_app;
    DocumentManager* m_documents;
    FormFactor* m_form;
    Talk* m_talk;
    QuickTheme* m_theme;
    QuickTools* m_tools;
    LibraryModel* m_library;
    Shelf* m_shelf;
    QuickOptions* m_options;
    QPointer<QQuickItem> m_root;
    QPointer<QQuickItem> m_canvases;  ///< Has the canvases in it; from QML
    std::vector<Open> m_open;
    int m_current = -1;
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
    QRectF m_selection;
    QTimer m_pictures;

    /// The copy for SpeedyNote 1.x that is being made
    struct OldCopy {
        Document* notebook = nullptr;
        NotebookUpgrade::Progress progress;
        std::vector<std::function<void()>> then;
    };
    std::shared_ptr<OldCopy> m_oldCopy;
};

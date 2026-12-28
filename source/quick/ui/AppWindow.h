#pragma once

// ============================================================================
// AppWindow - the new UI: one window with launcher and notebook as pages (alpha3 7.5)
// ============================================================================
// `App` in QML. It has the open notebooks, each on a canvas of its own, and opens, saves
// and closes them. What the window looks like is in the .qml files next to this one.
//
// Nothing here waits for the user: a question is a sheet in the window, and what comes
// after it is called with the answer.
//
// Unfinished, and only behind a switch (Option::newUi, or --new-ui): there are no
// settings, search, layers, export or sidebar yet. The old UI has them.
// ============================================================================

#include <QHash>
#include <QMargins>
#include <QObject>
#include <QPointer>
#include <QRectF>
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
class QQmlEngine;
class QQuickItem;
class QuickTheme;
class QuickTools;
class QuickWindow;

class AppWindow final : public QObject
{
    Q_OBJECT

    // ----- Pages and sheets -----
    Q_PROPERTY(QString page READ page NOTIFY pageChanged)  ///< "launcher" or "notebook"
    /// What is open over the page: a map with `name`, and what it needs. Empty: nothing.
    Q_PROPERTY(QVariantMap sheet READ sheet NOTIFY sheetChanged)
    /// The menu that is open, by a name QML gives it. Empty: none.
    Q_PROPERTY(QString panel READ panel WRITE setPanel NOTIFY panelChanged)
    /// The edge that the tray sticks to, and whether it gets small while writing
    Q_PROPERTY(QString trayEdge READ trayEdge WRITE setTrayEdge NOTIFY trayChanged)
    Q_PROPERTY(bool trayFolds READ trayFolds WRITE setTrayFolds NOTIFY trayChanged)
    /// What the system covers at the edges of the window
    Q_PROPERTY(int insetLeft READ insetLeft NOTIFY insetsChanged)
    Q_PROPERTY(int insetTop READ insetTop NOTIFY insetsChanged)
    Q_PROPERTY(int insetRight READ insetRight NOTIFY insetsChanged)
    Q_PROPERTY(int insetBottom READ insetBottom NOTIFY insetsChanged)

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
    Q_PROPERTY(bool unnamed READ isUnnamed NOTIFY changed)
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

    // ----- Pages and sheets -----
    QString page() const { return m_atNotebook ? QStringLiteral("notebook") : QStringLiteral("launcher"); }
    QVariantMap sheet() const { return m_sheets.empty() ? QVariantMap() : m_sheets.front().values; }
    Q_INVOKABLE void showLauncher();
    Q_INVOKABLE void showNotebook();
    Q_INVOKABLE void openSheet(const QString& name, const QVariantMap& values = {});
    Q_INVOKABLE void closeSheet();
    /// Of a question: which button, or -1. Of the sheet for a name: what was typed.
    Q_INVOKABLE void answer(int button, const QString& text = {});
    /// One step back: a sheet, what was begun on the canvas, the notebook.
    /// @return false if there is nothing left.
    Q_INVOKABLE bool back();

    QString panel() const { return m_panel; }
    void setPanel(const QString& panel);
    QString trayEdge() const;
    void setTrayEdge(const QString& edge);
    bool trayFolds() const;
    void setTrayFolds(bool on);

    int insetLeft() const { return m_insets.left(); }
    int insetTop() const { return m_insets.top(); }
    int insetRight() const { return m_insets.right(); }
    int insetBottom() const { return m_insets.bottom(); }

    // ----- Notebooks -----
    Q_INVOKABLE void openNotebook(const QString& path);
    Q_INVOKABLE void newNotebook(bool edgeless);
    Q_INVOKABLE void openPdf();
    Q_INVOKABLE void closeTab(int index);
    Q_INVOKABLE void giveName();
    QStringList tabs() const;
    int tab() const { return m_current; }
    void setTab(int index);
    /// Does @p then once all are saved and closed, or never if the user wants to stay.
    void closeAll(std::function<void()> then);

    // ----- The one in use -----
    bool isPaged() const;
    int pageNumber() const;
    int pageCount() const;
    bool canUndo() const;
    bool canRedo() const;
    bool canPaste() const;
    bool isReadOnly() const;
    bool isUnnamed() const;
    QString notice() const;
    QRectF selection() const { return m_selection; }
    bool isWriting() const;
    /// By name, as shortcuts do (Actions).
    Q_INVOKABLE void run(const QString& action);
    Q_INVOKABLE void recolorSelection(const QColor& color);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE void focusCanvas();

    /// Of the menu that the canvas asked for: which entry, or -1.
    Q_INVOKABLE void chooseFromMenu(int index);

    Q_INVOKABLE void useOldUi();

signals:
    void pageChanged();
    void sheetChanged();
    void panelChanged();
    void trayChanged();
    void insetsChanged();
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
    struct Open {
        Document* notebook = nullptr;
        CanvasItem* canvas = nullptr;  ///< Belongs to the item for all of them
        bool drawnSince = true;        ///< since the picture for the launcher was made
    };
    struct Sheet {
        QVariantMap values;
        std::function<void(int button, const QString& text)> answered;
    };

    void ask(const QString& title, const QString& text, const QStringList& buttons,
             std::function<void(int button)> answered);
    void tell(const QString& title, const QString& text);
    void pushSheet(Sheet sheet);
    void popSheet();

    Open* current();
    const Open* current() const;
    DocumentViewport* view() const;
    int indexOf(const Document* notebook) const;
    void add(Document* notebook, bool isNew);
    void show(int index);
    void applyLook(CanvasItem& canvas);
    void saveFirst(Document* notebook, std::function<void()> then);
    void finish(Document* notebook);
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
    QuickTheme* m_theme;
    QuickTools* m_tools;
    LibraryModel* m_library;
    QPointer<QQuickItem> m_root;
    QPointer<QQuickItem> m_canvases;  ///< Has the canvases in it; from QML
    std::vector<Open> m_open;
    int m_current = -1;
    bool m_atNotebook = false;
    bool m_closing = false;
    std::vector<Sheet> m_sheets;  ///< The first one is shown
    bool m_asksToClose = false;   ///< One of them asks about a notebook that is to be closed
    QString m_panel;
    QMargins m_insets;
    QRectF m_selection;
    QTimer m_pictures;
};

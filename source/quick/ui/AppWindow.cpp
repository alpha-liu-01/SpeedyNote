// ============================================================================
// AppWindow - Implementation
// ============================================================================

#include "AppWindow.h"

#include "LibraryModel.h"
#include "QuickTheme.h"
#include "QuickTools.h"
#include "ShadowItem.h"
#include "../CanvasItem.h"
#include "../QuickWindow.h"
#include "../../MainWindow.h"
#include "../../app/Actions.h"
#include "../../app/AppState.h"
#include "../../app/Notebooks.h"
#include "../../app/Settings.h"
#include "../../core/AutoSave.h"
#include "../../core/Document.h"
#include "../../core/DocumentManager.h"
#include "../../core/DocumentSession.h"
#include "../../core/DocumentViewport.h"
#include "../../core/NotebookLibrary.h"
#include "../../platform/PlatformServices.h"
#include "../../ui/dialogs/NotebookUpgradeDialog.h"

#include <QCloseEvent>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QStandardPaths>

namespace {

/// One page of the UI slides over the other
constexpr int kSlideMs = 280;
/// What the tray covers of the first page when a new notebook opens
constexpr int kUnderTray = 84;

/// The objects that QML knows by name belong to a window, and so to its engine.
template <typename T>
void registerPart(const char* name)
{
    qmlRegisterSingletonType<T>("SpeedyNote", 1, 0, name, [name = QByteArray(name)](QQmlEngine* engine, QJSEngine*) {
        QObject* part = engine->property(name.constData()).template value<QObject*>();
        QJSEngine::setObjectOwnership(part, QJSEngine::CppOwnership);
        return static_cast<T*>(part);
    });
}

} // namespace

// ============================================================================
// The window
// ============================================================================

void AppWindow::registerTypes()
{
    CanvasItem::registerTypes();
    qmlRegisterType<ShadowItem>("SpeedyNote", 1, 0, "Shadow");
    registerPart<AppWindow>("App");
    registerPart<QuickTheme>("Theme");
    registerPart<QuickTools>("Tools");
    registerPart<LibraryModel>("Library");
}

AppWindow::AppWindow(QObject* parent)
    : QObject(parent)
    , m_window(std::make_unique<QuickWindow>())
    , m_engine(std::make_unique<QQmlEngine>())
    , m_app(new AppState(this))
    , m_documents(new DocumentManager(this))
    , m_theme(new QuickTheme(this))
    , m_tools(new QuickTools(m_app, this))
    , m_library(new LibraryModel(this))
{
    m_engine->setProperty("App", QVariant::fromValue<QObject*>(this));
    m_engine->setProperty("Theme", QVariant::fromValue<QObject*>(m_theme));
    m_engine->setProperty("Tools", QVariant::fromValue<QObject*>(m_tools));
    m_engine->setProperty("Library", QVariant::fromValue<QObject*>(m_library));
    QuickTheme::addPictures(*m_engine);

    connect(m_app, &AppState::changed, this, &AppWindow::changed);
    m_app->follow(&DocumentViewport::lassoSelectionChanged, this, [this] { updateSelection(); });
    m_app->follow(&DocumentViewport::panChanged, this, [this] { updateSelection(); });
    m_app->follow(&DocumentViewport::zoomChanged, this, [this] { updateSelection(); });
    connect(m_theme, &QuickTheme::changed, this, [this] {
        for (const Open& open : m_open) {
            applyLook(*open.canvas);
        }
        m_window->content()->setColor(m_theme->page());
    });
    for (const auto& setting : {Option::pdfDarkMode, Option::skipImageMasking}) {
        Settings::instance().onChange(setting, this, [this] {
            for (const Open& open : m_open) {
                applyLook(*open.canvas);
            }
        });
    }

    Settings::instance().onChange(Option::trayEdge, this, [this] { emit trayChanged(); });
    Settings::instance().onChange(Option::trayFolds, this, [this] { emit trayChanged(); });

    m_documents->setUpgradeHandler([](Document* notebook) {
        return NotebookUpgradeDialog::makeOldCopy(nullptr, notebook);
    });
    connect(m_documents, &DocumentManager::notebookUpgraded, this, [this](Document* notebook) {
        // Later: it may be about to be closed, or the app to go to the background
        QTimer::singleShot(0, this, [name = notebook->displayName(), copy = notebook->oldCopy()] {
            NotebookUpgradeDialog::tellOnce(nullptr, name, copy);
        });
    });
    connect(m_documents, &DocumentManager::documentModified, this, [this](Document* notebook) {
        if (const int i = indexOf(notebook); i >= 0) {
            m_open[size_t(i)].drawnSince = true;
        }
    });
    connect(m_documents, &DocumentManager::documentSaved, this, [this] {
        emit tabsChanged();
        emit changed();
    });
    connect(m_documents, &DocumentManager::documentAutoSaved, this, &AppWindow::changed);
    connect(m_documents->autoSave(), &AutoSave::problemChanged, this, &AppWindow::changed);

    m_pictures.setSingleShot(true);
    m_pictures.setInterval(kSlideMs + 200);  // not while the page slides
    connect(&m_pictures, &QTimer::timeout, this, &AppWindow::makePictures);

    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive) {
            return;
        }
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
        saveNow();  // the app may be ended without another word
#else
        m_documents->saveAllSoon();
#endif
    });
    provideActions();
}

AppWindow::~AppWindow()
{
    m_window->content()->removeEventFilter(this);  // closing sends it events once more
    Actions::instance().setKeyWindow(nullptr);
    Actions::instance().setApp(nullptr);
    m_app->setView(nullptr);
    for (const Open& open : m_open) {
        open.canvas->viewport().cancelPdfTileRequests();
        open.canvas->viewport().setDocument(nullptr);
        delete open.canvas;
    }
    m_open.clear();
    delete m_root;
}

bool AppWindow::start()
{
    QQmlComponent component(m_engine.get(), QUrl(QStringLiteral("qrc:/quick/ui/Main.qml")));
    m_root = qobject_cast<QQuickItem*>(component.create());
    if (!m_root) {
        qWarning() << "The new UI can't be shown:" << component.errorString();
        return false;
    }
    m_canvases = m_root->findChild<QQuickItem*>(QStringLiteral("canvases"));
    const auto fit = [this] {
        for (const Open& open : m_open) {
            open.canvas->setSize(m_canvases->size());
        }
    };
    connect(m_canvases, &QQuickItem::widthChanged, this, fit);
    connect(m_canvases, &QQuickItem::heightChanged, this, fit);

    ThemeManager::instance().setNewUi(true);
    QQuickWindow* content = m_window->content();
    content->setColor(m_theme->page());
    m_window->setItem(m_root);
    QWindow* frame = m_window->frame();
    frame->setTitle(QStringLiteral("SpeedyNote"));
    frame->setIcon(QIcon(QStringLiteral(":/resources/icons/mainicon.svg")));
    frame->setMinimumSize(QSize(340, 340));
    if (const QScreen* screen = QGuiApplication::primaryScreen()) {
        frame->resize(screen->availableGeometry().size() * 0.89);
    }
    content->installEventFilter(this);
    const auto look = [this] {
        const QMargins insets = PlatformServices::instance().safeArea(m_window->content());
        if (m_insets != insets) {
            m_insets = insets;
            emit insetsChanged();
        }
    };
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    connect(content, &QWindow::safeAreaMarginsChanged, this, look);
#endif
    m_window->show();
    look();
    Actions::instance().setApp(m_app);
    Actions::instance().setKeyWindow(content);
    updateShown();
    return true;
}

void AppWindow::raise() { m_window->frame()->requestActivate(); }

QQuickItem* AppWindow::root() const { return m_root; }

bool AppWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_window->content() && event->type() == QEvent::Close && !m_closing) {
        event->ignore();
        closeAll([this] {
            m_closing = true;
            m_window->hide();
            NotebookLibrary::instance()->save();
            QCoreApplication::quit();
        });
        return true;
    }
    return false;
}

// ============================================================================
// Pages and sheets
// ============================================================================

void AppWindow::showLauncher()
{
    if (!m_atNotebook) {
        return;
    }
    if (DocumentViewport* now = view()) {
        now->commitInlineTextEdit();
    }
    keepPositions();
    m_atNotebook = false;
    setPanel(QString());
    m_documents->saveAllSoon();
    m_pictures.start();
    updateShown();
    emit pageChanged();
}

void AppWindow::showNotebook()
{
    if (m_atNotebook || m_current < 0) {
        return;
    }
    m_atNotebook = true;
    updateShown();
    emit pageChanged();
    focusCanvas();
}

/// The launcher looks up notebooks only while it is seen.
void AppWindow::updateShown()
{
    m_library->setShown(!m_atNotebook);
}

void AppWindow::pushSheet(Sheet sheet)
{
    if (const auto& other = m_sheets; !other.empty() && !other.front().answered) {
        m_sheets.erase(m_sheets.begin());  // nobody waits for it
    }
    m_sheets.push_back(std::move(sheet));
    Actions::instance().setKeyWindow(nullptr);
    emit sheetChanged();
}

void AppWindow::popSheet()
{
    m_sheets.erase(m_sheets.begin());
    emit sheetChanged();
    if (m_sheets.empty()) {
        Actions::instance().setKeyWindow(m_window->content());
        focusCanvas();
    }
}

void AppWindow::openSheet(const QString& name, const QVariantMap& values)
{
    QVariantMap all = values;
    all.insert(QStringLiteral("name"), name);
    pushSheet({all, nullptr});
}

void AppWindow::closeSheet() { answer(-1); }

void AppWindow::answer(int button, const QString& text)
{
    if (m_sheets.empty()) {
        return;
    }
    const auto answered = m_sheets.front().answered;
    popSheet();
    if (answered) {
        answered(button, text);
    }
}

void AppWindow::ask(const QString& title, const QString& text, const QStringList& buttons,
                    std::function<void(int)> answered)
{
    pushSheet({{{QStringLiteral("name"), QStringLiteral("question")},
                {QStringLiteral("title"), title},
                {QStringLiteral("text"), text},
                {QStringLiteral("buttons"), buttons}},
               [answered](int button, const QString&) {
                   if (answered) {
                       answered(button);
                   }
               }});
}

void AppWindow::tell(const QString& title, const QString& text)
{
    ask(title, text, {QCoreApplication::translate("QPlatformTheme", "OK")}, [](int) {});
}

void AppWindow::setPanel(const QString& panel)
{
    if (m_panel != panel) {
        m_panel = panel;
        emit panelChanged();
    }
}

QString AppWindow::trayEdge() const { return Settings::get(Option::trayEdge); }
void AppWindow::setTrayEdge(const QString& edge) { Settings::set(Option::trayEdge, edge); }
bool AppWindow::trayFolds() const { return Settings::get(Option::trayFolds); }
void AppWindow::setTrayFolds(bool on) { Settings::set(Option::trayFolds, on); }

bool AppWindow::back()
{
    if (!m_panel.isEmpty()) {
        setPanel(QString());
        return true;
    }
    if (!m_sheets.empty()) {
        closeSheet();
        return true;
    }
    if (m_atNotebook) {
        if (!view() || !view()->handleEscapeKey()) {
            showLauncher();
        }
        return true;
    }
    return false;
}

// ============================================================================
// Notebooks
// ============================================================================

AppWindow::Open* AppWindow::current()
{
    return m_current >= 0 ? &m_open[size_t(m_current)] : nullptr;
}

const AppWindow::Open* AppWindow::current() const
{
    return m_current >= 0 ? &m_open[size_t(m_current)] : nullptr;
}

DocumentViewport* AppWindow::view() const { return current() ? &current()->canvas->viewport() : nullptr; }

int AppWindow::indexOf(const Document* notebook) const
{
    for (size_t i = 0; i < m_open.size(); ++i) {
        if (m_open[i].notebook == notebook) {
            return int(i);
        }
    }
    return -1;
}

QStringList AppWindow::tabs() const
{
    QStringList names;
    for (const Open& open : m_open) {
        names += open.notebook->displayName();
    }
    return names;
}

void AppWindow::applyLook(CanvasItem& canvas)
{
    DocumentViewport& view = canvas.viewport();
    view.setDarkMode(m_theme->dark());
    view.setAroundColor(m_theme->around());
    view.setPdfDarkModeEnabled(Notebooks::invertsPdf(view.document()));
    view.setSkipImageMasking(Notebooks::invertsImages(view.document()));
    view.update();
}

void AppWindow::add(Document* notebook, bool isNew)
{
    auto* canvas = new CanvasItem(m_canvases);
    canvas->setSize(m_canvases->size());
    DocumentViewport& view = canvas->viewport();
    view.followTools();
    view.setTouchGestureMode(TouchGestureMode(Settings::get(Option::touchGestureMode)));
    view.setDocument(notebook);
    applyLook(*canvas);

    connect(canvas, &CanvasItem::pressed, this, [this] {
        setPanel(QString());
        emit canvasPressed();
    });
    connect(canvas, &CanvasItem::penHovers, this, &AppWindow::penHovers);
    connect(canvas, &CanvasItem::writingChanged, this, &AppWindow::writingChanged);
    // The selection may have been moved. The canvas gets to know of the release after this.
    connect(canvas, &CanvasItem::writingChanged, this, &AppWindow::updateSelection, Qt::QueuedConnection);
    connect(canvas, &CanvasItem::menuRequested, this, [this, canvas](const QVariantList& entries, const QPointF& at) {
        emit menuRequested(entries, canvas->mapToScene(at));
    });
    connect(canvas, &CanvasItem::textRequested, this, [this, canvas](const QString& title, const QString& label) {
        pushSheet({{{QStringLiteral("name"), QStringLiteral("text")},
                    {QStringLiteral("title"), title},
                    {QStringLiteral("text"), label}},
                   [canvas = QPointer<CanvasItem>(canvas)](int button, const QString& text) {
                       if (canvas) {
                           canvas->answerText(button < 0 ? QString() : text);
                       }
                   }});
    });
    connect(&view, &DocumentViewport::addPageRequested, this, [this, notebook] {
        if (const int i = indexOf(notebook); i >= 0) {
            m_open[size_t(i)].canvas->viewport().session()->appendPage();
            emit changed();
        }
    });

    m_open.push_back({notebook, canvas, true});
    show(int(m_open.size()) - 1);

    // Where it begins depends on the size of the view, which it has now
    const bool atOrigin = notebook->isEdgeless() && (isNew || notebook->edgelessLastPosition().isNull());
    const bool atTop = !notebook->isEdgeless() && notebook->lastAccessedPage <= 0
        && view.pageLayout().flow != PageLayout::Flow::Single;
    QTimer::singleShot(0, canvas, [canvas, atOrigin, atTop] {
        DocumentViewport& view = canvas->viewport();
        if (atOrigin) {
            view.setPanOffset(QPointF(-100, -100));
        } else if (atTop) {
            view.setPanOffset(QPointF(view.panOffset().x(), -kUnderTray / view.zoomLevel()));
        }
    });
}

void AppWindow::show(int index)
{
    if (DocumentViewport* before = view(); before && index != m_current) {
        before->commitInlineTextEdit();
    }
    if (index != m_current) {
        setPanel(QString());  // a menu of the canvas belongs to the one before
    }
    m_current = index;
    for (size_t i = 0; i < m_open.size(); ++i) {
        m_open[i].canvas->setVisible(int(i) == index);
    }
    m_app->setView(view());
    updateSelection();
    emit tabsChanged();
    emit writingChanged();
    if (index < 0) {
        m_pictures.stop();
        if (m_atNotebook) {
            m_atNotebook = false;
            updateShown();
            emit pageChanged();
        }
    } else {
        showNotebook();
        focusCanvas();
    }
}

void AppWindow::setTab(int index)
{
    if (index >= 0 && index < int(m_open.size())) {
        show(index);
    }
}

void AppWindow::openNotebook(const QString& path)
{
    const QFileInfo file(path);
    if (!file.exists()) {
        ask(tr("Not found"), tr("There is no notebook here any more:\n%1").arg(QDir::toNativeSeparators(path)),
            {tr("Remove from the list"), tr("Keep")}, [path](int button) {
                if (button == 0) {
                    NotebookLibrary::instance()->removeFromRecent(path);
                }
            });
        return;
    }
    if (file.suffix().compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0) {
        // What was written on it the last time is where the user expects it
        if (const QString notes = DocumentManager::unnamedNotebookOf(path); !notes.isEmpty()) {
            openNotebook(notes);
            return;
        }
    } else if (const QString id = Document::peekBundleId(path); !id.isEmpty()) {
        for (size_t i = 0; i < m_open.size(); ++i) {
            // Copies made with a file manager have the same id
            if (m_open[i].notebook->id == id
                && QFileInfo(m_documents->documentPath(m_open[i].notebook)) == file) {
                show(int(i));
                return;
            }
        }
    }

    QString problem;
    Document* notebook = m_documents->loadDocument(path, &problem);
    if (!notebook) {
        tell(tr("This can't be opened"), QDir::toNativeSeparators(path) + (problem.isEmpty() ? QString() : QStringLiteral("\n\n") + problem));
        return;
    }
    if (notebook->name.isEmpty()) {
        notebook->name = file.completeBaseName();
    }
    add(notebook, false);
    if (const int recovered = notebook->recoveredPageCount(); recovered > 0) {
        tell(tr("Pages recovered"),
             tr("SpeedyNote was closed unexpectedly before this notebook was saved. "
                "%n page(s) were recovered and added at the end.", nullptr, recovered));
    }
}

void AppWindow::newNotebook(bool edgeless)
{
    Document* notebook = edgeless ? m_documents->createEdgelessDocument() : m_documents->createDocument();
    if (notebook) {
        Notebooks::usePaper(*notebook, m_theme->dark());
        add(notebook, true);
    }
}

void AppWindow::openPdf()
{
    PlatformServices::instance().pickPdf(
        nullptr, tr("Write on a PDF"), Settings::folder(Option::lastOpenFolder, QDir::homePath()),
        [self = QPointer<AppWindow>(this)](const QString& file, const QString& folder) {
            if (!folder.isEmpty()) {
                Settings::set(Option::lastOpenFolder, folder);
            }
            if (self) {
                self->openNotebook(file);
            }
        });
}

// ----- Saving and closing -----

void AppWindow::keepPositions()
{
    for (const Open& open : m_open) {
        Notebooks::keepPosition(*open.notebook, open.canvas->viewport());
    }
}

void AppWindow::saveNow()
{
    for (const Open& open : m_open) {
        open.canvas->viewport().commitInlineTextEdit();
    }
    keepPositions();
    m_documents->saveAll();
}

/// Saves it if need be, and asks only if that doesn't work or the user wants to be asked.
void AppWindow::saveFirst(Document* notebook, std::function<void()> then)
{
    notebook->finishSaving();
    const bool unsaved = m_documents->hasUnsavedChanges(notebook);
    if (notebook->isReadOnly() || (m_documents->isUnnamed(notebook) && notebook->isBlank())) {
        then();
        return;
    }
    if (m_asksToClose) {
        return;  // one question at a time: closing again changes nothing
    }
    const auto lose = [this, notebook, then] {
        m_documents->discardChanges(notebook);
        then();
    };
    const auto save = [this, notebook, then, lose] {
        if (m_documents->hasUnsavedChanges(notebook) || m_documents->isOnlyTemporary(notebook)) {
            if (!m_documents->saveInPlace(notebook)) {
                if (m_documents->wasSaveCancelled()) {
                    return;
                }
                m_asksToClose = true;
                ask(tr("\"%1\" is not saved").arg(notebook->displayName()),
                    Notebooks::problemText(notebook->saveProblem()) + QStringLiteral("\n\n")
                        + tr("If you close it now, the changes since the last save are lost."),
                    {tr("Keep it open"), tr("Close without saving")}, [this, lose](int button) {
                        m_asksToClose = false;
                        if (button == 1) {
                            lose();
                        }
                    });
                return;
            }
        }
        // Pages of other PDFs become part of the notebook, so that it can be passed on
        if (!m_documents->documentPath(notebook).isEmpty() && !m_documents->finalizeSources(notebook)) {
            tell(tr("\"%1\" stays open").arg(notebook->displayName()),
                 tr("Pages from other PDFs could not be put into the notebook. Repair its sources in the old interface."));
            return;
        }
        then();
    };
    if (!AutoSave::isOn() && (unsaved || m_documents->isOnlyTemporary(notebook))) {
        m_asksToClose = true;
        ask(tr("Save \"%1\"?").arg(notebook->displayName()), tr("It has changes that are not saved."),
            {tr("Save"), tr("Don't save")}, [this, save, lose](int button) {
                m_asksToClose = false;
                if (button == 0) {
                    save();
                } else if (button == 1) {
                    lose();
                }
            });
        return;
    }
    save();
}

/// It is saved; its canvas goes away.
void AppWindow::finish(Document* notebook)
{
    const int index = indexOf(notebook);
    if (index < 0) {
        return;
    }
    const Open open = m_open[size_t(index)];
    if (const QString path = m_documents->documentPath(notebook); !path.isEmpty() && open.drawnSince && !m_documents->isDiscarded(notebook)) {
        if (const QPixmap picture = Notebooks::preview(*notebook, open.canvas->canvasDpr()); !picture.isNull()) {
            NotebookLibrary::instance()->saveThumbnail(path, picture);
        }
    }
    setPanel(QString());
    const int next = index < m_current ? m_current - 1 : qMin(m_current, int(m_open.size()) - 2);
    const bool stay = !m_atNotebook;
    m_app->setView(nullptr);
    open.canvas->viewport().cancelPdfTileRequests();
    open.canvas->viewport().setDocument(nullptr);
    m_open.erase(m_open.begin() + index);
    m_current = -1;
    delete open.canvas;
    m_documents->closeDocument(notebook);
    if (stay && next >= 0) {
        m_atNotebook = true;  // or show() would go there
        show(next);
        m_atNotebook = false;
    } else {
        show(next);
    }
}

void AppWindow::closeTab(int index)
{
    if (index < 0 || index >= int(m_open.size())) {
        return;
    }
    const Open& open = m_open[size_t(index)];
    open.canvas->viewport().commitInlineTextEdit();
    Notebooks::keepPosition(*open.notebook, open.canvas->viewport());
    saveFirst(open.notebook, [this, notebook = open.notebook] { finish(notebook); });
}

void AppWindow::closeAll(std::function<void()> then)
{
    if (m_open.empty()) {
        then();
        return;
    }
    const Open& open = m_open.back();
    open.canvas->viewport().commitInlineTextEdit();
    Notebooks::keepPosition(*open.notebook, open.canvas->viewport());
    saveFirst(open.notebook, [this, notebook = open.notebook, then] {
        finish(notebook);
        closeAll(then);
    });
}

void AppWindow::giveName()
{
    if (!current()) {
        return;
    }
    Document* notebook = current()->notebook;
    const auto store = [this, notebook](const QString& path) {
        if (path.isEmpty() || indexOf(notebook) < 0) {
            return;
        }
        view()->commitInlineTextEdit();
        Notebooks::notePosition(*notebook, m_open[size_t(indexOf(notebook))].canvas->viewport());
        notebook->name = QFileInfo(path).completeBaseName();
        if (m_documents->saveDocumentAs(notebook, path)) {
            NotebookLibrary::instance()->addToRecent(path);
        } else if (!m_documents->wasSaveCancelled()) {
            tell(tr("Not saved"), Notebooks::problemText(notebook->saveProblem()));
        }
        emit tabsChanged();
        emit changed();
    };
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    pushSheet({{{QStringLiteral("name"), QStringLiteral("text")},
                {QStringLiteral("title"), tr("Name of the notebook")},
                {QStringLiteral("value"), notebook->displayName()}},
               [this, store](int button, const QString& text) {
                   QString name = text.trimmed();
                   name.replace(QLatin1Char('/'), QLatin1Char('_'));
                   if (button < 0 || name.isEmpty()) {
                       return;
                   }
                   const QString folder =
                       QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/notebooks");
                   QDir().mkpath(folder);
                   const QString path = folder + QLatin1Char('/') + name + QStringLiteral(".snb");
                   if (QFileInfo::exists(path)) {
                       tell(tr("There is one with this name"), tr("Please choose another name than \"%1\".").arg(name));
                   } else {
                       store(path);
                   }
               }});
#else
    store(MainWindow::askWhereToSave(nullptr, tr("Name of the notebook"), notebook->displayName()));
#endif
}

/// For the launcher, of what has changed since.
void AppWindow::makePictures()
{
    for (Open& open : m_open) {
        const QString path = m_documents->documentPath(open.notebook);
        if (open.drawnSince && !path.isEmpty()) {
            if (const QPixmap picture = Notebooks::preview(*open.notebook, open.canvas->canvasDpr()); !picture.isNull()) {
                NotebookLibrary::instance()->saveThumbnail(path, picture);
            }
            open.drawnSince = false;
            m_pictures.start(0);  // the next one a moment later, so that nothing stands still for long
            return;
        }
    }
    m_pictures.setInterval(kSlideMs + 200);
}

// ============================================================================
// The one in use
// ============================================================================

bool AppWindow::isPaged() const { return m_app->isPaged(); }
int AppWindow::pageNumber() const { return m_app->page() + 1; }
int AppWindow::pageCount() const { return m_app->pageCount(); }
bool AppWindow::canUndo() const { return m_app->canUndo(); }
bool AppWindow::canRedo() const { return m_app->canRedo(); }
bool AppWindow::canPaste() const { return m_app->canPasteStrokes() || m_app->canPasteObjects(); }
bool AppWindow::isReadOnly() const { return m_app->isReadOnly(); }
bool AppWindow::isWriting() const { return current() && current()->canvas->isWriting(); }

bool AppWindow::isUnnamed() const
{
    return current() && !current()->notebook->isReadOnly() && m_documents->isUnnamed(current()->notebook);
}

QString AppWindow::notice() const
{
    if (!current()) {
        return {};
    }
    const Document& notebook = *current()->notebook;
    if (const QString problem = Notebooks::problemText(m_documents->autoSave()->problem(current()->notebook)); !problem.isEmpty()) {
        return problem;
    }
    switch (notebook.readOnly()) {
    case Document::ReadOnly::NewerVersion:
        return tr("Only for reading: this notebook needs a newer SpeedyNote.");
    case Document::ReadOnly::OldCopy:
        return tr("Only for reading: this copy is kept for SpeedyNote 1.x.");
    case Document::ReadOnly::NoPermission:
        return tr("Only for reading: SpeedyNote may not write to this folder.");
    case Document::ReadOnly::No:
        break;
    }
    return notebook.changedElsewhere() > 0 ? tr("This notebook was changed on another device, too. Both changes are here.")
                                           : QString();
}

void AppWindow::updateSelection()
{
    QRectF now;
    if (view()) {
        const QRectF at = view()->lassoSelectionBounds();
        now = at.isEmpty() ? QRectF() : at.translated(current()->canvas->mapToScene(QPointF()));
    }
    if (m_selection != now) {
        m_selection = now;
        emit selectionChanged();
    }
}

void AppWindow::run(const QString& action) { Actions::instance().run(action); }

void AppWindow::recolorSelection(const QColor& color)
{
    if (view()) {
        view()->recolorLassoSelection(color);
    }
}

void AppWindow::clearSelection()
{
    if (view()) {
        view()->handleEscapeKey();
    }
}

void AppWindow::focusCanvas()
{
    if (m_atNotebook && m_sheets.empty() && current()) {
        current()->canvas->focusCanvas();
    }
}

void AppWindow::chooseFromMenu(int index)
{
    if (current()) {
        current()->canvas->chooseFromMenu(index);
    }
}

void AppWindow::provideActions()
{
    const auto provide = [this](const char* id, std::function<void()> run) {
        m_app->provide(QLatin1String(id), std::move(run));
    };
    provide("file.new_paged", [this] { newNotebook(false); });
    provide("file.new_edgeless", [this] { newNotebook(true); });
    provide("file.open_pdf", [this] { openPdf(); });
    provide("file.close_tab", [this] {
        if (m_atNotebook) {
            closeTab(m_current);
        }
    });
    provide("file.save", [this] {
        if (isUnnamed()) {
            giveName();
        } else if (current()) {
            view()->commitInlineTextEdit();
            m_documents->saveInPlace(current()->notebook);
        }
    });
    provide("file.save_as", [this] { giveName(); });
    provide("navigation.launcher", [this] { m_atNotebook ? showLauncher() : showNotebook(); });
    const auto turn = [this](int by) {
        if (const int count = int(m_open.size()); count > 1) {
            show((m_current + by + count) % count);
        }
    };
    provide("navigation.next_tab", [turn] { turn(1); });
    provide("navigation.prev_tab", [turn] { turn(-1); });
    provide("document.add_page", [this] {
        if (m_atNotebook && isPaged() && !isReadOnly()) {
            view()->session()->appendPage();
            emit changed();
        }
    });
    m_app->provide(QStringLiteral("view.fullscreen"), [this] {
        QWindow* frame = m_window->frame();
        frame->setWindowStates(frame->windowStates() ^ Qt::WindowFullScreen);
    }, [this] { return bool(m_window->frame()->windowStates() & Qt::WindowFullScreen); });
}

void AppWindow::useOldUi()
{
    Settings::set(Option::newUi, false);
    ask(tr("The old interface comes back"), tr("It is there the next time SpeedyNote starts."),
        {tr("Close SpeedyNote"), tr("Later")}, [this](int button) {
            if (button == 0) {
                m_window->frame()->close();  // on Wayland the content is only a part of it
            }
        });
}

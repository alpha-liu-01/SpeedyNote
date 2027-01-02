// ============================================================================
// AppWindow - Implementation
// ============================================================================

#include "AppWindow.h"

#include "FindModel.h"
#include "FormFactor.h"
#include "FormulaPicture.h"
#include "HeadingsModel.h"
#include "HistoryModel.h"
#include "LayersModel.h"
#include "LibraryModel.h"
#include "PagePictures.h"
#include "NotebookOptions.h"
#include "PagesModel.h"
#include "Pane.h"
#include "QuickCards.h"
#include "NoteText.h"
#include "PdfsModel.h"
#include "QuickOptions.h"
#include "QuickOwn.h"
#include "QuickTheme.h"
#include "QuickTools.h"
#include "QuickInk.h"
#include "QuickWords.h"
#include "ShadowItem.h"
#include "WheelGlide.h"
#include "ScrollModel.h"
#include "Shelf.h"
#include "Talk.h"
#include "../CanvasItem.h"
#include "../QuickWindow.h"
#include "../../app/Actions.h"
#include "../../app/AppState.h"
#include "../../app/Notebooks.h"
#include "../../app/AlsoRead.h"
#include "../../app/Remake.h"
#include "../../app/Thorough.h"
#include "../../app/Ocr.h"
#include "../../app/Search.h"
#include "../../app/Settings.h"
#include "../../core/AutoSave.h"
#include "../../core/Document.h"
#include "../../core/DocumentManager.h"
#include "../../core/DocumentSession.h"
#include "../../core/DocumentViewport.h"
#include "../../core/NotebookLibrary.h"
#include "../../library/NotesFolders.h"
#include "../../library/PlaceNames.h"
#include "../../objects/ImageObject.h"
#include "../../objects/LinkObject.h"
#include "../../platform/PlatformServices.h"
#include "../../viewport/PenNearby.h"
#include "../../viewport/CanvasChoice.h"
#include "../../app/DebugText.h"

#include <QBasicTimer>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QHash>
#include <QIcon>
#include <QMessageBox>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlIncubationController>
#include <QQuickAsyncImageProvider>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QStandardPaths>
#include <QStyleHints>
#include <QUrl>
#include <QtConcurrent>

#include <algorithm>
#include <numeric>
#include <utility>

namespace {

/// One page of the UI slides over the other
constexpr int kSlideMs = 280;
/// Notebooks of the last time are open, and nothing has crashed
constexpr int kOpenedMs = 3000;
/// The screen stays on for so long after the last touch
constexpr int kAwakeMs = 5 * 60 * 1000;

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

/// What `asynchronous` in QML makes, a few milliseconds at a time with frames in between.
/// Without one, Qt makes all of it at once.
class Piecemeal final : public QObject, public QQmlIncubationController {
public:
    using QObject::QObject;

protected:
    void incubatingObjectCountChanged(int count) override
    {
        if (count > 0 && !m_timer.isActive()) {
            m_timer.start(kPauseMs, Qt::PreciseTimer, this);
        }
    }
    void timerEvent(QTimerEvent*) override
    {
        incubateFor(kWorkMs);
        if (incubatingObjectCount() == 0) {
            m_timer.stop();
        }
    }

private:
    static constexpr int kPauseMs = 8;
    static constexpr int kWorkMs = 5;
    QBasicTimer m_timer;
};

} // namespace

// ============================================================================
// The window
// ============================================================================

void AppWindow::registerTypes()
{
    NotebookLibrary::looksLater = true;  // the first one to ask makes it
    CanvasItem::registerTypes();
    qmlRegisterType<ShadowItem>("SpeedyNote", 1, 0, "Shadow");
    qmlRegisterType<FormulaPicture>("SpeedyNote", 1, 0, "FormulaPicture");
    qmlRegisterType<NoteText>("SpeedyNote", 1, 0, "NoteText");
    registerPart<AppWindow>("App");
    registerPart<QuickTheme>("Theme");
    registerPart<QuickTools>("Tools");
    registerPart<QuickWords>("Words");
    registerPart<QuickInk>("Ink");
    registerPart<LibraryModel>("Library");
    registerPart<Shelf>("Shelf");
    registerPart<FormFactor>("Form");
    registerPart<Talk>("Talk");
    registerPart<QuickOptions>("Options");
    registerPart<QuickOwn>("Own");
    registerPart<PagesModel>("Pages");
    registerPart<HeadingsModel>("Headings");
    registerPart<FindModel>("Find");
    registerPart<LayersModel>("Layers");
    registerPart<Ocr>("Ocr");
    registerPart<AlsoRead>("AlsoRead");
    registerPart<Thorough>("Thorough");
    registerPart<Remake>("Remake");
    registerPart<PdfsModel>("Pdfs");
    registerPart<HistoryModel>("History");
}

AppWindow::AppWindow(QObject* parent)
    : QObject(parent)
    , m_window(std::make_unique<QuickWindow>())
    , m_engine(std::make_unique<QQmlEngine>())
    , m_app(new AppState(this))
    , m_documents(new DocumentManager(this))
    , m_form(new FormFactor(this))
    , m_talk(new Talk(this))
    , m_theme(new QuickTheme(this))
    , m_tools(new QuickTools(m_app, this))
    , m_words(new QuickWords(m_app, m_form, m_talk, this))
    , m_ink(new QuickInk(m_app, this))
    , m_library(new LibraryModel(this))
    , m_shelf(new Shelf(this, m_library, m_talk, this))
    , m_options(new QuickOptions(m_app, this))
    , m_own(new QuickOwn(m_talk, this))
    , m_pages(new PagesModel(this, m_app, m_talk, this))
    , m_headings(new HeadingsModel(m_app, m_pages, this))
    , m_find(new FindModel(m_app, m_pages, this))
    , m_layers(new LayersModel(m_app, m_talk, this))
    , m_ocr(new Ocr(m_app, m_documents, this))
    , m_alsoRead(new AlsoRead(m_app, [this] {
        QList<Document*> open;
        for (int i = 0; i < m_documents->documentCount(); ++i) {
            open.append(m_documents->documentAt(i));
        }
        return open;
    }, this))
    , m_thorough(new Thorough(m_app, m_ocr, this))
    , m_remake(new Remake(m_app, m_ocr, this))
    , m_notebookOptions(new NotebookOptions(m_app, this))
    , m_pdfs(new PdfsModel(this, m_app, m_talk, this))
    , m_history(new HistoryModel(this, m_app, m_talk, this))
    , m_panes{new Pane(0, this, m_form, m_talk, m_pages, m_find), new Pane(1, this, m_form, m_talk, m_pages, m_find)}
{
    for (Pane* pane : m_panes) {
        QJSEngine::setObjectOwnership(pane, QJSEngine::CppOwnership);
        QJSEngine::setObjectOwnership(&pane->cards(), QJSEngine::CppOwnership);
        QJSEngine::setObjectOwnership(&pane->scroll(), QJSEngine::CppOwnership);
    }
    m_app->setOtherView([this] { return asideView(); });
    m_app->follow(&DocumentViewport::toolChanged, this, [this] {
        // As there is one tray for both. What is selected over there stays
        DocumentViewport* const other = asideView();
        if (other && !m_app->isLending() && !other->hasLassoSelection() && !other->hasSelectedObjects() && !other->isTyping()) {
            m_tools->carry(view(), other);
        }
    });
    // The row of tabs is made anew. Not while a stroke begins on the other side
    m_tabsSoon.setSingleShot(true);
    m_tabsSoon.setInterval(200);
    connect(&m_tabsSoon, &QTimer::timeout, this, [this] { isWriting() ? m_tabsSoon.start() : emit tabsChanged(); });
    m_sessionSoon.setSingleShot(true);
    m_sessionSoon.setInterval(800);
    connect(&m_sessionSoon, &QTimer::timeout, this, &AppWindow::keepSession);
    m_engine->setProperty("App", QVariant::fromValue<QObject*>(this));
    m_engine->setProperty("Theme", QVariant::fromValue<QObject*>(m_theme));
    m_engine->setProperty("Tools", QVariant::fromValue<QObject*>(m_tools));
    m_engine->setProperty("Words", QVariant::fromValue<QObject*>(m_words));
    m_engine->setProperty("Ink", QVariant::fromValue<QObject*>(m_ink));
    m_engine->setProperty("Library", QVariant::fromValue<QObject*>(m_library));
    m_engine->setProperty("Shelf", QVariant::fromValue<QObject*>(m_shelf));
    m_engine->setProperty("Form", QVariant::fromValue<QObject*>(m_form));
    m_engine->setProperty("Talk", QVariant::fromValue<QObject*>(m_talk));
    m_engine->setProperty("Options", QVariant::fromValue<QObject*>(m_options));
    m_engine->setProperty("Own", QVariant::fromValue<QObject*>(m_own));
    m_engine->setProperty("Pages", QVariant::fromValue<QObject*>(m_pages));
    m_engine->setProperty("Headings", QVariant::fromValue<QObject*>(m_headings));
    m_engine->setProperty("Find", QVariant::fromValue<QObject*>(m_find));
    m_engine->setProperty("Layers", QVariant::fromValue<QObject*>(m_layers));
    m_engine->setProperty("Ocr", QVariant::fromValue<QObject*>(m_ocr));
    m_engine->setProperty("AlsoRead", QVariant::fromValue<QObject*>(m_alsoRead));
    m_engine->setProperty("Thorough", QVariant::fromValue<QObject*>(m_thorough));
    m_engine->setProperty("Remake", QVariant::fromValue<QObject*>(m_remake));
    m_engine->setProperty("Pdfs", QVariant::fromValue<QObject*>(m_pdfs));
    m_engine->setProperty("History", QVariant::fromValue<QObject*>(m_history));
    m_options->setNotebook(m_notebookOptions);
    m_engine->setIncubationController(new Piecemeal(this));
    QuickTheme::addPictures(*m_engine);
    m_engine->addImageProvider(QStringLiteral("page"), m_pages->pictures().provider());
    m_engine->addImageProvider(QStringLiteral("version"), m_history->provider());

    connect(m_app, &AppState::changed, this, &AppWindow::changed);
    connect(m_layers, &LayersModel::renamed, this, &AppWindow::layerRenamed);
    connect(&m_find->search(), &Search::noteFound, this, [this](int page, const QRectF& at) { cardsInUse()->openAt(page, at); });
    m_app->follow(&DocumentViewport::lassoSelectionChanged, this, [this] { updateSelection(); });
    m_app->follow(&DocumentViewport::objectSelectionChanged, this, [this] { updateSelection(); });
    m_app->follow(&DocumentViewport::textSelectionChanged, this, [this] { updateSelection(); });
    const auto onEach = [this](const std::function<void(CanvasItem&)>& what) {
        for (const Open& open : m_open) {
            if (open.canvas) {
                what(*open.canvas);
            }
        }
    };
    const auto look = [this, onEach] { onEach([this](CanvasItem& canvas) { applyLook(canvas); }); };
    connect(m_theme, &QuickTheme::changed, this, [this, look] {
        look();
        m_window->content()->setColor(m_theme->page());
    });
    for (const auto& setting : {Option::pdfDarkMode, Option::skipImageMasking}) {
        Settings::instance().onChange(setting, this, look);
    }
    connect(m_notebookOptions, &NotebookOptions::lookChanged, this, look);
    connect(m_notebookOptions, &NotebookOptions::paperChanged, this, [this] {
        if (view()) {
            view()->update();
            m_pages->redraw();
        }
    });
    connect(m_own, &QuickOwn::fontsChanged, this, [this, look] {
        emit m_words->fontsChanged();
        look();  // text that is in sight
        m_pages->redraw();
    });
    Settings::instance().onChange(Option::readsByItself, m_ocr, [this] { m_ocr->settingsChanged(); });
    connect(m_alsoRead, &AlsoRead::usableChanged, m_ocr, &Ocr::settingsChanged);
    connect(m_ocr, &Ocr::scriptBroken, m_alsoRead, &AlsoRead::isBroken);
    connect(m_pdfs, &PdfsModel::changed, this, &AppWindow::changed);
    Settings::instance().onChange(Option::touchGestureMode, this, [onEach] {
        onEach([](CanvasItem& canvas) {
            canvas.viewport().setTouchGestureMode(TouchGestureMode(Settings::get(Option::touchGestureMode)));
        });
    });
    Settings::instance().onChange(Option::fingerDraws, this, [onEach] {
        onEach([](CanvasItem& canvas) { canvas.viewport().setFingerDraws(Settings::get(Option::fingerDraws)); });
    });
    connect(&PenNearby::instance(), &PenNearby::arrived, this, &AppWindow::penArrived);
    connect(m_talk, &Talk::sheetChanged, this, [this] {
        updateKeys();
        if (!m_talk->isOpen()) {
            focusCanvas();
        }
    });
    connect(m_form, &FormFactor::changed, this, [this] {
        if (m_form->layout() != QLatin1String("tray")) {
            m_tools->takeUpPen();
        }
        setPanel(QString());  // it belongs to a button that may be somewhere else now
        place();
    });
    connect(m_words, &QuickWords::lookChanged, this, &AppWindow::changed);  // steps to undo are its own
    connect(m_words, &QuickWords::onChanged, this, &AppWindow::updateSelection);
    connect(m_ink, &QuickInk::openChanged, this, [this] {
        updateSelection();
        if (!m_ink->isOpen()) {
            focusCanvas();
        }
    });
    connect(m_ink, &QuickInk::corrected, this, [this] { m_pages->sayDone(tr("Corrected. The search finds it like this now.")); });
    m_sidebar = Settings::get(Option::sidebarOpen);
    m_tabsHidden = Settings::get(Option::tabsHidden);

    m_newPlace = NotesFolders::main();
    m_documents->setNewPlace([this] { return m_newPlace; });
    connect(&NotesFolders::instance(), &NotesFolders::movedByOthers, this, &AppWindow::follow);

    Settings::instance().onChange(Option::trayEdge, this, [this] { emit trayChanged(); });
    Settings::instance().onChange(Option::trayFolds, this, [this] { emit trayChanged(); });

    m_awake.setSingleShot(true);
    m_awake.setInterval(kAwakeMs);
    connect(&m_awake, &QTimer::timeout, this, [this] { keepAwake(false); });
    connect(this, &AppWindow::canvasPressed, this, [this] { keepAwake(true); });
    connect(this, &AppWindow::pageChanged, this, [this] { keepAwake(m_atNotebook); });
    Settings::instance().onChange(Option::keepAwake, this, [this] { keepAwake(m_atNotebook); });

    // Saving in the background makes the copy for 1.x on its way. This is for saving at once.
    m_documents->setUpgradeHandler([this](Document* notebook) {
        if (m_hurry) {
            return notebook->makeOldCopy();
        }
        keepOldCopy(notebook);
        return !notebook->needsOldCopy();
    });
    connect(m_documents, &DocumentManager::notebookUpgraded, this, [this](Document* notebook) {
        // Later: it may be about to be closed, or the app to go to the background
        QTimer::singleShot(0, this, [this, name = notebook->displayName(), copy = notebook->oldCopy()] {
            tellAboutUpgrade(name, copy);
        });
    });
    connect(m_documents, &DocumentManager::documentModified, this, [this](Document* notebook) {
        for (Open* open : viewsOf(notebook)) {
            open->drawnSince = true;
        }
    });
    connect(m_documents, &DocumentManager::documentSaved, this, [this] {
        keepSession();  // it may have a folder only now
        emit tabsChanged();
        emit changed();
    });
    connect(m_documents, &DocumentManager::documentAutoSaved, this, [this] {
        keepSession();
        emit changed();
    });
    connect(m_documents->autoSave(), &AutoSave::problemChanged, this, [this] {
        for (const Open& open : m_open) {
            if (open.notebook && m_documents->autoSave()->problem(open.notebook) == Document::SaveProblem::FolderGone) {
                NotesFolders::instance().look();  // somebody may have moved it
            }
        }
        emit changed();
    });

    m_pictures.setSingleShot(true);
    m_pictures.setInterval(kSlideMs + 200);  // not while the page slides
    connect(&m_pictures, &QTimer::timeout, this, &AppWindow::makePictures);

    new WheelGlide(this);

    // Qt waits 800 ms before it takes something for held. Phones have taught everybody half a second.
    QGuiApplication::styleHints()->setMousePressAndHoldInterval(500);

    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        updateShown();
        if (state == Qt::ApplicationActive) {
            return;
        }
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
        m_talk->forget();  // what is deleted goes now
        saveNow();         // the app may be ended without another word
#else
        m_documents->saveAllSoon();
#endif
    });
    // The system ends, and with it the app. Nobody can be asked any more.
    connect(qGuiApp, &QGuiApplication::commitDataRequest, this, [this] { saveNow(); }, Qt::DirectConnection);
    followOcr();
    m_app->follow(&DocumentViewport::userWarning, this, [this](const QString& text) { m_talk->say(text); });
    connect(m_app, &AppState::viewChanged, this, [this] {
        m_pdfs->look();
        if (current()) {
            lookAtPictures();
            setMeasuring(m_measures);
        }
    });
    provideActions();
}

AppWindow::~AppWindow()
{
    m_thorough->quit();
    m_ocr->quit();
    m_shelf->finish();
    m_window->content()->removeEventFilter(this);  // closing sends it events once more
    Actions::instance().setKeyWindow(nullptr);
    Actions::instance().setApp(nullptr);
    m_app->setView(nullptr);
    for (Pane* pane : m_panes) {
        pane->cards().close();
        pane->show(nullptr);
    }
    for (const Open& open : m_open) {
        if (open.canvas) {
            m_pages->leave(open.notebook);
            open.canvas->viewport().cancelPdfTileRequests();
            open.canvas->viewport().setDocument(nullptr);
            delete open.canvas;
        }
    }
    m_open.clear();
    if (m_oldCopy) {
        m_oldCopy->progress.cancel = true;
    }
    delete m_root;
    // What Loaders held is only marked for that. Without the engine it would crash, and with it the program at its end
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

bool AppWindow::start()
{
    QQmlComponent component(m_engine.get(), QUrl(QStringLiteral("qrc:/quick/ui/Main.qml")));
    m_root = qobject_cast<QQuickItem*>(component.create());
    if (!m_root) {
        qWarning() << "The UI can't be shown:" << component.errorString();
        return false;
    }
    m_canvases = m_root->findChild<QQuickItem*>(QStringLiteral("canvases"));
    connect(m_canvases, &QQuickItem::widthChanged, this, &AppWindow::place);
    connect(m_canvases, &QQuickItem::heightChanged, this, &AppWindow::place);
    place();

    QQuickWindow* content = m_window->content();
    connect(content, &QQuickWindow::sceneGraphError, this, [this](QQuickWindow::SceneGraphError, const QString& why) {
        if (std::exchange(m_cannotDraw, true)) {
            return;
        }
        qWarning() << "Qt Quick can't draw:" << why;
        // Nothing of the UI can be seen, so this is a window of the system's kind
        auto* box = new QMessageBox(QMessageBox::Critical, QStringLiteral("SpeedyNote"),
                                    tr("SpeedyNote can't draw its window."), QMessageBox::Close);
        box->setInformativeText(tr("The graphics driver may be missing or too old, or graphics may be turned off in a "
                                   "remote or virtual computer. Your notebooks are safe."));
        box->setDetailedText(why);
        box->setAttribute(Qt::WA_DeleteOnClose);
        connect(box, &QDialog::finished, this, [this] {
            saveNow();
            QCoreApplication::exit(1);
        });
        box->open();
    });
    content->setColor(m_theme->page());
    m_window->setItem(m_root, [this](const QSizeF& size) { return m_form->below(size); });
    m_form->onBelow = [this] { m_window->fit(); };
    QWindow* frame = m_window->frame();
    frame->setTitle(QStringLiteral("SpeedyNote"));
    frame->setIcon(QIcon(QStringLiteral(":/resources/icons/mainicon.svg")));
    frame->setMinimumSize(QSize(340, 340));
    if (const QScreen* screen = QGuiApplication::primaryScreen()) {
        frame->resize(screen->availableGeometry().size() * 0.89);
    }
    content->installEventFilter(this);
    if (!Settings::get(Option::welcomed)) {
        setCover(QStringLiteral("welcome"));
    }
    m_form->follow(content);
    m_shelf->readDeleted();
    PlatformServices::instance().windowShown(frame);
    if (content != frame) {
        PlatformServices::instance().windowShown(content);
    }
    connect(&Actions::instance(), &Actions::colorsWanted, this, [this] {
        if (m_atNotebook && m_cover.isEmpty() && !m_talk->isOpen()) {
            emit colorsWanted();
        }
    });
    colorTitleBar();
    connect(m_theme, &QuickTheme::changed, this, &AppWindow::colorTitleBar);
    connect(m_form, &FormFactor::changed, this, &AppWindow::colorTitleBar);
    connect(this, &AppWindow::pageChanged, this, &AppWindow::colorTitleBar);
    connect(this, &AppWindow::coverChanged, this, &AppWindow::colorTitleBar);
    connect(this, &AppWindow::tabsHiddenChanged, this, &AppWindow::colorTitleBar);
    m_window->show();
#ifdef Q_OS_ANDROID
    if (Settings::get(Option::fillsScreen)) {
        frame->setWindowStates(frame->windowStates() | Qt::WindowFullScreen);  // (show() has set its own)
    }
#endif
    connect(frame, &QWindow::windowStateChanged, this, [this] {
        emit fullScreenChanged();
#ifdef Q_OS_ANDROID
        if (!m_quitting && !(m_window->frame()->windowStates() & Qt::WindowMinimized)) {
            Settings::set(Option::fillsScreen, fillsScreen());
        }
#endif
    });
    Actions::instance().setApp(m_app);
    Actions::instance().setKeyWindow(content);
    updateKeys();
    updateShown();
    if (CanvasChoice::takeCrashNotice()) {
        m_talk->tell(tr("Drawing without the GPU"),
                     tr("SpeedyNote ended unexpectedly last time, just as it began to draw with the graphics processor (GPU). "
                        "It now uses the main processor (CPU) instead, which works everywhere but can be slower.\n\n"
                        "The GPU can be tried again in Settings, About."));
    }
    PlatformServices* system = &PlatformServices::instance();
    connect(system, &PlatformServices::fileComing, this, [this] { m_filesComing.append(m_talk->beginWork(tr("Getting the file"))); });
    connect(system, &PlatformServices::fileGiven, this, [this](const QString& path) {
        endFileComing();
        if (path.isEmpty()) {
            m_talk->tell(tr("The file can't be opened"), tr("The other app didn't give it to SpeedyNote."));
        } else {
            openFile(path, true);
        }
    });
    connect(system, &PlatformServices::filePicked, this, &AppWindow::endFileComing);
    return true;
}

void AppWindow::endFileComing()
{
    if (!m_filesComing.isEmpty()) {
        m_talk->endWork(m_filesComing.takeFirst());
    }
}

void AppWindow::raise()
{
    QWindow* frame = m_window->frame();
    if (frame->windowStates() & Qt::WindowMinimized) {
        frame->setWindowStates(frame->windowStates() & ~Qt::WindowMinimized);
    }
    frame->raise();
    frame->requestActivate();
}

QQuickItem* AppWindow::root() const { return m_root; }

/// As what is below it, so that both are one
void AppWindow::colorTitleBar()
{
    const bool notebook = m_atNotebook && m_cover.isEmpty();
    const bool tabs = m_form->layout() == QLatin1String("tray") && !m_tabsHidden;
    const QColor color = !notebook ? m_theme->page() : tabs ? m_theme->bar() : m_theme->around();
    PlatformServices::instance().colorTitleBar(m_window->frame(), color, m_theme->text());
}

bool AppWindow::canKeepAwake() { return PlatformServices::instance().canKeepAwake(); }

void AppWindow::keepAwake(bool on)
{
    on = on && canKeepAwake() && Settings::get(Option::keepAwake);
    if (on != m_isAwake) {
        m_isAwake = on;
        PlatformServices::instance().keepAwake(on);
    }
    if (on) {
        m_awake.start();
    } else {
        m_awake.stop();
    }
}

void AppWindow::tick() { PlatformServices::instance().tick(); }

bool AppWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_window->content() && event->type() == QEvent::Close && !m_closing) {
        event->ignore();
        quit();
        return true;
    }
    return false;
}

// ============================================================================
// Pages
// ============================================================================

void AppWindow::showLauncher()
{
    if (!m_atNotebook) {
        return;
    }
    if (DocumentViewport* now = view()) {
        now->settleEdits();
    }
    keepPositions();
    m_atNotebook = false;
    setPanel(QString());
    keepSession();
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
    if (!current()) {
        show(m_current);  // comes back here once it is loaded
        return;
    }
    m_atNotebook = true;
    place();  // the other pane loads its notebook now
    keepSession();
    updateShown();
    emit pageChanged();
    focusCanvas();
}

/// The launcher looks up notebooks only while it is seen.
void AppWindow::updateShown()
{
    const bool shown = !m_atNotebook;
    const bool watched = shown && m_window->frame()->isVisible() && QGuiApplication::applicationState() == Qt::ApplicationActive;
    m_library->setShown(shown);
    if (watched && !m_watching) {
        NotesFolders::instance().look();
    }
    m_watching = watched;
    NotesFolders::instance().setWatching(watched);
}

/// While something else is in front, keys do nothing to the notebook.
void AppWindow::updateKeys() { Actions::instance().setPaused(m_talk->isOpen() || !m_cover.isEmpty()); }

void AppWindow::setCover(const QString& name)
{
    if (m_cover != name) {
        m_cover = name;
        setPanel(QString());
        updateKeys();
        emit coverChanged();
        if (m_cover.isEmpty()) {
            focusCanvas();
        }
    }
}

void AppWindow::openSettings(const QString& part)
{
    if (DocumentViewport* now = view()) {
        now->commitInlineTextEdit();
    }
    setPart(part);
    setCover(QStringLiteral("settings"));
}

void AppWindow::closeCover()
{
    if (m_cover == QLatin1String("welcome")) {
        Settings::set(Option::welcomed, true);
    }
    setCover(QString());
}

void AppWindow::setPart(const QString& part)
{
    if (m_part != part) {
        m_part = part;
        setPanel(QString());
        emit coverChanged();
    }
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

bool AppWindow::canFillScreen()
{
#if defined(Q_OS_IOS)
    return false;  // it always does
#else
    return true;
#endif
}

bool AppWindow::fillsScreen() const { return m_window->frame()->windowStates() & Qt::WindowFullScreen; }

void AppWindow::setTabsHidden(bool hidden)
{
    if (m_tabsHidden != hidden) {
        m_tabsHidden = hidden;
        Settings::set(Option::tabsHidden, hidden);
        emit tabsHiddenChanged();
        place();  // the lower pane can have a tab row too
    }
}

void AppWindow::setSidebarOpen(bool open)
{
    if (m_sidebar != open) {
        m_sidebar = open;
        if (m_form->isRoomy()) {
            Settings::set(Option::sidebarOpen, open);  // where it only covers the page it isn't kept
        }
        emit sidebarChanged();
    }
}

bool AppWindow::back()
{
    // (a menu of the overview lies on it, and that is a sheet)
    if (m_talk->isOpen() && m_panel != QLatin1String("between")) {
        m_talk->close();
        return true;
    }
    if (!m_panel.isEmpty()) {
        setPanel(QString());
        return true;
    }
    if (!m_cover.isEmpty()) {
        if (m_form->isNarrow() && !m_part.isEmpty()) {
            setPart(QString());
        } else {
            closeCover();
        }
        return true;
    }
    if (m_atNotebook) {
        if (m_words->isOn()) {
            m_words->done();
            return true;
        }
        if (m_ink->isOpen()) {
            m_ink->cancel();
            return true;
        }
        if (!cardsInUse()->wanted().isEmpty()) {
            cardsInUse()->stopWaiting();
            return true;
        }
        if (cardsInUse()->isOpen()) {
            cardsInUse()->close();
            return true;
        }
        if (view() && view()->handleEscapeKey()) {
            return true;
        }
        if (m_find->isOpen()) {
            m_find->setOpen(false);
            focusCanvas();
            return true;
        }
        if (m_pages->isPicking()) {
            m_pages->stopPicking();
            return true;
        }
        if (m_sidebar && !m_form->isRoomy()) {
            setSidebarOpen(false);
            return true;
        }
        showLauncher();
        return true;
    }
    if (m_library->isPicking()) {
        m_library->stopPicking();
        return true;
    }
    return m_library->up(m_form->isNarrow());
}

// ============================================================================
// Notebooks
// ============================================================================

AppWindow::Open* AppWindow::current()
{
    return const_cast<Open*>(std::as_const(*this).current());
}

const AppWindow::Open* AppWindow::current() const
{
    return m_current >= 0 && m_open[size_t(m_current)].canvas ? &m_open[size_t(m_current)] : nullptr;
}

DocumentViewport* AppWindow::view() const { return current() ? &current()->canvas->viewport() : nullptr; }

int AppWindow::indexOf(const Document* notebook) const
{
    int found = -1;
    for (size_t i = 0; i < m_open.size(); ++i) {
        if (m_open[i].notebook == notebook && (found < 0 || int(i) == m_current || (m_open[i].shown && found != m_current))) {
            found = int(i);
        }
    }
    return found;
}

std::vector<AppWindow::Open*> AppWindow::viewsOf(const Document* notebook)
{
    std::vector<Open*> views;
    for (Open& open : m_open) {
        if (notebook && open.notebook == notebook) {
            views.push_back(&open);
        }
    }
    return views;
}

/// What is being typed becomes part of it.
void AppWindow::commitWords(const Document* notebook)
{
    for (const Open* open : viewsOf(notebook)) {
        open->canvas->viewport().settleEdits();
    }
}

/// Of its views, the one in use says where the user is.
void AppWindow::keepPosition(Document* notebook)
{
    if (const int index = indexOf(notebook); index >= 0) {
        Notebooks::keepPosition(*notebook, m_open[size_t(index)].canvas->viewport());
    }
}

QStringList AppWindow::tabs() const
{
    QStringList names;
    for (const Open& open : m_open) {
        names += open.notebook ? open.notebook->displayName() : open.name;
    }
    return names;
}

void AppWindow::applyLook(CanvasItem& canvas)
{
    DocumentViewport& view = canvas.viewport();
    view.setDarkMode(m_theme->dark());
    view.setAroundColor(m_theme->around());
    const DarkMode mode = Notebooks::darkMode(view.document(), true);
    view.setPaperDarkModeEnabled(mode.paper);
    view.setPdfDarkModeEnabled(mode.pdf);
    view.setSkipImageMasking(Notebooks::invertsImages(view.document()));
    if (Document* const notebook = view.document()) {
        notebook->setDarkMode(Notebooks::darkMode(notebook, m_theme->dark()));
    }
    view.update();
    if (current() && current()->canvas == &canvas) {
        lookAtPictures();
    }
}

/// A device without a pen, where nobody has decided yet what a finger does
bool AppWindow::mayOfferFinger() const
{
    return !Settings::get(Option::penSeen) && !Settings::has(Option::fingerDraws) && !Settings::get(Option::fingerOffered);
}

void AppWindow::fingerScribbles()
{
    const QString tool = m_tools->tool();
    if (!mayOfferFinger() || (tool != QLatin1String("pen") && tool != QLatin1String("marker"))
        || TouchGestureMode(Settings::get(Option::touchGestureMode)) == TouchGestureMode::Disabled) {
        return;
    }
    Settings::set(Option::fingerOffered, true);
    m_talk->offer(tr("Do you want to write with a finger? Two fingers move the page then."), tr("Write"),
                  [] { Settings::set(Option::fingerDraws, true); });
}

void AppWindow::penArrived()
{
    Settings::set(Option::penSeen, true);
    if (!Settings::get(Option::fingerDraws) || m_fingerStays) {
        return;
    }
    Settings::set(Option::fingerDraws, false);
    // Whoever wants both says so once, until the app is closed
    m_talk->offer(tr("A pen is here: one finger moves the page again."), tr("Keep writing with it"), [this] {
        m_fingerStays = true;
        Settings::set(Option::fingerDraws, true);
    });
}

/// Small pictures of pages look like the pages.
void AppWindow::lookAtPictures()
{
    const Document* notebook = current()->notebook;
    const PagePicture::Look look{Notebooks::darkMode(notebook, m_theme->dark()), Notebooks::invertsImages(notebook)};
    if (m_pages->pictures().setLook(look)) {
        m_pages->redraw();
    }
}

void AppWindow::add(Document* notebook, bool isNew)
{
    Open open;
    open.side = side();
    const int at = insert(open);
    equip(m_open[size_t(at)], notebook, isNew);
    show(at);
}

/// Gives a tab its notebook, and that a canvas.
void AppWindow::equip(Open& open, Document* notebook, bool isNew)
{
    auto* canvas = new CanvasItem(m_canvases);
    canvas->setVisible(false);
    canvas->setSize(m_areas[open.side].isValid() ? m_areas[open.side].size() : m_canvases->size());
    DocumentViewport& view = canvas->viewport();
    view.followTools();
    view.setCoveredAtTop(m_covered);
    view.setSelectsAnything(true);
    view.setTouchGestureMode(TouchGestureMode(Settings::get(Option::touchGestureMode)));
    view.setFingerDraws(Settings::get(Option::fingerDraws));
    view.watchForScribbles(mayOfferFinger());
    view.setDocument(notebook);
    m_words->add(canvas);
    m_panes[open.side]->cards().add(canvas);
    applyLook(*canvas);
    open.notebook = notebook;
    open.canvas = canvas;

    connect(canvas, &CanvasItem::touchedAside, this, [this] {
        m_form->touched();
        setPanel(QString());
    });
    connect(canvas, &CanvasItem::pressed, this, [this, canvas] {
        if (canvas->isAside()) {
            for (size_t i = 0; i < m_open.size(); ++i) {
                if (m_open[i].canvas == canvas) {
                    m_byPress = true;
                    setSide(m_open[i].side);
                    m_byPress = false;
                    break;
                }
            }
        }
        m_form->touched();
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
    connect(canvas, &CanvasItem::shownMoved, this, &AppWindow::updateSelection);
    connect(&view, &DocumentViewport::fingerScribbles, this, &AppWindow::fingerScribbles, Qt::QueuedConnection);
    connect(&view, &DocumentViewport::zoomRefused, this, [this, view = QPointer<DocumentViewport>(&view)] {
        m_talk->offer(tr("The zoom is locked."), tr("Unlock"), [view] {
            if (view) {
                view->setZoomLocked(false);
            }
        });
    }, Qt::QueuedConnection);
    connect(&view, &DocumentViewport::layersShownChanged, this, [this] { m_sessionSoon.start(); });
    connect(canvas, &CanvasItem::textRequested, this, [this, canvas](const QString& title, const QString& label) {
        m_talk->askForText(title, label, QString(), [canvas = QPointer<CanvasItem>(canvas)](int button, const QString& text) {
            if (canvas) {
                canvas->answerText(button < 0 ? QString() : text);
            }
        });
    });
    connect(&view, &DocumentViewport::addPageRequested, this, [this, canvas] {
        canvas->viewport().session()->appendPage();
        emit changed();
    });

    // Where it begins depends on the size of the view, which it has now
    const bool atOrigin = notebook->isEdgeless() && (isNew || notebook->edgelessLastPosition().isNull());
    const bool atTop = !notebook->isEdgeless() && notebook->lastAccessedPage <= 0
        && view.pageLayout().flow != PageLayout::Flow::Single;
    QTimer::singleShot(0, canvas, [this, canvas, atOrigin, atTop] {
        DocumentViewport& view = canvas->viewport();
        if (atOrigin) {
            view.setPanOffset(QPointF(-100, -100));
        } else if (atTop) {
            view.setPanOffset(QPointF(view.panOffset().x(), -m_covered / view.zoomLevel()));
        }
    });
}

void AppWindow::show(int index)
{
    if (index >= 0 && !m_open[size_t(index)].canvas && sayIfMoving(m_open[size_t(index)].path)) {
        return;
    }
    if (DocumentViewport* before = view(); before && index != m_current) {
        before->settleEdits();
    }
    if (index != m_current) {
        setPanel(QString());  // a menu of the canvas belongs to the one before
    }
    if (index >= 0 && !m_open[size_t(index)].canvas && !load(index)) {
        return;  // it is gone, and another one is shown
    }
    const int sideBefore = side();
    DocumentViewport* const from = view();
    if (current() && index != m_current) {
        keepLayers(*current());
    }
    m_current = index;
    if (index >= 0) {
        for (Open& open : m_open) {
            open.shown = open.side == side() ? &open == &m_open[size_t(index)] : open.shown;
        }
        m_open[size_t(index)].used = ++m_uses;
        takeLayers(m_open[size_t(index)]);
        if (from && from != view() && side() != sideBefore && !m_app->isLending()) {
            m_tools->carry(from, view());
        }
    }
    place();
    m_app->setView(view());
    if (view() && m_form->layout() != QLatin1String("tray")) {
        m_tools->takeUpPen();
    }
    updateSelection();
    side() != sideBefore ? m_sessionSoon.start() : keepSession();  // that one may be on the way to writing
    m_byPress ? m_tabsSoon.start() : emit tabsChanged();
    emit panesChanged();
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

/// Where it is, or the PDF if it has no file yet
QString AppWindow::pathOf(const Open& open) const
{
    const QString path = open.notebook ? m_documents->documentPath(open.notebook) : open.path;
    return path.isEmpty() && open.notebook ? open.notebook->pdfPath() : path;
}

/// A tab of the last time, which nobody has looked at so far. False if it can't be opened;
/// then it is no tab any more.
bool AppWindow::load(int index)
{
    const QString path = m_open[size_t(index)].path;
    // The other pane may have it
    for (const Open& open : m_open) {
        if (open.notebook && PlaceNames::isSamePath(pathOf(open), path)) {
            equip(m_open[size_t(index)], open.notebook, false);
            return true;
        }
    }
    QString problem;
    Document* notebook = m_documents->loadDocument(path, &problem);
    if (!notebook) {
        const int before = m_current;
        m_open.erase(m_open.begin() + index);
        m_current = before > index ? before - 1 : before;
        m_talk->tell(tr("This can't be opened"),
                     QDir::toNativeSeparators(path) + (problem.isEmpty() ? QString() : QStringLiteral("\n\n") + problem));
        if (before == index) {
            show(-1);  // the launcher, rather than one after the other until something opens
            m_current = m_open.empty() ? -1 : 0;
        }
        keepSession();
        emit tabsChanged();
        return false;
    }
    if (notebook->name.isEmpty()) {
        notebook->name = QFileInfo(path).completeBaseName();
    }
    equip(m_open[size_t(index)], notebook, false);
    if (const int recovered = notebook->recoveredPageCount(); recovered > 0) {
        m_talk->tell(tr("Pages recovered"),
                     tr("SpeedyNote was closed unexpectedly before this notebook was saved. "
                        "%n page(s) were recovered and added at the end.", nullptr, recovered));
    }
    if (const QString setAside = notebook->setAsideFile(); !setAside.isEmpty()) {
        m_talk->tell(tr("Also changed by SpeedyNote 1.x"),
                     tr("An older SpeedyNote has saved into this notebook after it was changed to the new format. "
                        "What it changed on pages is here. Its list of pages was kept in the folder of the notebook as\n%1\n\n"
                        "Please use SpeedyNote 2 for this notebook on all your devices.").arg(setAside));
    }
    return true;
}

void AppWindow::setTab(int index)
{
    if (index >= 0 && index < int(m_open.size())) {
        show(index);
    }
}

void AppWindow::openNotebook(const QString& path) { openNotebook(path, false); }

/// What is written meanwhile would stay behind
bool AppWindow::sayIfMoving(const QString& path)
{
    if (!m_shelf->isMoving(path)) {
        return false;
    }
    m_talk->say(tr("\"%1\" is being moved. It can be opened when that is done.").arg(PlaceNames::shown(QString(), path)));
    return true;
}

void AppWindow::openNotebook(const QString& path, bool again)
{
    if (indexOfPath(path) < 0 && sayIfMoving(path)) {
        return;
    }
    const QFileInfo file(path);
    if (!file.exists()) {
        m_talk->ask(tr("Not found"), tr("There is no notebook here any more:\n%1").arg(QDir::toNativeSeparators(path)),
                    {tr("Remove from the list"), tr("Keep")}, [path](int button) {
                        if (button == 0) {
                            NotebookLibrary::instance()->removeFromRecent(path);
                        }
                    });
        return;
    }
    if (file.suffix().compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0) {
        // What was written on it the last time is where the user expects it
        if (const QString notes = DocumentManager::notebookOf(path); !notes.isEmpty() && !again) {
            const bool open = indexOfPath(notes) >= 0;
            openNotebook(notes);
            if (!open) {
                m_talk->offer(tr("You have written on this PDF before, in \"%1\"").arg(name()), tr("Start a new one"), [this, path] {
                    openNotebook(path, true);
                });
            }
            return;
        }
        // Nothing is written on it yet, but it is open
        for (int i = 0; !again && i < int(m_open.size()); ++i) {
            if (PlaceNames::isSamePath(pathOf(m_open[size_t(i)]), path)) {
                show(i);
                return;
            }
        }
        m_newPlace = m_library->newPlace();
    } else {
        const QString id = Document::peekBundleId(path);
        // If it is in two tabs: in the one that is in use, or else one that is seen
        std::vector<size_t> order(m_open.size());
        std::iota(order.begin(), order.end(), size_t(0));
        std::stable_sort(order.begin(), order.end(), [this](size_t a, size_t b) {
            const auto rank = [this](size_t i) { return int(i) == m_current ? 0 : m_open[i].side == side() ? 1 : m_open[i].shown ? 2 : 3; };
            return rank(a) < rank(b);
        });
        for (const size_t i : order) {
            const Open& open = m_open[i];
            // Copies made with a file manager have the same id
            if (open.notebook ? !id.isEmpty() && open.notebook->id == id
                                    && PlaceNames::isSamePath(m_documents->documentPath(open.notebook), path)
                              : PlaceNames::isSamePath(open.path, path)) {
                show(int(i));
                return;
            }
        }
    }
    show(insert({file.absoluteFilePath(), file.completeBaseName(), nullptr, nullptr, true, side()}));
}

void AppWindow::openFile(const QString& given, bool temporary)
{
    // From the command line of 1.x: a notebook that isn't there yet
    const QLatin1String toCreate("--create-new|");
    const QString path = given.startsWith(toCreate) ? given.mid(toCreate.size()) : given;
    const QFileInfo file(path);
    if (file.suffix().compare(QLatin1String("snbx"), Qt::CaseInsensitive) != 0 || !file.exists()) {
        openNotebook(path);
        return;
    }
    m_shelf->import({file.absoluteFilePath()}, temporary);
}

// ----- What was open the last time -----

void AppWindow::keepSession()
{
    if (m_quitting) {
        return;
    }
    QStringList paths;
    int active = 0, first = 0, other = 0;
    const int seen = shownOn(1 - side());
    for (size_t i = 0; i < m_open.size(); ++i) {
        const Open& open = m_open[i];
        QString path = open.notebook ? m_documents->documentPath(open.notebook) : open.path;
        if (path.isEmpty() && open.notebook) {
            path = open.notebook->pdfPath();  // only read so far
        }
        if (int(i) == m_current) {
            active = int(paths.size());
        }
        if (int(i) == seen) {
            other = int(paths.size());
        }
        if (!path.isEmpty()) {
            paths += QFileInfo(path).absoluteFilePath();
            first += open.side == 0 ? 1 : 0;
        }
    }
    QStringList panes;
    if (first > 0 && first < paths.size() && seen >= 0) {
        panes = {QString::number(first), QString::number(other), m_stacked ? QStringLiteral("stacked") : QStringLiteral("beside"),
                 QString::number(m_share, 'f', 4)};
        // A notebook remembers one place, and this may be another one
        if (const Open& there = m_open[size_t(seen)]; current() && there.canvas && there.notebook == current()->notebook) {
            const DocumentViewport& at = there.canvas->viewport();
            panes += there.notebook->isEdgeless() ? QStringLiteral("%1,%2").arg(at.panOffset().x()).arg(at.panOffset().y())
                                                  : QString::number(at.currentPageIndex());
            // Layers that only one of them shows, first of this one
            for (const DocumentViewport* view : {static_cast<const DocumentViewport*>(this->view()), &at}) {
                QStringList layers;
                for (auto it = view->layersShown().cbegin(); it != view->layersShown().cend(); ++it) {
                    layers += QString::fromLatin1(QUrl::toPercentEncoding(it.key())) + (it.value() ? QLatin1String("=1") : QLatin1String("=0"));
                }
                layers.sort();
                panes += layers.join(QLatin1Char(' '));
            }
        }
    }
    const Settings::Together together;
    Settings::set(Option::lastPanes, panes);
    Settings::set(Option::lastOpenTabs, paths);
    Settings::set(Option::lastActiveTab, qMin(active, qMax(0, int(paths.size()) - 1)));
    Settings::set(Option::lastWasOpen, m_atNotebook);
}

void AppWindow::restoreTabs()
{
    if (!Settings::get(Option::restoreTabs) || !m_open.empty()) {
        return;
    }
    const QStringList paths = Settings::get(Option::lastOpenTabs);
    const int active = Settings::get(Option::lastActiveTab);
    const bool atNotebook = Settings::get(Option::lastWasOpen);
    const bool crashed = Settings::get(Option::openingTabs);
    QHash<QString, QString> names;
    for (const NotebookInfo& book : NotebookLibrary::instance()->recentNotebooks()) {
        names.insert(book.bundlePath, book.displayName());
    }
    int current = 0;
    for (int i = 0; i < paths.size(); ++i) {
        if (i == active) {
            current = int(m_open.size());
        }
        QString path = paths[i];
        if (path.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive)) {
            if (const QString notes = DocumentManager::notebookOf(path); !notes.isEmpty()) {
                path = notes;  // written on it since
            }
        }
        if (QFileInfo::exists(path)) {
            m_open.push_back({path, names.value(path, QFileInfo(path).completeBaseName()), nullptr, nullptr, true});
            m_open.back().was = i;
        }
    }
    if (m_open.empty()) {
        return;
    }
    restorePanes();
    m_current = qMin(current, int(m_open.size()) - 1);
    emit tabsChanged();
    // If opening it is what crashed, the user decides whether to try it again
    if (!atNotebook || crashed) {
        Settings::remove(Option::openingTabs);
        return;
    }
    Settings::set(Option::openingTabs, true);
    Settings::sync();
    show(m_current);
    QTimer::singleShot(kOpenedMs, this, [] { Settings::remove(Option::openingTabs); });
}

void AppWindow::newNotebook(bool edgeless)
{
    m_newPlace = m_library->newPlace();
    Document* notebook = edgeless ? m_documents->createEdgelessDocument() : m_documents->createDocument();
    if (notebook) {
        Notebooks::usePaper(*notebook);
        add(notebook, true);
    }
}

void AppWindow::openPdf()
{
    PlatformServices::instance().pickPdf(
        tr("Write on a PDF"), Settings::folder(Option::lastOpenFolder, QDir::homePath()),
        [self = QPointer<AppWindow>(this)](const QString& file, const QString& folder) {
            if (!folder.isEmpty()) {
                Settings::set(Option::lastOpenFolder, folder);
            }
            if (self) {
                self->openNotebook(file);
            }
        });
}

/// Its canvas goes away, and what isn't saved is lost with the last one.
void AppWindow::drop(int index)
{
    Open open = m_open[size_t(index)];
    const auto beside = [this, &open](int i) { return i >= 0 && i < int(m_open.size()) && m_open[size_t(i)].side == open.side; };
    const int neighbour = beside(index + 1) ? index + 1 : beside(index - 1) ? index - 1 : -1;
    if (open.shown && neighbour >= 0) {
        m_open[size_t(neighbour)].shown = true;
    }
    int next = index != m_current ? m_current : neighbour >= 0 ? neighbour : shownOn(1 - open.side);
    m_open.erase(m_open.begin() + index);
    m_current = next > index ? next - 1 : next;
    if (open.canvas) {
        release(open);
    }
}

void AppWindow::release(Open& open)
{
    const std::vector<Open*> views = viewsOf(open.notebook);
    const bool last = std::none_of(views.cbegin(), views.cend(), [&open](const Open* other) { return other->canvas != open.canvas; });
    m_panes[open.side]->cards().leave(open.canvas);
    if (m_panes[open.side]->canvas() == open.canvas) {
        m_panes[open.side]->show(nullptr);
    }
    if (!last) {
        if (&open.canvas->viewport() == m_app->view()) {
            m_app->setView(nullptr);
        }
        open.canvas->viewport().cancelPdfTileRequests();
        open.canvas->viewport().setDocument(nullptr);
        delete std::exchange(open.canvas, nullptr);
        const Document* const notebook = std::exchange(open.notebook, nullptr);
        if (const std::vector<Open*> left = viewsOf(notebook); left.size() == 1 && left.front()->canvas) {
            left.front()->canvas->viewport().setLayersShown({});  // alone, it shows what the notebook says
        }
        return;
    }
    if (const QString path = m_documents->documentPath(open.notebook);
        !path.isEmpty() && open.drawnSince && !m_documents->isDiscarded(open.notebook)) {
        if (const QPixmap picture = Notebooks::preview(*open.notebook, open.canvas->canvasDpr()); !picture.isNull()) {
            NotebookLibrary::instance()->saveThumbnail(path, picture);
        }
    }
    if (&open.canvas->viewport() == m_app->view() || m_current < 0) {
        m_app->setView(nullptr);
    }
    m_pages->leave(open.notebook);
    open.canvas->viewport().cancelPdfTileRequests();
    open.canvas->viewport().setDocument(nullptr);
    delete std::exchange(open.canvas, nullptr);
    m_documents->closeDocument(std::exchange(open.notebook, nullptr));
}

/// It is saved.
void AppWindow::finish(Document* notebook)
{
    if (indexOf(notebook) < 0) {
        return;
    }
    setPanel(QString());
    for (int i = int(m_open.size()) - 1; i >= 0; --i) {
        if (m_open[size_t(i)].notebook == notebook) {
            drop(i);
        }
    }
    showNext();
}

/// After tabs were closed
void AppWindow::showNext()
{
    if (m_atNotebook || m_current < 0) {
        show(m_current);
        return;
    }
    // From the launcher: the next one can wait until somebody wants to see it
    place();
    m_app->setView(view());
    keepSession();
    emit tabsChanged();
}

void AppWindow::closeTab(int index)
{
    if (index < 0 || index >= int(m_open.size())) {
        return;
    }
    const Open& open = m_open[size_t(index)];
    if (!open.notebook || viewsOf(open.notebook).size() > 1) {
        if (open.notebook) {
            open.canvas->viewport().settleEdits();  // the notebook stays open in the other tab
            setPanel(QString());
        }
        const bool inUse = index == m_current;
        const bool seen = open.shown;
        drop(index);
        if ((inUse || seen) && m_atNotebook) {
            show(m_current);
        } else {
            place();
            keepSession();
            emit tabsChanged();
        }
        return;
    }
    open.canvas->viewport().settleEdits();
    keepPosition(open.notebook);
    saveFirst(open.notebook, [this, notebook = open.notebook](bool lost) {
        if (lost) {
            m_documents->discardChanges(notebook);
        }
        finish(notebook);
    });
}

/// For the launcher, of what has changed since.
void AppWindow::makePictures()
{
    for (Open& open : m_open) {
        const QString path = open.notebook ? m_documents->documentPath(open.notebook) : QString();
        if (open.drawnSince && !path.isEmpty()) {
            if (const QPixmap picture = Notebooks::preview(*open.notebook, open.canvas->canvasDpr()); !picture.isNull()) {
                NotebookLibrary::instance()->saveThumbnail(path, picture);
            }
            for (Open* view : viewsOf(open.notebook)) {
                view->drawnSince = false;
            }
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
bool AppWindow::canPaste() const
{
    return !isReadOnly() && (m_app->canPasteStrokes() || m_app->canPasteObjects() || m_tools->canPastePicture());
}
bool AppWindow::isReadOnly() const { return m_app->isReadOnly(); }
bool AppWindow::isWriting() const { return current() && current()->canvas->isWriting(); }
bool AppWindow::isMoving() const { return current() && current()->canvas->isMoving(); }

QString AppWindow::path() const { return current() ? m_documents->documentPath(current()->notebook) : QString(); }
QString AppWindow::name() const { return tabs().value(m_current); }

void AppWindow::updateSelection()
{
    QRectF now;
    QVariantMap what;
    if (const DocumentViewport* in = view()) {
        if (in->hasLassoSelection()) {
            now = in->lassoSelectionBounds();
            what.insert(QStringLiteral("kind"), QStringLiteral("strokes"));
            if (in->selectedShape() != Shape::Kind::None) {
                what.insert(QStringLiteral("shape"), Shape::nameOf(in->selectedShape()));
                what.insert(QStringLiteral("width"), in->selectedShapeWidth());
            }
        } else if (in->hasSelectedObjects() && !m_words->isOn()) {
            now = in->selectedObjectsBounds();
            what.insert(QStringLiteral("kind"), QStringLiteral("objects"));
            if (const auto& objects = in->selectedObjects(); objects.size() == 1) {
                what.insert(QStringLiteral("type"), objects.first()->type());
                if (const auto* image = dynamic_cast<const ImageObject*>(objects.first())) {
                    what.insert(QStringLiteral("keepsShape"), image->maintainAspectRatio);
                } else if (const auto* link = dynamic_cast<const LinkObject*>(objects.first())) {
                    what.insert(QStringLiteral("marked"), !link->region.isEmpty());
                    what.insert(QStringLiteral("style"), int(link->region.style));
                    what.insert(QStringLiteral("things"), link->filledSlotCount());
                    what.insert(QStringLiteral("adjusting"), in->isAdjustingHighlight());
                    what.insert(QStringLiteral("words"), !link->description.isEmpty());
                }
            }
        } else if (in->hasTextSelection()) {
            now = in->textSelectionBounds();
            what.insert(QStringLiteral("kind"), QStringLiteral("text"));
            what.insert(QStringLiteral("ink"), in->selectedInk().has_value());
        }
        now = now.isEmpty() ? QRectF() : now.translated(current()->canvas->mapToScene(QPointF()));
    }
    m_ink->look(view() ? current()->canvas->mapToScene(QPointF()) : QPointF());
    if (m_selection != now || m_selected != what) {
        m_selection = now;
        m_selected = what;
        emit selectionChanged();
    }
}

void AppWindow::run(const QString& action) { Actions::instance().run(action); }

void AppWindow::setShapeWidth(qreal width)
{
    if (view()) {
        view()->setSelectedShapeWidth(width);
        updateSelection();
    }
}

void AppWindow::recolorSelection(const QColor& color)
{
    if (view() && view()->selectedLink()) {
        cardsInUse()->recolor(color);
    } else if (view()) {
        view()->recolorLassoSelection(color);
    }
}

void AppWindow::clearSelection()
{
    if (view()) {
        view()->putDownSelection();
        if (view()->hasTextSelection()) {
            view()->handleEscapeKey();
        }
    }
}

void AppWindow::focusCanvas()
{
    if (m_atNotebook && !m_talk->isOpen() && m_cover.isEmpty() && current()) {
        current()->canvas->focusCanvas();
    }
}

void AppWindow::setCovered(qreal pixels)
{
    if (m_covered != pixels) {
        m_covered = pixels;
        place();
        emit coveredChanged();
    }
}

void AppWindow::goToPage(int number)
{
    if (isPaged()) {
        view()->scrollToPage(qBound(1, number, pageCount()) - 1);
    }
}

void AppWindow::removePen(int index)
{
    const QList<FavoriteTool> before = ToolState::instance().favorites();
    if (index >= 0 && index < before.size() && before.size() > 1) {
        ToolState::instance().removeFavorite(index);
        m_tools->takeUpPen();
        m_talk->say(tr("Pen removed"), [before] { ToolState::instance().setFavorites(before); });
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
    // Those that only this window has. The user's keys for them are kept until they are here.
    ShortcutManager* shortcuts = ShortcutManager::instance();
    shortcuts->registerAction(QStringLiteral("view.pens_at_edge"), QString(), tr("Pens at the Edge, or Tabs and Tray"), tr("View"));
    shortcuts->registerAction(QStringLiteral("tool.straight"), QString(), tr("Straight Lines"), tr("Tools"));
    QuickWords::registerActions();
    QuickCards::registerActions();
    for (int i = 0; i < 6; ++i) {
        const QString id = QStringLiteral("tool.finished_pen_%1").arg(i + 1);
        shortcuts->registerAction(id, QString::number(i + 1), tr("Finished Pen %1").arg(i + 1), tr("Tools"));
        m_app->provide(id, [this, i] {
            if (m_atNotebook) {
                m_tools->pickPen(i);
            }
        });
    }
    provide("tool.straight", [this] { m_tools->setStraight(!m_tools->isStraight()); });
    provide("view.pens_at_edge", [] {
        const bool pens = Settings::get(Option::layout) == QLatin1String("pens");
        Settings::set(Option::layout, pens ? QStringLiteral("tray") : QStringLiteral("pens"));
    });
    m_app->provide(QStringLiteral("view.left_sidebar"), [this] {
        if (m_atNotebook) {
            setSidebarOpen(!m_sidebar);
        }
    }, [this] { return m_sidebar; });
    provideNotebookActions();
    providePaneActions();
    provide("app.settings", [this] { openSettings(); });
    provide("app.about", [this] { openSettings(QStringLiteral("about")); });
    provide("app.keyboard_shortcuts", [this] { openSettings(QStringLiteral("keys")); });
    provide("navigation.escape", [this] {
        const QQuickItem* focus = m_window->content()->activeFocusItem();
        if (m_atNotebook && m_panel.isEmpty() && current() && focus
            && focus != current()->canvas && !current()->canvas->isAncestorOf(focus)) {
            focusCanvas();  // from a button that was reached with keys
        } else if (!back()) {
            showNotebook();
        }
    });
    provide("file.new_paged", [this] { newNotebook(false); });
    provide("file.new_edgeless", [this] { newNotebook(true); });
    provide("file.open_pdf", [this] { openPdf(); });
    provide("file.close_tab", [this] {
        if (m_atNotebook) {
            closeTab(m_current);
        }
    });
    provide("file.save", [this] {
        if (current()) {
            view()->keepInlineTextEdit();
            if (Document* notebook = current()->notebook; !path().isEmpty() || !notebook->isBlank()) {
                m_documents->saveInPlace(notebook);
            }
        }
    });
    provide("file.save_as", [this] {
        if (!Shelf::hasFiles() || path().isEmpty()) {
            giveName();
        } else {
            m_shelf->saveCopy(path());
        }
    });
    provide("file.open_notebook", [this] { m_shelf->openFiles(); });
    // With the notebook that is open, or those chosen in the launcher
    const auto with = [this](const std::function<void(const QStringList&)>& run) {
        return [this, run] {
            const QStringList paths = m_atNotebook ? (path().isEmpty() ? QStringList() : QStringList(path()))
                                    : m_library->place() == QLatin1String("deleted") ? QStringList() : m_library->picked();
            if (!paths.isEmpty() && !m_talk->isOpen()) {
                run(paths);
            }
        };
    };
    const auto sheet = [this](const char* name) {
        return [this, name](const QStringList& paths) { m_talk->open(QLatin1String(name), {{QStringLiteral("paths"), paths}}); };
    };
    provide("file.export", with(sheet("give")));
    const struct { const char* id; QString name; std::function<void()> run; } files[] = {
        {"file.new_folder", tr("New Folder"), [this] {
             if (!m_talk->isOpen()) {
                 showLauncher();
                 m_shelf->newFolder({});
             }
         }},
        {"file.rename", tr("Rename"), [this, chosen = with([this](const QStringList& paths) { m_shelf->rename(paths.first()); })] {
             if (!m_atNotebook) {
                 chosen();
             } else if (current() && !isReadOnly()) {
                 giveName();  // also one that isn't on the disk yet
             }
         }},
        {"file.move", tr("Move to Folder"), with(sheet("moveTo"))},
        {"file.marks", tr("Marks"), with(sheet("marks"))},
        {"file.duplicate", tr("Duplicate"), with([this](const QStringList& paths) { m_shelf->duplicate(paths); })},
        {"file.delete", tr("Delete Notebook"), with([this](const QStringList& paths) { m_shelf->remove(paths); })},
    };
    for (const auto& file : files) {
        shortcuts->registerAction(QLatin1String(file.id), QString(), file.name, tr("File"));
        provide(file.id, file.run);
    }
    provide("navigation.launcher", [this] { m_atNotebook ? showLauncher() : showNotebook(); });
    const auto turn = [this](int by) {
        // Through those of the pane in use
        const QVariantList mine = tabsOf(side());
        const int count = int(mine.size());
        for (int i = 0; count > 1 && i < count; ++i) {
            if (mine[i].toMap().value(QStringLiteral("index")).toInt() == m_current) {
                show(mine[(i + by + count) % count].toMap().value(QStringLiteral("index")).toInt());
                return;
            }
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
    }, [this] { return fillsScreen(); });
    // Those that only this window has got their names here, after the user's keys were read
    shortcuts->loadUserShortcuts();
}

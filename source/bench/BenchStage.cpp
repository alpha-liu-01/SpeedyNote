// ============================================================================
// BenchStage - Implementation
// ============================================================================

#include "BenchStage.h"

#include "BenchReader.h"

#include "../core/DocumentViewport.h"
#include "../viewport/TestCanvas.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QScreen>
#include <QWindow>

#ifdef SPEEDYNOTE_QUICK
#include "../quick/CanvasItem.h"
#include "../quick/QuickFrames.h"
#include "../quick/QuickWindow.h"
#include "../app/Ocr.h"
#include "../quick/ui/AppWindow.h"
#include "../quick/ui/LibraryModel.h"
#include "../quick/ui/Talk.h"
#include "../app/AppState.h"
#include "../app/Settings.h"
#include "../core/Document.h"
#include "../core/NotebookFile.h"
#include "../core/NotebookLibrary.h"
#include "../library/NotesFolders.h"

#include <QPainter>
#include <QTemporaryDir>
#include <QTimer>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickImageProvider>
#include <QQuickWindow>

#include <cmath>
#endif

namespace {

void waitFor(const QWindow* window)
{
    QElapsedTimer t;
    t.start();
    while (!(window && window->isExposed()) && t.elapsed() < 10000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 5);
    }
}

class WidgetStage final : public BenchStage {
public:
    explicit WidgetStage(const QString& title) { m_canvas.setWindowTitle(title); }

    DocumentViewport& viewport() override { return m_canvas.viewport(); }
    QWidget* widget() override { return &m_canvas; }
    QWindow* window() override { return m_canvas.windowHandle(); }
    void show() override
    {
        // Already that size before the compositor's reply. Left to itself, Qt fits an
        // unsized window around its children, and the button for a new page is below
        // the last page: every page would be visible until the reply arrives.
        m_canvas.resize(m_canvas.screen()->size());
        m_canvas.showFullScreen();
        waitFor(window());
    }
    void hide() override { m_canvas.hide(); }

private:
    TestCanvas m_canvas;
};

#ifdef SPEEDYNOTE_QUICK

/// What a notebook's cover costs: a picture, made on a thread as if read from a file.
class Thumbs final : public QQuickImageProvider {
public:
    Thumbs() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString& id, QSize* size, const QSize&) override
    {
        QImage image(320, 320, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        const int n = id.toInt();
        for (int row = 0; row < 11; ++row) {
            p.setPen(QPen(QColor::fromHsv((n * 37 + row / 4 * 60) % 360, 160, 120), 2));
            QPointF last(20, 24 + row * 28);
            for (int x = 24; x < 200 + (n * 31 + row * 53) % 100; x += 5) {
                const QPointF next(x, 24 + row * 28 + 8 * std::sin(x * 0.4 + n + row));
                p.drawLine(last, next);
                last = next;
            }
        }
        *size = image.size();
        return image;
    }
};

class QuickStage final : public BenchStage {
public:
    explicit QuickStage(const QString& title)
    {
        CanvasItem::registerTypes();
        m_engine.addImageProvider(QStringLiteral("thumbs"), new Thumbs);
        QQmlComponent component(&m_engine, QUrl(QStringLiteral("qrc:/bench/BenchUi.qml")));
        m_ui.reset(qobject_cast<QQuickItem*>(component.create()));
        m_canvas = m_ui ? m_ui->findChild<CanvasItem*>(QStringLiteral("canvas")) : nullptr;
        if (!m_canvas) {
            qWarning() << "BenchStage: no UI:" << component.errors();
            return;
        }
        m_window.frame()->setTitle(title);
        m_window.setItem(m_ui.get());
    }

    bool isGood() const { return m_canvas; }

    DocumentViewport& viewport() override { return m_canvas->viewport(); }
    QWindow* window() override { return m_window.content(); }
    void show() override
    {
        m_window.frame()->resize(m_window.frame()->screen()->size());
        m_window.showFullScreen();
        waitFor(m_window.content());
    }
    void hide() override { m_window.hide(); }
    bool hasUi() const override { return true; }
    void showLauncher(bool on) override { m_ui->setProperty("launcherShown", on); }
    void flickLauncher(double speed) override { QMetaObject::invokeMethod(m_ui.get(), "flick", Q_ARG(QVariant, speed)); }
    void pullSheet(double part) override { m_ui->setProperty("sheetPos", part); }
    void openTray(bool open) override { m_ui->setProperty("trayOpen", open); }
    void onFrame(std::function<void()> call) override
    {
        QuickFrames::of(m_window.content())->onFrame = std::move(call);
    }

private:
    QQmlEngine m_engine;
    QuickWindow m_window;
    std::unique_ptr<QQuickItem> m_ui;
    CanvasItem* m_canvas = nullptr;
};

/// The new UI, with a notebook of its own in place of which the canvas shows another one.
class AppStage final : public BenchStage {
public:
    AppStage()
    {
        AppWindow::registerTypes();
        Settings::set(Option::welcomed, true);
        if (m_app.start()) {
            m_app.newNotebook(false);
        }
        if (BenchReader::costMs() > 0) {
            // The whole notebook is read meanwhile, over and over
            m_read.callOnTimeout([this] {
                Ocr* const ocr = m_app.findChild<Ocr*>();
                if (ocr && ocr->isAvailable() && ocr->progress() < 0) {
                    ocr->readAll();
                }
            });
            m_read.start(200);
        }
    }

    bool isGood() const { return m_app.root() && m_app.tab() >= 0; }

    DocumentViewport& viewport() override { return *m_app.state().view(); }
    QWindow* window() override { return m_app.window().content(); }
    void show() override
    {
        m_app.window().frame()->resize(window()->screen()->size());
        m_app.window().showFullScreen();
        waitFor(window());
    }
    void hide() override
    {
        if (BenchReader::costMs() > 0) {
            const Ocr* ocr = m_app.findChild<Ocr*>();
            printf("BenchStage: %d lines read beside, %.0f %% of the notebook\n", int(BenchReader::lines), ocr ? ocr->progress() * 100 : -1);
        }
        m_app.window().hide();
    }
    DocumentViewport* split() override
    {
        DocumentViewport* const first = m_app.state().view();
        m_app.newNotebook(false);
        DocumentViewport* const second = m_app.state().view();
        m_app.openBeside(m_app.tab());
        m_app.setSide(0);
        if (m_app.state().view() != first) {
            m_app.setTab(0);
        }
        return m_app.isSplit() && m_app.state().view() == first ? second : nullptr;
    }
    void onFrame(std::function<void()> call) override
    {
        QuickFrames::of(m_app.window().content())->onFrame = std::move(call);
    }

    bool hasUi() const override { return true; }
    void showLauncher(bool on) override
    {
        if (on) {
            fillLibrary();
            m_app.showLauncher();
        } else {
            m_app.showNotebook();
        }
    }
    void flickLauncher(double speed) override
    {
        QQuickItem* books = part("books");
        const bool done = QMetaObject::invokeMethod(books, "flick", Q_ARG(double, 0.0), Q_ARG(double, speed));
        if (const QString shot = qEnvironmentVariable("SPEEDYNOTE_BENCH_SHOT"); !shot.isEmpty()) {
            qInfo() << "BenchStage: flick" << done << books << books->property("contentY") << books->property("contentHeight");
            qobject_cast<QQuickWindow*>(window())->grabWindow().save(shot);
            qunsetenv("SPEEDYNOTE_BENCH_SHOT");
        }
    }
    void pullSheet(double visible) override
    {
        Talk& talk = m_app.talk();
        if (visible > 0.0 && !talk.isOpen()) {
            talk.open(QStringLiteral("tray"));
        } else if (visible <= 0.0) {
            talk.close();
            return;
        }
        QQuickItem* sheet = part("sheet");
        sheet->parentItem()->setProperty("pulled", (1.0 - visible) * sheet->height());
    }
    void openSidebar(bool open) override { m_app.setSidebarOpen(open); }
    void showSettings(bool on) override
    {
        if (on) {
            m_app.openSettings(QStringLiteral("keys"));  // the longest list
        } else {
            m_app.back();
        }
    }
    void flickSettings(double speed) override
    {
        QMetaObject::invokeMethod(part("options"), "flick", Q_ARG(double, 0.0), Q_ARG(double, speed));
    }
    void openTray(bool open) override { part("tray")->setProperty("more", open); }

private:
    QQuickItem* part(const char* name) const { return m_app.root()->findChild<QQuickItem*>(QLatin1String(name)); }

    /// A notes folder with 2,000 notebooks in 40 folders, all with a picture
    void fillLibrary()
    {
        constexpr int kBooks = 2000;
        LibraryModel* model = m_app.findChild<LibraryModel*>();
        if (model->count() >= kBooks) {
            return;
        }
        NotebookLibrary* library = NotebookLibrary::instance();
        const QString root = m_folder.filePath(QStringLiteral("notes"));
        const QString sample = m_folder.filePath(QStringLiteral("sample.snb"));
        const std::unique_ptr<Document> first = Document::createNew(QStringLiteral("Lecture notes"));
        first->saveBundle(sample);
        const auto bytes = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QByteArray main = bytes(NotebookFile::currentPath(sample));
        Thumbs covers;
        for (int i = 0; i < kBooks; ++i) {
            const QString id = QStringLiteral("bench-%1").arg(i);
            const QString path = root + QStringLiteral("/Course %1/Lecture notes %2.snb").arg(i % 40 + 1).arg(i + 1);
            QDir().mkpath(path + QStringLiteral("/pages"));
            QFile file(path + QLatin1Char('/') + QLatin1String(NotebookFile::kName));
            if (file.open(QIODevice::WriteOnly)) {
                file.write(QByteArray(main).replace(first->id.toUtf8(), id.toUtf8()));
            }
            const QString picture = library->thumbnailFile(id);
            QFile::remove(picture);
            if (i < 100) {
                QSize size;
                covers.requestImage(QString::number(i), &size, {}).save(picture);
            } else {
                QFile::copy(library->thumbnailFile(QStringLiteral("bench-%1").arg(i % 100)), picture);
            }
        }
        QElapsedTimer time;
        time.start();
        NotesFolders::setRoots({root});
        model->setPlace(QStringLiteral("all"));
        m_app.showLauncher();
        NotesFolders::instance().look();
        while (model->count() < kBooks && time.elapsed() < 60000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        }
        printf("BenchStage: %d notebooks seen for the first time after %lld ms\n", model->count(), time.elapsed());
    }

    QTemporaryDir m_folder;
    AppWindow m_app;
    QTimer m_read;
};

#endif

} // namespace

bool BenchStage::wantsQuick()
{
    const QString wanted = qEnvironmentVariable("SPEEDYNOTE_CANVAS_QUICK");
    return !wanted.isEmpty() && wanted != QLatin1String("0");
}

std::unique_ptr<BenchStage> BenchStage::create(const QString& title)
{
    if (!wantsQuick()) {
        return std::make_unique<WidgetStage>(title);
    }
#ifdef SPEEDYNOTE_QUICK
    if (qEnvironmentVariable("SPEEDYNOTE_CANVAS_QUICK") == QLatin1String("app")) {
        auto app = std::make_unique<AppStage>();
        return app->isGood() ? std::move(app) : nullptr;
    }
    auto stage = std::make_unique<QuickStage>(title);
    return stage->isGood() ? std::move(stage) : nullptr;
#else
    qWarning() << "BenchStage: this build has no canvas for Qt Quick (SPEEDYNOTE_QUICK)";
    return nullptr;
#endif
}

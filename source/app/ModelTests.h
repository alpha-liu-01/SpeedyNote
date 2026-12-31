#pragma once

// ============================================================================
// ModelTests - searching and reading handwriting, without a window
// ============================================================================
// Run with: speedynote --test-models (debug-output builds)
//
// What the UI shows of it is tested in NotebookPageTests.
// ============================================================================

#include "Actions.h"
#include "AppState.h"
#include "Ocr.h"
#include "Search.h"
#include "SettingsTests.h"
#include "../core/DarkPaper.h"
#include "../core/DocumentManager.h"
#include "../objects/OcrTextObject.h"
#include "../objects/TextBoxObject.h"
#include "../platform/PlatformServices.h"
#include "../viewport/InputSystem.h"

#include <QTest>

#include <vector>

class ModelTests : private AppTests
{
public:
    static bool runAllTests()
    {
        return run({
            {"finding text", search},
            {"search and other notebooks", searchElsewhere},
            {"reading handwriting", reading},
            {"reading by itself", readingAlone},
            {"reading a whole notebook", readingAll},
            {"what no platform has answered", system},
            {"a double tap on the pen", penTap},
        });
    }

private:
    using View = DocumentViewport;

    /// This many notebooks of 6 pages, the last one in use
    struct App
    {
        explicit App(int count = 1)
            : ocr(&state, &notebooks)
        {
            for (int i = 0; i < count; ++i) {
                Document* const doc = notebooks.createDocument();
                while (doc->pageCount() < 6) {
                    doc->addPage();
                }
                open(doc);
            }
            ocr.start();
            if (count > 0) {
                use(count - 1);
                views.back()->activateWindow();
                QTest::qWait(1);
            }
        }
        ~App()
        {
            state.setView(nullptr);
            Actions::instance().setApp(nullptr);
            views.clear();  // before their notebooks
            ocr.quit();
        }
        void open(Document* doc)
        {
            views.push_back(std::make_unique<TestCanvas>());
            views.back()->resize(1200, 800);
            views.back()->viewport().setDocument(doc);
            views.back()->show();
        }
        void use(int index) { state.setView(&views[size_t(index)]->viewport()); }
        View* view(int index) const { return &views[size_t(index)]->viewport(); }
        View* view() const { return state.view(); }
        Document* doc() const { return state.notebook(); }

        AppState state;
        DocumentManager notebooks;
        Ocr ocr;
        std::vector<std::unique_ptr<TestCanvas>> views;
    };

    static void addText(Document* doc, int page, const QString& text)
    {
        auto box = std::make_unique<TextBoxObject>();
        box->text = text;
        box->position = QPointF(50, 400);
        box->size = QSizeF(300, 60);
        doc->page(page)->addObject(std::move(box));
    }

    static VectorStroke ink(const QString& id)
    {
        VectorStroke stroke;
        stroke.id = id;
        for (int i = 0; i < 5; ++i) {
            StrokePoint point;
            point.pos = QPointF(100 + 10 * i, 100);
            point.pressure = 0.5;
            stroke.points.append(point);
        }
        stroke.updateBoundingBox();
        return stroke;
    }

    /// Reads "word" wherever there is ink.
    struct Reader final : OcrEngine {
        QVector<VectorStroke> strokes;
        bool broken = false;
        QString engineId() const override { return QStringLiteral("test"); }
        bool isAvailable() const override { return true; }
        QStringList availableLanguages() const override { return {}; }
        void setLanguage(const QString&) override {}
        QString language() const override { return {}; }
        void addStrokes(const QVector<VectorStroke>& more) override { strokes += more; }
        void removeStrokes(const QVector<QString>&) override {}
        bool supportsIncrementalUpdates() const override { return false; }
        void clearStrokes() override { strokes.clear(); }
        QVector<Result> analyze() override
        {
            if (broken) setFailure(QStringLiteral("broken"));
            if (strokes.isEmpty() || broken) return {};
            Result result;
            result.text = QStringLiteral("word");
            result.boundingRect = strokes.first().boundingBox;
            result.sourceStrokeIds = {strokes.first().id};
            return {result};
        }
    };

    static const OcrTextObject* recognized(const Page* page)
    {
        for (const auto& object : page->objects) {
            if (const auto* text = dynamic_cast<const OcrTextObject*>(object.get())) {
                return text;
            }
        }
        return nullptr;
    }

    // ===== Search =====

    static void search()
    {
        const SettingsFile file;
        App app;
        addText(app.doc(), 1, QStringLiteral("a needle"));
        addText(app.doc(), 4, QStringLiteral("needle and Needle"));
        Search find(&app.state);
        const QString needle = QStringLiteral("needle");
        check(find.count() == -1, "nothing to say yet");
        find.look(QStringLiteral("n"), false, false);
        QTest::qWait(300);
        check(find.count() == -1, "a letter is too little");
        find.look(needle, false, false);
        check(QTest::qWaitFor([&] { return find.count() == 3; }) && find.matches().size() == 2, "all are counted");

        find.next(needle, false, false);
        check(QTest::qWaitFor([&] { return find.page() == 1; }) && app.view()->hasSearchMatches(), "the first");
        find.next(needle, false, false);
        check(QTest::qWaitFor([&] { return find.page() == 4; }) && app.view()->currentPageIndex() == 4,
              "the next, and the view goes there");
        find.previous(needle, false, false);
        check(QTest::qWaitFor([&] { return find.page() == 1; }), "back");
        find.goTo(4, 0.5, 1);
        check(find.page() == 4 && find.match() == 1, "a mark on the scroll bar");
        find.next(needle, false, false);
        check(QTest::qWaitFor([&] { return find.page() == 1; }), "next goes on from there");

        find.look(QStringLiteral("nothing like it"), false, false);
        check(QTest::qWaitFor([&] { return find.count() == 0; }), "none");
        find.look(needle, false, false);
        check(QTest::qWaitFor([&] { return find.count() == 3; }), "again");
        find.close();
        check(find.count() == -1 && find.matches().isEmpty() && !app.view()->hasSearchMatches(), "all gone");
        find.next(needle, false, false);
        check(QTest::qWaitFor([&] { return find.page() >= 0; }) && find.count() != 0,
              "one is found, so it doesn't say there is none");
    }

    static void searchElsewhere()
    {
        const SettingsFile file;
        App app(2);
        View* second = app.view();
        addText(app.doc(), 0, QStringLiteral("needle"));
        Search find(&app.state);
        find.look(QStringLiteral("needle"), false, false);
        find.next(QStringLiteral("needle"), false, false);
        check(QTest::qWaitFor([&] { return find.count() == 1 && find.page() == 0; }), "found");
        find.forget();
        check(find.matches().isEmpty() && !second->hasSearchMatches(), "the notebook has changed");
        find.again(app.view(0));
        QTest::qWait(300);
        check(find.matches().isEmpty(), "not for another notebook");
        find.again(second);
        check(QTest::qWaitFor([&] { return find.matches().size() == 1; }), "looked again");
        find.next(QStringLiteral("needle"), false, false);
        check(QTest::qWaitFor([&] { return second->hasSearchMatches(); }), "marked");
        app.use(0);
        find.close();
        check(!second->hasSearchMatches(), "nothing stays marked in the first one");
    }

    // ===== Handwriting =====

    static void useReader(Ocr& ocr, bool broken = false)
    {
        QMetaObject::invokeMethod(ocr.m_worker, [&] {
                                      auto reader = std::make_unique<Reader>();
                                      reader->broken = broken;
                                      ocr.m_worker->setEngine(std::move(reader));
                                  },
                                  Qt::BlockingQueuedConnection);
    }

    static void reading()
    {
        const SettingsFile file;
        App app(2);
        Ocr& ocr = app.ocr;
        useReader(ocr);
        Document* doc = app.doc();
        Page* page = doc->page(0);
        page->activeLayer()->addStroke(ink(QStringLiteral("a")));
        app.view()->scrollToPage(0);
        doc->clearModified();
        QStringList told;
        QObject::connect(&ocr, &Ocr::told, &app.state, [&](const QString& message) { told += message; });

        ocr.readPage();
        check(QTest::qWaitFor([&] { return recognized(page) != nullptr; }), "read");
        check(told.size() >= 2 && !doc->modified, "and said so, without changing the notebook");
        check(!recognized(page)->visible, "not shown yet");
        check(told.last().contains(QLatin1String("Show Recognized Text")), "but said where it is");

        // An engine that fails says so, and what was read before stays
        useReader(ocr, true);
        for (const bool all : {false, true}) {
            told.clear();
            all ? ocr.readAll() : ocr.readPage();
            check(QTest::qWaitFor([&] { return told.size() >= (all ? 3 : 2); })
                      && told.last().contains(QLatin1String("broken")),
                  "a failure is told");
            check(recognized(page) && page->ocrTextBlocks.size() == 1, "and takes nothing away");
        }
        useReader(ocr);
        ocr.setTextShown(true);
        check(recognized(page)->visible && doc->ocrTextVisible() && doc->modified, "shown");
        const QColor light = recognized(page)->backgroundColor;
        doc->setDarkMode({true, false});
        ocr.lookChanged();
        const PaperLook look = PaperLook::of(*page, {true, false});
        check(look.turned && recognized(page)->backgroundColor == light
                  && static_cast<const TextBoxObject&>(recognized(page)->shown(look.turned)).backgroundColor != light,
              "shown dark, stored light");
        recognized(page)->shown(false);
        page->backgroundColor = QColor(0x20, 0x20, 0x20);
        doc->setDarkMode({});
        ocr.lookChanged();
        check(recognized(page)->backgroundColor != light, "also on dark paper in the light");
        page->backgroundColor = Qt::white;
        ocr.lookChanged();
        check(recognized(page)->backgroundColor == light, "and light again");
        page->backgroundType = Page::BackgroundType::Lines;
        page->lineSpacing = 40;
        ocr.setSnapped(!ocr.isSnapped());
        const bool snapped = ocr.isSnapped();
        check(recognized(page)->ocrSnapEnabled == snapped, "along the lines");
        ocr.setSnapped(!snapped);
        check(recognized(page)->ocrSnapEnabled == !snapped, "or not");
        for (const bool scores : {false, true}) {
            emit ocr.m_worker->confidenceSupported(scores);
            ocr.setUnsureMarked(true);
            check(ocr.isUnsureMarked() == scores && recognized(page)->showConfidence == scores,
                  "marked if the engine knows how sure it is");
        }

        app.use(0);
        check(!ocr.isTextShown(), "the other notebook has switches of its own");
        app.use(1);
        check(ocr.isTextShown() && app.doc() == doc, "and these are back");

        ocr.lockAll();
        check(recognized(page)->ocrLocked, "locked");
        const QString id = recognized(page)->id;
        ocr.readPage();
        told.clear();
        check(QTest::qWaitFor([&] { return !told.isEmpty(); }) && recognized(page)->id == id
                  && page->objects.size() == 1, "it stays when the page is read again");
        app.view()->undo();
        check(!recognized(page)->ocrLocked, "undone");
    }

    static void readingAlone()
    {
        const SettingsFile file;
        App app(2);
        Ocr& ocr = app.ocr;
        useReader(ocr);
        ocr.m_readSoon.setInterval(20);
        Page* page = app.doc()->page(0);
        app.view()->scrollToPage(0);
        page->activeLayer()->addStroke(ink(QStringLiteral("a")));
        emit app.view()->strokesChanged();
        QTest::qWait(60);
        check(!recognized(page), "only if it is switched on");
        ocr.setAutomatic(true);
        emit app.view()->strokesChanged();
        check(QTest::qWaitFor([&] { return recognized(page) != nullptr; }), "when the pen rests");
        page->activeLayer()->removeStroke(QStringLiteral("a"));
        emit app.view()->strokesChanged();
        check(QTest::qWaitFor([&] { return !recognized(page); }), "what is erased is no text any more");
        ocr.m_readSoon.setInterval(5000);
        emit app.view()->strokesChanged();
        check(ocr.m_readSoon.isActive(), "soon");
        app.use(0);
        check(!ocr.m_readSoon.isActive(), "not in the other notebook");
    }

    static void readingAll()
    {
        const SettingsFile file;
        constexpr int kPages = 60;
        for (const bool edgeless : {false, true}) {
            QTemporaryDir dir;
            const QString path = dir.filePath(QStringLiteral("All.snb"));
            {
                const auto doc = Document::createNew(QStringLiteral("All"), edgeless ? Document::Mode::Edgeless : Document::Mode::Paged);
                for (int i = 0; i < kPages; ++i) {
                    Page* const page = edgeless ? doc->getOrCreateTile(i, 0) : i ? doc->addPage() : doc->page(0);
                    page->activeLayer()->addStroke(ink(QStringLiteral("s%1").arg(i)));
                }
                check(doc->saveBundle(path), "saved");
            }
            App app(0);
            Document* const doc = app.notebooks.loadDocument(path);
            if (!doc) {
                check(false, "opened");
                return;
            }
            app.open(doc);
            app.use(0);
            Ocr& ocr = app.ocr;
            useReader(ocr);
            const auto finish = [&] {
                int most = 0;
                QElapsedTimer limit;
                limit.start();
                while (ocr.m_run.waiting && !limit.hasExpired(20000)) {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                    most = std::max(most, edgeless ? int(doc->tileCount()) : int(doc->loadedPageCount()));
                }
                QCoreApplication::processEvents();
                return most;
            };
            ocr.readAll();
            ocr.readAll();  // again: only this one counts
            const int most = finish();
            check(!ocr.m_run.waiting && ocr.m_run.withText == kPages && ocr.m_run.read == kPages,
                  qPrintable(QStringLiteral("%1 pages have text").arg(ocr.m_run.withText)));
            check(most <= 16, qPrintable(QStringLiteral("at most %1 pages in memory").arg(most)));
            check(!doc->modified, "reading is no change");
            int found = 0;
            for (int i = 0; i < kPages; ++i) {
                const Page* page = edgeless ? doc->getTile(i, 0) : doc->page(i);
                found += page && page->ocrTextBlocks.size() == 1
                    && page->ocrTextBlocks.first().text == QLatin1String("word");
            }
            check(found == kPages, qPrintable(QStringLiteral("%1 pages keep their text").arg(found)));

            // Closed in the middle
            ocr.readAll();
            app.view()->setDocument(nullptr);
            app.notebooks.closeDocument(doc);
            QElapsedTimer limit;
            limit.start();
            while (ocr.m_run.waiting && !limit.hasExpired(20000)) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            }
            check(!ocr.m_run.waiting, "closing the notebook ends it");
        }
    }

    // ===== The system =====

    /// Fingers and a pen that is turned around
    struct System final : PlatformServices {
        bool turned = false;

        System() { replace(this); }
        ~System() override { replace(nullptr); }
        InputSystem::Fingers fingers() const override
        {
            InputSystem::Fingers now;
            now.count = 2;
            return now;
        }
        bool penIsEraser() const override { return turned; }
    };

    static void system()
    {
        {
            PlatformServices none;
            QPointF first;
            QPointF second;
            check(!none.canShare() && !none.toBackground() && !none.penIsEraser() && none.fingers().count == 0
                      && !none.fingerPositions(TestCanvas(), first, second) && none.safeArea(nullptr).isNull(),
                  "does no harm");
        }
        System system;
        check(InputSystem::fingers().count == 2 && !InputSystem::penIsEraser(), "input asks it");
        system.turned = true;
        check(InputSystem::penIsEraser(), "each time");
    }

    static void penTap()
    {
        const SettingsFile file;
        App app;
        using Tap = PlatformServices::PenTap;
        const auto tap = [](Tap what) { emit PlatformServices::instance().penTapped(what); };
        Actions::instance().setApp(&app.state);
        check(QTest::qWaitForWindowActive(app.views.back().get()), "in use");
        app.state.pickTool(ToolType::Marker);
        app.state.pickTool(ToolType::Highlighter);
        tap(Tap::SwitchEraser);
        check(app.view()->currentTool() == ToolType::Eraser, "to the eraser");
        tap(Tap::SwitchEraser);
        check(app.view()->currentTool() == ToolType::Highlighter, "and back");
        app.state.pickTool(ToolType::Marker);
        tap(Tap::PreviousTool);
        check(app.view()->currentTool() == ToolType::Highlighter, "the tool before");
        tap(Tap::PreviousTool);
        check(app.view()->currentTool() == ToolType::Marker, "and that before it");
        tap(Tap::ShowColors);
        check(app.view()->currentTool() == ToolType::Marker, "nothing to show yet");
    }
};

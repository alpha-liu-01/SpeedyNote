#pragma once

// ============================================================================
// ModelTests - searching and reading handwriting, without a window
// ============================================================================
// Run with: speedynote --test-models (debug-output builds)
//
// What the UI shows of it is tested in NotebookPageTests.
// ============================================================================

#include "Actions.h"
#include "AlsoRead.h"
#include "AppState.h"
#include "Ocr.h"
#include "Search.h"
#include "SettingsTests.h"
#include "../core/DarkPaper.h"
#include "../core/DocumentManager.h"
#include "../objects/TextBoxObject.h"
#include "../ocr/ReadBefore.h"
#include "../ocr/ReaderFiles.h"
#include "../platform/PlatformServices.h"
#include "../viewport/InputSystem.h"

#include <QCryptographicHash>
#include <QDir>
#include <QTemporaryDir>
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
            {"reading the rest when there is time", readingTheRest},
            {"further scripts", furtherScripts},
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

    static VectorStroke ink(const QString& id, double x = 100)
    {
        VectorStroke stroke;
        stroke.id = id;
        for (int i = 0; i < 5; ++i) {
            StrokePoint point;
            point.pos = QPointF(x + 10 * i, 100 + 12 * (i % 2));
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

    /// What the ink of a page says, one line after the other
    static QString says(const Page* page)
    {
        QStringList all;
        for (const InkLine& line : page->inkText.linesOn(*page)) {
            all += line.text();
        }
        return all.join(QLatin1Char('\n'));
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
        QMetaObject::invokeMethod(ocr.m_reader, [&] {
                                      auto reader = std::make_unique<Reader>();
                                      reader->broken = broken;
                                      ocr.m_reader->setEngine(std::move(reader));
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
        check(QTest::qWaitFor([&] { return says(page) == QLatin1String("word"); }), "read");
        check(QTest::qWaitFor([&] { return told.size() >= 2; }) && !doc->modified, "and said so, without changing the notebook");

        // An engine that fails says so, and what was read before stays
        useReader(ocr, true);
        page->activeLayer()->addStroke(ink(QStringLiteral("b"), 165));
        for (const bool all : {false, true}) {
            told.clear();
            all ? ocr.readAll() : ocr.readPage();
            check(QTest::qWaitFor([&] { return std::any_of(told.cbegin(), told.cend(), [](const QString& t) { return t.contains(QLatin1String("broken")); }); }),
                  "a failure is told");
            check(page->inkText.lines.size() == 1, "and takes nothing away");
        }
        useReader(ocr);

        // What a person typed isn't read again
        doc->clearModified();
        Says typed{QStringLiteral("mine"), QStringLiteral("w"), 2};
        for (VectorStroke& stroke : page->activeLayer()->strokes()) {
            typed.writeTo(stroke);
        }
        ocr.readPage();
        check(QTest::qWaitFor([&] { return says(page) == QLatin1String("mine"); }), "typed");
        ocr.readPage();
        told.clear();
        check(QTest::qWaitFor([&] { return !told.isEmpty(); }) && says(page) == QLatin1String("mine"), "it stays when the page is read again");
    }

    static void readingAlone()
    {
        const SettingsFile file;
        check(Ocr::isAutomatic(), "it does so unless somebody doesn't want it");
        Settings::set(Option::readsByItself, false);
        App app(2);
        Ocr& ocr = app.ocr;
        useReader(ocr);
        ocr.m_readSoon.setInterval(20);
        Page* page = app.doc()->page(0);
        app.view()->scrollToPage(0);
        page->activeLayer()->addStroke(ink(QStringLiteral("a")));
        emit app.view()->strokesChanged();
        QTest::qWait(60);
        check(says(page).isEmpty(), "not if it is switched off");
        ocr.setAutomatic(true);
        emit app.view()->strokesChanged();
        check(QTest::qWaitFor([&] { return says(page) == QLatin1String("word"); }), "when the pen rests");
        page->activeLayer()->removeStroke(QStringLiteral("a"));
        emit app.view()->strokesChanged();
        check(QTest::qWaitFor([&] { return page->inkText.lines.isEmpty(); }), "what is erased is no text any more");
    }

    /// A tablet with a battery
    struct Battery final : PlatformServices {
        Power now;
        Power power() const override { return now; }
    };

    /// An old notebook that nobody has read, while nothing else happens
    static void readingTheRest()
    {
        const SettingsFile file;
        constexpr int kPages = 30;
        for (const bool edgeless : {false, true}) {
            QTemporaryDir dir;
            const QString path = dir.filePath(QStringLiteral("Old.snb"));
            {
                const auto doc = Document::createNew(QStringLiteral("Old"), edgeless ? Document::Mode::Edgeless : Document::Mode::Paged);
                for (int i = 0; i < kPages; ++i) {
                    Page* const page = edgeless ? doc->getOrCreateTile(i, 0) : i ? doc->addPage() : doc->page(0);
                    page->activeLayer()->addStroke(ink(QStringLiteral("s%1").arg(i)));
                }
                check(doc->saveBundle(path), "saved");
            }
            Battery battery;
            battery.now = {20, false, false};
            PlatformServices::replace(&battery);
            int looked = 0;
            QString id;
            for (const int round : {0, 1, 2, 3}) {
                App app(0);
                Document* const doc = app.notebooks.loadDocument(path);
                if (!doc) {
                    check(false, "opened");
                    return;
                }
                id = doc->id;
                if (round == 0) {
                    QFile::remove(ReadBefore::fileFor(id));
                }
                Ocr& ocr = app.ocr;
                ocr.m_quietMs = 30;
                ocr.m_readSoon.setInterval(1000000);  // only the rest
                looked = 0;
                QObject::connect(&ocr, &Ocr::leftChanged, &app.state, [&] { ++looked; });
                useReader(ocr);
                app.open(doc);
                app.use(0);
                if (round == 0) {
                    QTest::qWait(200);
                    check(ocr.left() == -1, "not while the battery is low");
                    battery.now = {20, true, false};
                    ocr.goOnWithRest();
                }
                if (round == 2 && !edgeless) {
                    // One more stroke, as if another device had written it
                    doc->page(7)->activeLayer()->addStroke(ink(QStringLiteral("new")));
                    doc->markPageDirty(7);
                    check(doc->saveBundle(path), "saved again");
                }
                check(QTest::qWaitFor([&] { return ocr.left() == 0; }, 20000), qPrintable(QStringLiteral("all is read in the end, %1 left").arg(ocr.left())));
                check(!doc->modified, "reading is no change");
                const int expected = round == 0 ? kPages + 1 : round == 2 && !edgeless ? 2 : 1;
                check(looked == expected, qPrintable(QStringLiteral("round %1: told %2 times").arg(round).arg(looked)));
                if (round == 0) {
                    int found = 0;
                    for (int i = 0; i < kPages; ++i) {
                        const Page* page = edgeless ? doc->getTile(i, 0) : doc->page(i);
                        found += page && says(page) == QLatin1String("word");
                    }
                    check(found == kPages, qPrintable(QStringLiteral("%1 pages have text").arg(found)));
                }
            }
            QFile::remove(ReadBefore::fileFor(id));
            PlatformServices::replace(nullptr);
        }
    }

    /// Further scripts: fetched, used, damaged, unticked
    static void furtherScripts()
    {
        const SettingsFile file;
        const QVector<ReaderFiles::File> before = ReaderFiles::all();
        const QByteArray content(300000, 'k');
        ReaderFiles::replace({{QStringLiteral("korean"), QStringLiteral("test-korean.bin"), content.size(),
                               QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex()}});
        const QString path = ReaderFiles::path(ReaderFiles::all().first());
        QFile::remove(path);
        {
            App app(1);
            AlsoRead also(&app.state, [&] { return QList<Document*>{app.doc()}; }, nullptr);
            const auto state = [&] { return also.rows(true).first().toMap().value(QStringLiteral("state")).toString(); };
            check(state() == QLatin1String("away") && app.doc()->alsoRead().isEmpty(), "nothing is there");
            check(AlsoRead::toOffer({QStringLiteral("de-DE"), QStringLiteral("ko-KR")}) == QLatin1String("korean")
                      && AlsoRead::toOffer({QStringLiteral("en-US")}).isEmpty(), "who may want it");
            Settings::set(Option::alsoRead, {QStringLiteral("korean")});
            check(app.doc()->alsoRead().isEmpty(), "ticked, but there is no file");
            QDir().mkpath(ReaderFiles::folder());
            QFile here(path);
            check(here.open(QIODevice::WriteOnly) && here.write(content) == content.size(), "written");
            here.close();
            check(state() == QLatin1String("here") && app.doc()->alsoRead() == QStringList{QStringLiteral("korean")}, "used");

            InkText text;
            text.engine = QStringLiteral("%1 speedynote").arg(InkText::kGeneration);
            text.ink = QStringLiteral("x");
            check(text.isOutdated(QStringLiteral("x"), app.doc()->alsoRead()) && !text.isOutdated(QStringLiteral("x"), {}), "read without it: again");
            text.engine += QStringLiteral(" korean");
            check(!text.isOutdated(QStringLiteral("x"), app.doc()->alsoRead()) && !text.isOutdated(QStringLiteral("x"), {}), "read with it: fine for all");

            also.setOwnTicks(true);
            also.set(QStringLiteral("korean"), false, true);
            check(app.doc()->alsoRead().isEmpty() && QFile::exists(path), "not in this notebook, but elsewhere");
            check(app.doc()->modified, "which is its own setting");
            also.setOwnTicks(false);
            check(!app.doc()->alsoRead().isEmpty(), "as in the app again");
            also.set(QStringLiteral("korean"), false, false);
            check(!QFile::exists(path), "nobody wants it: its space is free again");
        }
        ReaderFiles::replace(before);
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
            Ocr::Report report;
            QObject::connect(&ocr, &Ocr::reported, &app.state, [&](const Ocr::Report& all) { report = all; });
            const auto finish = [&] {
                int most = 0;
                QElapsedTimer limit;
                limit.start();
                while (ocr.m_run.on && !limit.hasExpired(20000)) {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                    most = std::max(most, edgeless ? int(doc->tileCount()) : int(doc->loadedPageCount()));
                }
                QCoreApplication::processEvents();
                return most;
            };
            ocr.readAll();
            ocr.readAll();  // again: only this one counts
            const int most = finish();
            check(!ocr.m_run.on && report.withText == kPages && report.read == kPages,
                  qPrintable(QStringLiteral("%1 pages have text").arg(report.withText)));
            check(most <= 16, qPrintable(QStringLiteral("at most %1 pages in memory").arg(most)));
            check(!doc->modified, "reading is no change");
            int found = 0;
            for (int i = 0; i < kPages; ++i) {
                const Page* page = edgeless ? doc->getTile(i, 0) : doc->page(i);
                found += page && says(page) == QLatin1String("word");
            }
            check(found == kPages, qPrintable(QStringLiteral("%1 pages keep their text").arg(found)));

            // Closed in the middle
            ocr.readAll();
            app.view()->setDocument(nullptr);
            app.notebooks.closeDocument(doc);
            QElapsedTimer limit;
            limit.start();
            while (ocr.m_run.on && !limit.hasExpired(20000)) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            }
            check(!ocr.m_run.on, "closing the notebook ends it");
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

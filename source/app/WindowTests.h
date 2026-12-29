#pragma once

// ============================================================================
// WindowTests - The window with its models: search, handwriting, settings
// ============================================================================
// Run with: speedynote --test-window (debug-output builds)
// SN_TEST_ROUNDS=<number>: instead, opens, uses and closes notebooks that often, and
// says how much memory that takes. It shouldn't grow (Linux).
// ============================================================================

#include "Back.h"
#include "Notebooks.h"
#include "Ocr.h"
#include "Search.h"
#include "SettingsTests.h"
#include "../viewport/CanvasWidget.h"
#include "../ControlPanelDialog.h"
#include "../MainWindow.h"
#include "../objects/OcrTextObject.h"
#include "../objects/TextBoxObject.h"
#include "../ui/SplitViewManager.h"
#include "../ui/TabManager.h"
#include "../ui/actionbars/PagePanelActionBar.h"
#include "../platform/PlatformServices.h"
#include "../theme/ThemeManager.h"
#include "../ui/dialogs/KeyCaptureDialog.h"
#include "../ui/launcher/Launcher.h"
#include "../ui/widgets/PdfSearchBar.h"

#include <QCheckBox>
#include <QMenu>
#include <QPainter>
#include <QPdfWriter>
#include <QTest>
#include <QTreeWidget>

class WindowTests : private AppTests
{
public:
    static bool runAllTests()
    {
        QTemporaryDir folder;
        ShortcutManager::instance()->setConfigFilePath(folder.filePath(QStringLiteral("shortcuts.json")));
        if (const int rounds = qEnvironmentVariableIntValue("SN_TEST_ROUNDS"); rounds > 0) {
            return run({{"long use", [rounds] { longUse(rounds); }}});
        }
        const bool ok = run({
            {"finding text", search},
            {"search and other notebooks", searchElsewhere},
            {"reading handwriting", reading},
            {"reading by itself", readingAlone},
            {"settings that nobody touched", settingsUntouched},
            {"settings change what they are for", settingsApplied},
            {"light and dark while running", colours},
            {"how the pages are arranged", layouts},
            {"asking for a key", capture},
            {"shortcuts in the settings", shortcutList},
            {"a page is deleted in its own notebook", deletePage},
            {"Back, one step at a time", back},
            {"what the system is asked for", system},
            {"a double tap on the pen", penTap},
            {"fullscreen and back", fullScreen},
        });
        ShortcutManager::instance()->resetAllToDefaults();
        return ok;
    }

private:
    using View = DocumentViewport;
    using How = ShortcutManager::How;

    /// The app with this many notebooks of 6 pages
    struct App
    {
        explicit App(int notebooks = 1)
        {
            window.resize(1200, 800);
            window.show();
            for (int i = 0; i < notebooks; ++i) {
                window.addNewTab();
                while (doc()->pageCount() < 6) {
                    window.addPageToDocument();
                }
            }
            QTest::qWait(1);
        }
        ~App()
        {
            for (int i = 0; i < window.m_documentManager->documentCount(); ++i) {
                window.m_documentManager->documentAt(i)->clearModified();
            }
        }
        View* view() const { return window.m_app->view(); }
        Document* doc() const { return window.m_app->notebook(); }
        TabManager* tabs() const { return window.m_splitViewManager->activeTabManager(); }

        MainWindow window;
    };

    static void longUse(int rounds)
    {
        const SettingsFile file;
        QTemporaryDir folder;
        QStringList paths;
        for (const Document::Mode mode : {Document::Mode::Paged, Document::Mode::Edgeless}) {
            const auto doc = Document::createNew(QStringLiteral("Long"), mode);
            while (mode == Document::Mode::Paged && doc->pageCount() < 10) {
                doc->addPage();
            }
            for (int i = 0; i < 40; ++i) {
                Page* const page = mode == Document::Mode::Paged ? doc->page(i % 10) : doc->getOrCreateTile(i % 4, i / 10);
                page->activeLayer()->addStroke(ink(QStringLiteral("s%1").arg(i)));
            }
            paths.append(folder.filePath(QStringLiteral("%1.snb").arg(int(mode))));
            check(doc->saveBundle(paths.last()), "saved");
        }
        App app(1);
        for (int round = 0; round < rounds; ++round) {
            for (const QString& path : std::as_const(paths)) {
                app.window.openFileInNewTab(path);
                QTest::qWait(60);
                app.view()->setZoomLevel(0.4);
                QTest::qWait(20);
                app.view()->setZoomLevel(1.5);
                QTest::qWait(20);
                for (int page = 0; page < app.doc()->pageCount(); page += 3) {
                    app.view()->scrollToPage(page);
                    QTest::qWait(10);
                }
                Actions::instance().run(QStringLiteral("tool.eraser"));
                Actions::instance().run(QStringLiteral("tool.pen"));
            }
            {
                ControlPanelDialog settings(app.window.ocr(), app.view());
                settings.show();
                QTest::qWait(20);
            }
            while (app.tabs()->tabCount() > 1) {
                check(app.window.closeDocumentById(app.tabs()->documentAt(1)->id, true), "closed");
                QTest::qWait(10);
            }
            if (round % 20 == 19) {
                QFile memory(QStringLiteral("/proc/self/statm"));
                const qint64 pages = memory.open(QIODevice::ReadOnly) ? memory.readAll().split(' ').value(1).toLongLong() : 0;
                qInfo().noquote() << QStringLiteral("   %1: %2 MB").arg(round + 1, 4).arg(pages / 256);
            }
        }
    }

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
        Search& find = *app.window.m_search;
        PdfSearchBar& bar = *app.window.m_pdfSearchBar;
        auto* input = bar.findChild<QLineEdit*>();
        const auto status = [&] {
            QStringList texts;
            for (const auto* label : bar.findChildren<QLabel*>()) texts += label->text();
            return texts.join(QString());
        };
        app.window.showPdfSearchBar();
        check(bar.isVisible() && find.count() == -1 && status().isEmpty(), "nothing to say yet");
        input->setText(QStringLiteral("n"));
        QTest::qWait(300);
        check(find.count() == -1, "a letter is too little");
        input->setText(QStringLiteral("needle"));
        check(QTest::qWaitFor([&] { return find.count() == 3; }), "all are counted");
        check(status().contains(QLatin1Char('3')) && find.matches().size() == 2, "and shown");

        emit bar.searchNextRequested(QStringLiteral("needle"), false, false);
        check(QTest::qWaitFor([&] { return find.page() == 1; }) && app.view()->hasSearchMatches(), "the first");
        emit bar.searchNextRequested(QStringLiteral("needle"), false, false);
        check(QTest::qWaitFor([&] { return find.page() == 4; }) && app.view()->currentPageIndex() == 4,
              "the next, and the view goes there");
        emit bar.searchPrevRequested(QStringLiteral("needle"), false, false);
        check(QTest::qWaitFor([&] { return find.page() == 1; }), "back");
        emit app.window.m_splitViewManager->searchMarkerActivated(app.view(), 4, 0.5, 1);
        check(find.page() == 4 && find.match() == 1, "a mark on the scroll bar");
        emit bar.searchNextRequested(QStringLiteral("needle"), false, false);
        check(QTest::qWaitFor([&] { return find.page() == 1; }), "next goes on from there");

        input->setText(QStringLiteral("nothing like it"));
        check(QTest::qWaitFor([&] { return find.count() == 0; }) && !status().isEmpty(), "none");
        input->setText(QStringLiteral("needle"));
        check(QTest::qWaitFor([&] { return find.count() == 3; }), "again");
        app.window.hidePdfSearchBar();
        check(!bar.isVisible() && find.count() == -1 && find.matches().isEmpty() && !app.view()->hasSearchMatches(),
              "all gone");
        app.window.showPdfSearchBar();
        emit bar.searchNextRequested(QStringLiteral("needle"), false, false);
        check(QTest::qWaitFor([&] { return find.page() >= 0; }) && find.count() != 0,
              "one is found, so it doesn't say there is none");
    }

    static void searchElsewhere()
    {
        const SettingsFile file;
        App app(2);
        View* second = app.view();
        addText(app.doc(), 0, QStringLiteral("needle"));
        Search& find = *app.window.m_search;
        app.window.showPdfSearchBar();
        app.window.m_pdfSearchBar->findChild<QLineEdit*>()->setText(QStringLiteral("needle"));
        emit app.window.m_pdfSearchBar->searchNextRequested(QStringLiteral("needle"), false, false);
        check(QTest::qWaitFor([&] { return find.count() == 1 && find.page() == 0; }), "found");
        find.forget();
        check(find.matches().isEmpty() && !second->hasSearchMatches(), "the notebook has changed");
        find.again(app.tabs()->viewportAt(0));
        QTest::qWait(300);
        check(find.matches().isEmpty(), "not for another notebook");
        find.again(second);
        check(QTest::qWaitFor([&] { return find.matches().size() == 1; }), "looked again");
        emit app.window.m_pdfSearchBar->searchNextRequested(QStringLiteral("needle"), false, false);
        check(QTest::qWaitFor([&] { return second->hasSearchMatches(); }), "marked");
        app.tabs()->switchToNextTab();
        check(app.view() != second && !app.window.m_pdfSearchBar->isVisible(), "another notebook closes the bar");
        check(!second->hasSearchMatches(), "and nothing stays marked in the first one");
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
        Ocr& ocr = *app.window.ocr();
        useReader(ocr);
        Document* doc = app.doc();
        Page* page = doc->page(0);
        page->activeLayer()->addStroke(ink(QStringLiteral("a")));
        app.view()->scrollToPage(0);
        doc->clearModified();
        QStringList told;
        QObject::connect(&ocr, &Ocr::told, &app.window, [&](const QString& message) { told += message; });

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
        ocr.setDark(true);
        check(recognized(page)->backgroundColor != light, "dark");
        ocr.setDark(false);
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

        app.tabs()->switchToNextTab();
        check(!ocr.isTextShown(), "the other notebook has switches of its own");
        app.tabs()->switchToNextTab();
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
        Ocr& ocr = *app.window.ocr();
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
        app.tabs()->switchToNextTab();
        check(!ocr.m_readSoon.isActive(), "not in the other notebook");
    }

    // ===== Settings =====

    static void settingsUntouched()
    {
        const SettingsFile file;
        App app;
        Page* page = app.doc()->page(0);
        page->backgroundType = Page::BackgroundType::Lines;
        app.doc()->clearModified();
        ControlPanelDialog dialog(app.window.ocr(), app.view());
        int papers = 0;
        QObject::connect(&dialog, &ControlPanelDialog::paperChanged, &dialog, [&] { ++papers; });
        dialog.applyChanges();
        check(!papers && !app.doc()->modified, "the notebook stays as it is");
        check(!Settings::has(Option::paperColor), "and new ones go on following dark mode");
        dialog.pageSizeCombo->setCurrentIndex(dialog.pageSizeCombo->currentIndex() == 2 ? 3 : 2);
        dialog.applyChanges();
        check(!papers && Settings::get(Option::pageWidth) == dialog.pageSizeCombo->currentData().toSizeF().width(),
              "another size is for new ones only");
        dialog.gridSpacingSpin->setValue(48);
        dialog.applyChanges();
        dialog.applyChanges();
        check(papers == 1 && Settings::get(Option::paperGridSpacing) == 48, "other paper is, once");
    }

    static void settingsApplied()
    {
        const SettingsFile file;
        App app;
        ControlPanelDialog dialog(app.window.ocr(), app.view());
        DocumentViewport::followSettings();
        dialog.pdfDarkModeCheckbox->setChecked(false);
        dialog.useCustomAccentCheckbox->setChecked(true);
        dialog.selectedAccentColor = QColor(1, 2, 3);
        dialog.wheelScrollSpeedSpin->setValue(90);
        dialog.panOutsidePagesCheck->setChecked(false);
        dialog.eraserUndoGroupingCombo->setCurrentIndex(1);
        dialog.autoSaveCheck->setChecked(false);
        check(app.view()->isPdfDarkModeEnabled(), "not before they are applied");
        dialog.applyChanges();
        check(!app.view()->isPdfDarkModeEnabled(), "PDFs keep their colors");
        check(app.window.getAccentColor() == QColor(1, 2, 3), "accent color");
        check(DocumentViewport::wheelScrollSpeed() == 90 && !DocumentViewport::panOutsidePagesEnabled(), "scrolling");
        check(DocumentViewport::eraserUndoGrouping() == DocumentViewport::EraserUndoGrouping::PerStroke, "eraser");
        check(!AutoSave::isOn(), "autosave");

        const SplitViewManager& panes = *app.window.m_splitViewManager;
        const bool pinned = panes.scrollBarsPinned();
        Settings::set(Option::scrollBarPinned, !pinned);
        Settings::set(Option::scrollBarVerticalEdge, QStringLiteral("Right"));
        Settings::set(Option::scrollBarHorizontalEdge, QStringLiteral("Bottom"));
        check(panes.scrollBarsPinned() != pinned && panes.scrollBarVerticalEdge() == ViewportScrollBar::DockEdge::Right
                  && panes.scrollBarHorizontalEdge() == ViewportScrollBar::DockEdge::Bottom, "scroll bars, right away");

        for (const auto& setting : {Option::panOutsidePages, Option::autoSave}) {
            Settings::set(setting, true);
        }
        Settings::set(Option::wheelScrollSpeed, 40);
        Settings::set(Option::eraserUndoGrouping, 0);
    }

    /// A window made in one look and changed to the other has to be like one made in it.
    static void colours()
    {
        const SettingsFile file;
        Settings::set(Option::paperColor, QStringLiteral("#f0e8d8"));  // else new paper is dark when all is
        Settings::set(Option::paperGridColor, QStringLiteral("#a0a0a0"));
        const auto settle = [] { QTest::qWait(300); };
        const auto same = [](const QImage& is, const QImage& wanted, const char* what) {
            int different = is.size() == wanted.size() ? 0 : -1;
            QRect where;
            for (int y = 0; different >= 0 && y < is.height(); ++y) {
                for (int x = 0; x < is.width(); ++x) {
                    const QColor a = is.pixelColor(x, y), b = wanted.pixelColor(x, y);
                    if (qAbs(a.red() - b.red()) + qAbs(a.green() - b.green()) + qAbs(a.blue() - b.blue()) > 24) {
                        ++different;
                        where |= QRect(x, y, 1, 1);
                    }
                }
            }
            if (different != 0) {
                qDebug() << what << different << "pixels in" << where;
                if (const QString to = qEnvironmentVariable("SN_TEST_PICTURES"); !to.isEmpty()) {
                    is.save(QStringLiteral("%1/%2 is.png").arg(to, QLatin1String(what)));
                    wanted.save(QStringLiteral("%1/%2 wanted.png").arg(to, QLatin1String(what)));
                }
            }
            check(different >= 0 && different < 40, what);  // the corners of a frame
        };
        using Look = ThemeManager::Look;
        const auto notebook = [&](App& app) {
            app.window.showLeftSidebar(true);
            app.view()->setCurrentTool(ToolType::Pen);
            settle();
            app.window.setFocus();
            settle();
            return app.window.grab().toImage();
        };
        const auto launcher = [&](Launcher& window) {
            window.resize(1000, 700);
            window.show();
            settle();
            return window.grab().toImage();
        };
        for (const bool dark : {true, false}) {
            const Look to = dark ? Look::Dark : Look::Light;
            ThemeManager::setLook(dark ? Look::Light : Look::Dark);
            App changed;
            Launcher start;
            const QImage before = notebook(changed), startBefore = launcher(start);
            ThemeManager::setLook(to);
            const QImage after = notebook(changed), startAfter = launcher(start);
            check(before != after && startBefore != startAfter, "something changes");
            check(changed.view()->isDarkMode() == dark, "the canvas, too");
            {
                Launcher made;
                same(startAfter, launcher(made), dark ? "launcher to dark" : "launcher to light");
            }
            {
                App made;
                same(after, notebook(made), dark ? "notebook to dark" : "notebook to light");
            }
        }
        ThemeManager::setLook(Look::System);
    }

    static void layouts()
    {
        const SettingsFile file;
        App app;
        View* view = app.view();
        QTest::qWait(50);  // the zoom it begins with
        addText(app.doc(), 3, QStringLiteral("needle"));
        app.window.m_search->look(QStringLiteral("needle"), false, false);
        SplitViewManager& panes = *app.window.m_splitViewManager;
        const auto& bars = panes.m_paneBars[0];
        const auto marks = [](const ViewportScrollBar* bar) { return bar->m_searchMarkers.size(); };
        check(QTest::qWaitFor([&] { return marks(bars.vBar) == 1; }, 3000), "found: on the bar beside the pages");

        view->choosePageLayout({PageLayout::Flow::Sideways, PageLayout::Across::One, false});
        check(marks(bars.vBar) == 0 && marks(bars.hBar) == 1, "the pages go sideways: on the other bar");
        const auto at = [&] { return bars.hBar->m_searchMarkers.isEmpty() ? -1.0 : bars.hBar->m_searchMarkers[0].pos; };
        const qreal place = at();
        check(place > 0.5 && place < 0.7, "at the fourth of six pages");
        view->setRightToLeft(true);
        check(marks(bars.hBar) == 1 && qAbs(at() - (1.0 - place)) < 0.01, "from right to left: at the other side");
        view->setZoomLevel(1.0);
        view->scrollToPage(0);
        bars.hBar->setFractionFromUser(0.0);
        check(view->visiblePages().contains(5) && view->currentPageIndex() >= 4, "the last page is at its left end");

        // What the notebook looked like is kept when its tab is closed
        view->choosePageLayout({PageLayout::Flow::Single, PageLayout::Across::Two, true});
        view->setPageFit(PageFit::Page);
        Notebooks::notePosition(*app.doc(), *view);
        check(app.doc()->pageLayout && app.doc()->pageLayout->toString() == QLatin1String("single two cover")
                  && app.doc()->pageFit == PageFit::Page, "kept");

        // The next one begins with the layout, and is read from the left
        app.window.addNewTab();
        check(app.view() != view && app.view()->pageLayout() == view->pageLayout(), "the layout chosen last");
        check(!app.doc()->rightToLeft, "each notebook has its own direction");
    }

    // ===== Shortcuts =====

    static void capture()
    {
        const SettingsFile file;
        App app;
        const auto combo = [](const QDialog& dialog) { return dialog.findChild<QComboBox*>(); };
        KeyCaptureDialog eraser(QStringLiteral("tool.eraser"));
        eraser.show();
        check(eraser.key() == QLatin1String("E") && eraser.mouse().isEmpty() && eraser.how() == How::Press, "as it is");
        check(combo(eraser) && combo(eraser)->count() == 3, "a tool can do all three");
        QTest::keyClick(&eraser, Qt::Key_X, Qt::ControlModifier);
        QTest::mouseClick(&eraser, Qt::ForwardButton, Qt::ShiftModifier);
        QTest::mouseClick(&eraser, Qt::LeftButton);
        combo(eraser)->setCurrentIndex(1);
        if (qEnvironmentVariableIsSet("SPEEDYNOTE_TEST_SHOTS")) {
            eraser.grab().save(qEnvironmentVariable("SPEEDYNOTE_TEST_SHOTS") + QStringLiteral("/shortcut.png"));
        }
        check(eraser.key() == QLatin1String("Ctrl+X") && eraser.mouse() == QLatin1String("Shift+Forward")
                  && eraser.how() == How::Hold, "key, button and hold");
        eraser.findChild<QPushButton*>()->click();
        check(eraser.key() == QLatin1String("E") && eraser.mouse().isEmpty(), "cleared");
        const KeyCaptureDialog undo(QStringLiteral("edit.undo"));
        check(!combo(undo) && undo.how() == How::Press, "undo can only be pressed");
        const KeyCaptureDialog sidebar(QStringLiteral("ocr.show_text"));
        check(combo(sidebar) && combo(sidebar)->count() == 2, "what is on or off can be held");
        const KeyCaptureDialog page(QStringLiteral("navigation.next_page"));
        check(page.mouse() == QLatin1String("Forward"), "the side buttons are there to be changed");
        check(KeyCaptureDialog::mouseText(QStringLiteral("Ctrl+Button6")).startsWith(QLatin1String("Ctrl+"))
                  && KeyCaptureDialog::mouseText(QStringLiteral("Ctrl+Button6")).contains(QLatin1Char('6'))
                  && KeyCaptureDialog::mouseText(QString()).isEmpty(), "their names");
    }

    static void shortcutList()
    {
        const SettingsFile file;
        App app;
        ShortcutManager& keys = *ShortcutManager::instance();
        ControlPanelDialog dialog(app.window.ocr(), app.view());
        const auto row = [&](const char* id) -> QTreeWidgetItem* {
            for (QTreeWidgetItemIterator it(dialog.shortcutsTree); *it; ++it) {
                if ((*it)->data(0, Qt::UserRole).toString() == QLatin1String(id)) return *it;
            }
            return nullptr;
        };
        if (qEnvironmentVariableIsSet("SPEEDYNOTE_TEST_SHOTS")) {
            dialog.switchToKeyboardShortcutsTab();
            dialog.resize(700, 600);
            dialog.shortcutsTree->scrollToItem(row("navigation.next_page"));
            dialog.grab().save(qEnvironmentVariable("SPEEDYNOTE_TEST_SHOTS") + QStringLiteral("/shortcuts.png"));
        }
        check(row("tool.pan")->text(1).startsWith(QLatin1String("H ")), "H is held");
        const QString mouse = KeyCaptureDialog::mouseText(QStringLiteral("Back"));
        check(row("navigation.prev_page")->text(1).contains(mouse), "the mouse button is in the list");
        const auto edit = [&](const char* id, const std::function<void(KeyCaptureDialog&)>& work) {
            QTimer::singleShot(0, &dialog, [&] {
                auto* asking = qobject_cast<KeyCaptureDialog*>(QApplication::activeModalWidget());
                check(asking, "it asks");
                if (asking) {
                    work(*asking);
                    asking->accept();
                }
            });
            dialog.onShortcutItemDoubleClicked(row(id), 0);
        };
        edit("tool.eraser", [](KeyCaptureDialog& asking) {
            QTest::mouseClick(&asking, Qt::MiddleButton, Qt::ControlModifier);
            asking.findChild<QComboBox*>()->setCurrentIndex(1);
        });
        check(keys.mouseForAction(QStringLiteral("tool.eraser")) == QLatin1String("Ctrl+Middle")
                  && keys.how(QStringLiteral("tool.eraser")) == How::Hold
                  && keys.shortcutForAction(QStringLiteral("tool.eraser")) == QLatin1String("E"), "changed");
        check(QFile::exists(keys.configFilePath()), "and kept");
        check(keys.findMouseConflicts(QStringLiteral("Back"), QStringLiteral("tool.eraser"))
                  == QStringList{QStringLiteral("navigation.prev_page")}, "a button that has something to do already");
        dialog.shortcutsTree->setCurrentItem(row("tool.eraser"));
        dialog.onResetShortcut();
        check(keys.mouseForAction(QStringLiteral("tool.eraser")).isEmpty()
                  && row("tool.eraser")->text(1) == QLatin1String("E"), "reset");
    }

    // ===== Pages =====

    static void deletePage()
    {
        const SettingsFile file;
        App app(2);
        PagePanelActionBar* bar = app.window.m_pagePanelActionBar;
        Document* second = app.doc();
        app.view()->scrollToPage(2);
        const QString uuid = second->pageUuidAt(2);
        emit bar->deletePageClicked();
        second->movePage(2, 4);
        app.tabs()->switchToNextTab();
        Document* first = app.doc();
        emit bar->deleteConfirmed();
        check(first != second && first->pageCount() == 6, "not in the notebook the user is in now");
        check(second->pageCount() == 5 && second->pageIndexByUuid(uuid) < 0, "but the page that was meant");
        emit bar->deletePageClicked();
        emit bar->undoDeleteClicked();
        emit bar->deleteConfirmed();
        check(first->pageCount() == 6, "taken back in time");
    }

    // ===== The system =====

    /// Remembers what it was asked for.
    struct System final : PlatformServices {
        QStringList asked;
        QString pdf;
        bool turned = false;

        System() { replace(this); }
        ~System() override { replace(nullptr); }
        bool toBackground() override
        {
            asked << QStringLiteral("background");
            return true;
        }
        void pickPdf(QWidget*, const QString& title, const QString&, const Picked& done) override
        {
            asked << title;
            if (!pdf.isEmpty()) done(pdf, QStringLiteral("/where/it/was"));
        }
        InputSystem::Fingers fingers() const override
        {
            InputSystem::Fingers now;
            now.count = 2;
            return now;
        }
        bool penIsEraser() const override { return turned; }
    };

    static void back()
    {
        const SettingsFile file;
        System system;
        App app;
        Launcher launcher;
        MainWindow& window = app.window;
        const auto shown = [](const QWidget* widget) { return widget->isVisible(); };

        window.showLeftSidebar(true);
        window.toggleMarkdownNotesSidebar();
        window.showPdfSearchBar();
        app.doc()->page(0)->activeLayer()->addStroke(ink(QStringLiteral("s")));
        app.view()->setCurrentTool(ToolType::ObjectSelect);
        addText(app.doc(), 0, QStringLiteral("word"));
        app.view()->selectObject(app.doc()->page(0)->objects.back().get(), false);
        app.doc()->markModified();
        check(app.view()->hasSelectedObjects(), "something is selected");

        QMenu menu(&window);
        menu.addAction(QStringLiteral("a"));
        menu.popup(window.mapToGlobal(QPoint(50, 50)));
        check(Back::go() && !shown(&menu) && shown(window.m_pdfSearchBar), "first the menu");
        check(Back::go() && !shown(window.m_pdfSearchBar) && shown(window.m_leftSidebar), "the search");
        check(Back::go() && !shown(window.m_leftSidebar) && shown(window.markdownNotesSidebar), "the sidebar");
        check(Back::go() && !shown(window.markdownNotesSidebar) && app.view()->hasSelectedObjects(), "the other one");
        check(Back::go() && !app.view()->hasSelectedObjects() && shown(&window), "the selection");
        check(window.m_documentManager->hasUnsavedChanges(app.doc()), "not saved so far");
        check(Back::go(), "the notebook");
        QTest::qWait(300);
        check(!shown(&window) && shown(&launcher) && system.asked.isEmpty(), "the launcher is shown");
        check(!window.m_documentManager->hasUnsavedChanges(app.doc())
                  && QFile::exists(app.doc()->bundlePath()), "and the notebook saved");
        check(Back::go() && system.asked == QStringList{QStringLiteral("background")}, "then the app goes away");
    }

    static void system()
    {
        const SettingsFile file;
        QTemporaryDir folder;
        {
            // What no platform has answered must do no harm.
            PlatformServices none;
            QPointF first;
            QPointF second;
            check(!none.canShare() && !none.toBackground() && !none.penIsEraser() && none.fingers().count == 0
                      && !none.fingerPositions(CanvasWidget(), first, second) && none.safeArea(nullptr).isNull(),
                  "defaults");
        }
        System system;
        check(InputSystem::fingers().count == 2 && !InputSystem::penIsEraser(), "input asks it");
        system.turned = true;
        check(InputSystem::penIsEraser(), "each time");

        App app;
        const int tabs = app.tabs()->tabCount();
        app.window.openPdfDocument();
        check(app.tabs()->tabCount() == tabs && system.asked.size() == 1, "nothing chosen, nothing opened");
        system.pdf = folder.filePath(QStringLiteral("two.pdf"));
        {
            QPdfWriter writer(system.pdf);
            QPainter painter(&writer);
            painter.drawText(100, 100, QStringLiteral("one"));
            writer.newPage();
            painter.drawText(100, 100, QStringLiteral("two"));
        }
        app.window.openPdfDocument();
        check(app.tabs()->tabCount() == tabs + 1 && app.doc()->pageCount() == 2, "the PDF that was chosen");
        check(Settings::get(Option::lastOpenFolder) == QLatin1String("/where/it/was"), "and where it was");
    }

    static void penTap()
    {
        const SettingsFile file;
        App app;
        using Tap = PlatformServices::PenTap;
        const auto tap = [](Tap what) { emit PlatformServices::instance().penTapped(what); };
        Actions::instance().setApp(app.window.m_app);
        app.window.m_app->pickTool(ToolType::Marker);
        app.window.m_app->pickTool(ToolType::Highlighter);
        tap(Tap::SwitchEraser);
        check(app.view()->currentTool() == ToolType::Eraser, "to the eraser");
        tap(Tap::SwitchEraser);
        check(app.view()->currentTool() == ToolType::Highlighter, "and back");
        app.window.m_app->pickTool(ToolType::Marker);
        tap(Tap::PreviousTool);
        check(app.view()->currentTool() == ToolType::Highlighter, "the tool before");
        tap(Tap::PreviousTool);
        check(app.view()->currentTool() == ToolType::Marker, "and that before it");
        tap(Tap::ShowColors);
        check(app.view()->currentTool() == ToolType::Marker, "nothing to show yet");
    }

    static void fullScreen()
    {
        const SettingsFile file;
        App app;
        MainWindow& window = app.window;
        // Windows says a moment later what the window is now.
        const auto becomes = [&window](Qt::WindowStates state) {
            return QTest::qWaitFor([&] { return window.windowState() == state; }, 2000);
        };
        const Qt::WindowStates normal = Qt::WindowNoState;
        const Qt::WindowStates full = Qt::WindowFullScreen;
        const Qt::WindowStates maximized = Qt::WindowMaximized;
        window.toggleFullscreen();
        check(becomes(full), "on");
        window.toggleFullscreen();
        check(becomes(normal), "off");
        window.showMaximized();
        QTest::qWait(300);
        window.toggleFullscreen();
        check(becomes(full | maximized), "from a maximized window");
        window.toggleFullscreen();
        QTest::qWait(300);
        check(becomes(maximized), "which it is again");
        window.showNormal();
        check(QTest::qWaitFor([&] { return qAbs(window.width() - 1200) < 50; }, 2000), "and then its size before that");
    }
};

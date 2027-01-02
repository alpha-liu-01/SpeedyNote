// ============================================================================
// AppWindow - what is done with the notebook in use (beta1 Phase 3)
// ============================================================================
// Pages, layers, search and handwriting have objects of their own. Here is what they need
// from the window, and everything of it that has a name for the shortcuts.
// ============================================================================

#include "AppWindow.h"

#include "FindModel.h"
#include "FormFactor.h"
#include "HeadingsModel.h"
#include "HistoryModel.h"
#include "LayersModel.h"
#include "LibraryModel.h"
#include "NotebookOptions.h"
#include "PagesModel.h"
#include "QuickInk.h"
#include "Pane.h"
#include "PdfsModel.h"
#include "QuickCards.h"
#include "QuickTools.h"
#include "Shelf.h"
#include "Talk.h"
#include "../CanvasItem.h"
#include "../../app/AlsoRead.h"
#include "../../app/Remake.h"
#include "../../app/Thorough.h"
#include "../../app/AppState.h"
#include "../../app/Notebooks.h"
#include "../../app/Ocr.h"
#include "../../app/Search.h"
#include "../../app/Settings.h"
#include "../../core/AutoSave.h"
#include "../../core/Document.h"
#include "../../core/DocumentManager.h"
#include "../../core/DocumentSession.h"
#include "../../core/DocumentViewport.h"
#include "../../core/NotebookHistory.h"
#include "../../core/NotebookLibrary.h"
#include "../../core/ShortcutManager.h"
#include "../../library/PlaceNames.h"
#include "../../app/DebugText.h"

#include <QFileInfo>
#include <QFutureWatcher>
#include <QLocale>
#include <QtConcurrent>

namespace {
/// Notebooks used last that pages can be copied to
constexpr int kTargets = 40;
/// Everything else is on the screen by then
constexpr int kEngineMs = 2000;
constexpr int kOfferMs = 20000;  // once, when the start is over
}

// ============================================================================
// Pages from one notebook to another
// ============================================================================

QVariantList AppWindow::copyTargets() const
{
    QVariantList targets;
    QSet<QString> there;
    const auto add = [&targets](const QString& id, const QString& name, bool open, int pages) {
        targets.append(QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("name"), name},
                                   {QStringLiteral("open"), open}, {QStringLiteral("pages"), pages}});
    };
    for (const Open& open : m_open) {
        const QString path = open.notebook ? m_documents->documentPath(open.notebook) : open.path;
        there.insert(QFileInfo(path).absoluteFilePath());
        if (open.notebook && open.notebook != m_app->notebook() && !open.notebook->isEdgeless() && !open.notebook->isReadOnly()) {
            add(open.notebook->sessionId(), open.notebook->displayName(), true, open.notebook->pageCount());
        }
    }
    int left = kTargets;
    for (const NotebookInfo& book : NotebookLibrary::instance()->recentNotebooks()) {
        const QString path = QFileInfo(book.bundlePath).absoluteFilePath();
        // Those in a tab that nobody has looked at yet are only names, like all others
        const bool loaded = there.contains(path) && isLoaded(path);
        if (!book.isEdgeless && !book.away && !loaded && left-- > 0) {
            add(path, book.displayName(), false, book.pages);
        }
    }
    return targets;
}

DocumentViewport* AppWindow::openForCopy(const QString& id)
{
    int index = -1;
    for (size_t i = 0; i < m_open.size(); ++i) {
        if (m_open[i].notebook && m_open[i].notebook->sessionId() == id) {
            index = int(i);
        }
    }
    if (index < 0) {
        index = indexOfPath(id);
        if (index < 0) {
            index = insert({id, QFileInfo(id).completeBaseName(), nullptr, nullptr, true, side()});
        }
        if (!m_open[size_t(index)].notebook && !load(index)) {
            return nullptr;  // it was told why
        }
        keepSession();
        emit tabsChanged();
    }
    const Open& open = m_open[size_t(index)];
    if (open.notebook->isEdgeless() || open.notebook->isReadOnly()) {
        m_talk->tell(tr("Nothing was copied"),
                     open.notebook->isEdgeless() ? tr("\"%1\" is a canvas and has no pages.").arg(open.notebook->displayName())
                                                 : tr("\"%1\" can only be read.").arg(open.notebook->displayName()));
        return nullptr;
    }
    return &open.canvas->viewport();
}

void AppWindow::showNotebookOf(const Document* notebook)
{
    if (const int index = indexOf(notebook); index >= 0) {
        show(index);
    }
}

void AppWindow::givePages(const QString& range)
{
    if (!current() || path().isEmpty()) {
        m_talk->say(tr("There is nothing in this notebook yet."));
        return;
    }
    m_talk->open(QStringLiteral("give"), {{QStringLiteral("paths"), QStringList(path())}, {QStringLiteral("range"), range}});
}

// ----- PDFs of a notebook come, go or change -----

void AppWindow::aboutToChangePdfs() { m_find->search().forget(); }

void AppWindow::pdfsChanged(Document* notebook)
{
    for (const Open* open : viewsOf(notebook)) {
        open->canvas->viewport().notifyPdfChanged();
    }
    if (notebook == m_app->notebook()) {
        m_headings->forget();
        m_pages->redraw();
    }
    m_find->search().again(view());
    m_pdfs->look();
    emit changed();
}

void AppWindow::usePaperForAll()
{
    const int work = m_talk->beginWork(tr("Changing the paper of all pages"));
    m_talk->openWork(work, [this] { m_notebookOptions->stop(); });
    m_notebookOptions->useForAll([this, work](qreal part) { m_talk->setWork(work, part); }, [this, work] { m_talk->endWork(work); });
}

// ============================================================================
// Earlier versions
// ============================================================================

void AppWindow::restoreVersion(qint64 point, const QString& page)
{
    if (!current() || path().isEmpty() || isReadOnly()) {
        return;
    }
    Document* notebook = current()->notebook;
    view()->settleEdits();
    m_find->setOpen(false);
    // What is there now becomes a version too, so all of it has to be in the files
    saveTabs({path()}, [this, notebook, point, page] {
        if (indexOf(notebook) < 0 || !current() || current()->notebook != notebook) {
            return;
        }
        const QString id = notebook->id, path = m_documents->documentPath(notebook), name = notebook->displayName();
        keepPosition(notebook);
        m_find->search().stop();
        for (Open* open : viewsOf(notebook)) {
            open->name = name;
            open->path = path;
            release(*open);
        }
        emit changed();
        const int work = m_talk->beginWork(tr("Restoring the earlier version"));
        m_talk->openWork(work, nullptr);  // nobody may read its files meanwhile
        auto* watcher = new QFutureWatcher<bool>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, path, page, work] {
            const bool restored = watcher->result();
            watcher->deleteLater();
            m_talk->endWork(work);
            if (const int again = m_current >= 0 && PlaceNames::isSamePath(m_open[size_t(m_current)].path, path) ? m_current : indexOfPath(path);
                again >= 0) {
                show(again);
            }
            if (!restored) {
                m_talk->tell(tr("Not restored"), tr("This version could not be restored. The notebook is as it was."));
                return;
            }
            if (Document* now = m_app->notebook(); now && !page.isEmpty()) {
                if (const int at = now->pageIndexByUuid(page); at >= 0) {
                    goToPage(at + 1);
                }
            }
            m_talk->say(tr("Restored. What was there before is in the history."));
        });
        watcher->setFuture(QtConcurrent::run([id, path, point, page] {
            NotebookHistory history(id, path);
            return page.isEmpty() ? history.restore(point) : history.restorePage(point, page);
        }));
    });
}

// ============================================================================
// What the user should know about the notebook
// ============================================================================

AppWindow::Notice AppWindow::currentNotice() const
{
    if (!current()) {
        return {};
    }
    auto* self = const_cast<AppWindow*>(this);
    Document* notebook = current()->notebook;
    QList<Notice> all;
    if (const Document::SaveProblem problem = m_documents->autoSave()->problem(notebook); problem != Document::SaveProblem::None) {
        if (problem == Document::SaveProblem::NoOldCopy) {
            all.append({Notebooks::problemText(problem), tr("Save without a copy"), [self] { self->run(QStringLiteral("file.save")); }});
        } else {
            all.append({Notebooks::problemText(problem), tr("Save somewhere else"), [self, notebook] {
                            self->askForPlace(tr("Name of the notebook"), notebook->displayName(),
                                              [self, notebook](const QString& path) { self->saveAs(notebook, path); });
                        }});
        }
    }
    const QString copy = Shelf::hasFiles() ? tr("Save a copy") : QString();
    const auto saveCopy = [self] { self->m_shelf->saveCopy(self->path()); };
    switch (notebook->readOnly()) {
    case Document::ReadOnly::NewerVersion:
        all.append({tr("Only for reading: this notebook needs a newer SpeedyNote."), QString(), nullptr});
        break;
    case Document::ReadOnly::OldCopy:
        all.append({tr("Only for reading: this copy is kept for SpeedyNote 1.x."), copy, saveCopy});
        break;
    case Document::ReadOnly::NoPermission:
        all.append({tr("Only for reading: SpeedyNote may not write to this folder."), copy, saveCopy});
        break;
    case Document::ReadOnly::No:
        break;
    }
    if (notebook->changedElsewhere() > 0) {
        all.append({tr("This notebook was changed on another device, too. Both changes are here."), tr("History"),
                    [self] { self->run(QStringLiteral("file.history")); }});
    }
    if (const QString missing = m_pdfs->notice(); !missing.isEmpty()) {
        all.append({missing, tr("Where is it?"), [self] { self->m_talk->open(QStringLiteral("pdfs")); }});
    }
    for (const Notice& one : std::as_const(all)) {
        if (!m_closedNotices.contains(notebook->sessionId() + one.text)) {
            return one;
        }
    }
    return {};
}

void AppWindow::actOnNotice()
{
    const Notice now = currentNotice();
    if (now.run) {
        now.run();
    }
}

void AppWindow::closeNotice()
{
    if (!current()) {
        return;
    }
    Document* notebook = current()->notebook;
    const QString text = currentNotice().text;
    if (notebook->changedElsewhere() > 0 && noticeAction() == tr("History")) {
        notebook->forgetChangedElsewhere();  // the next time is news again
    } else {
        m_closedNotices.insert(notebook->sessionId() + text);
    }
    emit changed();
}

// ============================================================================
// Handwriting
// ============================================================================

void AppWindow::followOcr()
{
    QTimer::singleShot(kEngineMs, m_ocr, &Ocr::start);
    QTimer::singleShot(kEngineMs, m_alsoRead, &AlsoRead::start);
    QTimer::singleShot(kEngineMs, m_thorough, &Thorough::start);
    connect(m_thorough, &Thorough::wantsModel, this, [this] { m_talk->open(QStringLiteral("thorough")); });
    connect(m_thorough, &Thorough::told, m_talk, [this](const QString& text) { m_talk->say(text); });
    connect(m_thorough, &Thorough::isHere, this, [this] {
        if (m_talk->sheet().value(QStringLiteral("name")) == QLatin1String("thorough")) {
            m_talk->close();
        }
        m_talk->say(tr("Formulas and difficult handwriting can be read now."));
    });
    connect(m_remake, &Remake::told, m_talk, [this](const QString& text, const std::function<void()>& undo) { m_talk->say(text, undo); });
    connect(m_remake, &Remake::leftFormulas, this, [this](Remake::What what, bool isSomethingText) {
        const QString text = isSomethingText ? tr("Now it is text. Formulas stay ink until they are read thoroughly.") : tr("Formulas stay ink until they are read thoroughly.");
        if (!m_thorough->isPossible()) {
            m_talk->say(text);
            return;
        }
        // (the selection is gone by now: then it is the page)
        m_talk->offer(text, tr("Read"), [this, all = what == Remake::All] { run(all ? QStringLiteral("ocr.thorough_all") : QStringLiteral("ocr.thorough_page")); });
    });
    connect(m_remake, &Remake::progressChanged, this, [this] {
        const double part = m_remake->progress();
        if (part >= 0) {
            if (m_remakes == 0) {
                m_remakes = m_talk->beginWork(m_remake->doing(), [this] { m_remake->stop(); });
            }
            m_talk->setWork(m_remakes, part, m_remake->doing());
        } else if (const int work = std::exchange(m_remakes, 0)) {
            m_talk->endWork(work);
        }
    });
    // Who writes Korean would never know that there is something to tick
    QTimer::singleShot(kOfferMs, this, [this] {
        const QString script = AlsoRead::toOffer(QStringList(Settings::get(Option::ocrLanguage)) + QLocale::system().uiLanguages().mid(0, 4));
        if (m_ocr->isAvailable() && !script.isEmpty() && m_talk->told().isEmpty()) {
            Settings::set(Option::offeredScript, true);
            m_talk->offer(tr("Handwriting in other letters can be read, too: %1").arg(AlsoRead::nameOf(script)), tr("Languages"),
                          [this] { m_talk->open(QStringLiteral("reading")); });
        }
    });
    connect(m_ocr, &Ocr::progressChanged, this, [this] {
        const qreal part = m_ocr->progress();
        if (part >= 0) {
            if (m_readsAll == 0) {
                m_readsAll = m_talk->beginWork(tr("Reading the handwriting"), [this] { m_ocr->stopReading(); });
            }
            m_talk->setWork(m_readsAll, part);
        } else if (const int work = std::exchange(m_readsAll, 0)) {
            m_talk->endWork(work);
        }
    });
    connect(m_ocr, &Ocr::reported, this, [this](const Ocr::Report& report) {
        QString text;
        if (report.what == Ocr::Report::All) {
            text = report.withText > 0 ? tr("Handwriting found on %n page(s).", nullptr, report.withText)
                                       : tr("No handwriting was recognized.");
        } else if (report.words > 0) {
            text = tr("%n word(s) recognized.", nullptr, report.words);
        } else if (report.failed == 0) {
            text = tr("No handwriting was recognized.");
        }
        if (report.failed > 0) {
            const QString failed = report.what == Ocr::Report::Failed ? tr("The handwriting could not be read: %1").arg(report.failure)
                                 : tr("%n page(s) could not be read: %1", nullptr, report.failed).arg(report.failure);
            text = text.isEmpty() ? failed : failed + QLatin1Char(' ') + text;
        }
        m_talk->say(text);
    });
}

// ============================================================================
// By name
// ============================================================================

void AppWindow::provideNotebookActions()
{
    ShortcutManager* shortcuts = ShortcutManager::instance();
    // Only while the notebook can be seen, and nothing covers it
    const auto provide = [this](const char* id, std::function<void()> run, std::function<bool()> isOn = {}) {
        m_app->provide(QLatin1String(id), [this, run] {
            if (m_atNotebook && current()) {
                run();
            }
        }, std::move(isOn));
    };
    const auto name = [shortcuts](const char* id, const QString& name, const QString& category) {
        shortcuts->registerAction(QLatin1String(id), QString(), name, category);
    };

    // ----- Pages -----
    const QString pages = tr("Pages");
    provide("document.insert_page", [this] { m_pages->add(m_app->page() + 1); });
    provide("document.delete_page", [this] { m_pages->remove(); });
    provide("navigation.go_to_page", [this] { askForPage(); });
    name("document.pages_from_pdf", tr("Add Pages of a PDF"), pages);
    provide("document.pages_from_pdf", [this] { m_pages->addFromPdf(m_app->page() + 1); });
    name("document.duplicate_page", tr("Duplicate Page"), pages);
    provide("document.duplicate_page", [this] { m_pages->duplicate(); });
    name("document.copy_pages", tr("Copy Pages to Another Notebook"), pages);
    provide("document.copy_pages", [this] { m_talk->open(QStringLiteral("copyPages")); });
    name("document.move_pages", tr("Move Pages"), pages);
    provide("document.move_pages", [this] { m_talk->open(QStringLiteral("movePages")); });
    name("document.choose_pages", tr("Choose Pages"), pages);
    provide("document.choose_pages", [this] { m_pages->pickRange(); });
    name("document.bookmark", tr("Bookmark"), pages);
    provide("document.bookmark", [this] { m_pages->toggleBookmark(); });
    name("view.overview", tr("Page Overview"), tr("View"));
    provide("view.overview", [this] { showOverview(); });

    // ----- Sheets -----
    const auto sheet = [this, provide](const char* id, const char* name) {
        provide(id, [this, name] {
            if (!m_talk->isOpen()) {
                m_talk->open(QLatin1String(name));
            }
        });
    };
    name("view.page_layout", tr("Page Layout"), tr("View"));
    provide("view.page_layout", [this] {
        if (isPaged() && !m_talk->isOpen()) {
            m_talk->open(QStringLiteral("layout"));
        }
    });
    name("view.lock_zoom", tr("Lock Zoom"), tr("View"));
    provide("view.lock_zoom", [this] {
        const bool locked = !view()->zoomLocked();
        view()->setZoomLocked(locked);
        m_talk->say(locked ? tr("The zoom is locked.") : tr("The zoom is free again."));
    }, [this] { return view() && view()->zoomLocked(); });
    name("view.center_pages", tr("Keep Pages Centred"), tr("View"));
    provide("view.center_pages", [this] {
        if (isPaged()) {
            view()->setCenterLocked(!view()->centerLocked());
            m_talk->say(view()->centerLocked() ? tr("The pages stay centred.") : tr("The pages move freely again."));
        }
    }, [this] { return view() && view()->centerLocked(); });
    name("view.hide_tabs", tr("Hide Tab Bar"), tr("View"));
    provide("view.hide_tabs", [this] {
        if (m_form->layout() == QLatin1String("tray")) {
            setTabsHidden(!m_tabsHidden);
        }
    }, [this] { return m_tabsHidden; });
    name("document.settings", tr("Notebook Settings"), tr("File"));
    sheet("document.settings", "notebook");
    name("document.pdfs", tr("PDFs of the Notebook"), tr("File"));
    sheet("document.pdfs", "pdfs");
    name("ocr.show_sheet", tr("Handwriting"), tr("OCR"));
    sheet("ocr.show_sheet", "handwriting");
    provide("file.history", [this] {
        if (path().isEmpty()) {
            m_talk->say(tr("There is nothing in this notebook yet."));
        } else if (!m_talk->isOpen()) {
            m_talk->open(QStringLiteral("history"));
        }
    });
    provide("file.export_pdf", [this] {
        Settings::set(Option::exportKind, QStringLiteral("pdf"));
        givePages(QString());
    });

    // ----- Debug displays -----
    m_app->provide(QStringLiteral("view.debug_overlay"), [this] {
        m_debugs = !m_debugs;
        emit debugChanged();
    }, [this] { return m_debugs; });
    m_app->provide(QStringLiteral("view.perf_hud"), [this] {
        setMeasuring(!m_measures);
        m_debugs = m_debugs || m_measures;  // or nobody would see it
        emit debugChanged();
    }, [this] { return m_measures; });

    // ----- Search -----
    provide("app.find", [this] { find(); });
    provide("app.find_next", [this] { m_find->isOpen() ? m_find->next() : find(); });
    provide("app.find_prev", [this] { m_find->isOpen() ? m_find->previous() : find(); });

    // ----- Layers -----
    provide("layer.new", [this] { m_layers->add(); });
    provide("layer.toggle_visibility", [this] { m_layers->toggleShown(m_layers->now()); });
    provide("layer.select_all", [this] { m_layers->pickAll(); });
    provide("layer.select_top", [this] { m_layers->choose(0); });
    provide("layer.select_bottom", [this] { m_layers->choose(m_layers->count() - 1); });
    provide("layer.merge", [this] { m_layers->merge(); });
    name("view.layers", tr("Layers"), tr("View"));
    provide("view.layers", [this] { showLayers(); });

    // ----- What is selected -----
    provide("edit.paste", [this] { m_tools->paste(); });
    provide("object.mode_image", [this] { m_tools->pick(QStringLiteral("image")); });
    name("object.keep_shape", tr("Picture Keeps Its Shape"), tr("Objects"));
    provide("object.keep_shape", [this] {
        view()->toggleImageAspectRatioLock();
        updateSelection();
    });
    name("object.edit_text", tr("Edit the Selected Text"), tr("Objects"));
    provide("object.edit_text", [this] { view()->editSelectedText(); });
    provide("annotation.note", [this] { cardsInUse()->newNote(); });
    provide("annotation.highlight", [this] { cardsInUse()->highlight(); });
    provide("annotation.open", [this] { cardsInUse()->openSelected(); });
    // As in the old UI, where there were three slots and a tool
    shortcuts->registerAction(QStringLiteral("object.mode_link"), QStringLiteral("Ctrl+."), tr("New Note or Link"), tr("Annotations"));
    provide("object.mode_link", [this] { cardsInUse()->newNote(); });
    for (int i = 0; i < 3; ++i) {
        const QString id = QStringLiteral("link.slot_%1").arg(i + 1);
        const QString keys[] = {QStringLiteral("Ctrl+8"), QStringLiteral("Ctrl+9"), QStringLiteral("Alt+0")};
        shortcuts->registerAction(id, keys[i], tr("Open Thing %1 of the Annotation").arg(i + 1), tr("Annotations"));
        provide(qPrintable(id), [this, i] { cardsInUse()->openThing(i); });
    }
    provide("navigation.back", [this] { cardsInUse()->goBack(); });
    name("annotation.adjust", tr("Make the Highlight Larger or Smaller"), tr("Annotations"));
    provide("annotation.adjust", [this] {
        if (view()->isAdjustingHighlight()) {
            view()->commitHighlightAdjust();
        } else if (!isReadOnly()) {
            view()->beginHighlightAdjust();
        }
        updateSelection();
    });
    for (int style = 1; style <= 3; ++style) {
        const QString id = QStringLiteral("annotation.style_%1").arg(style);
        const QString names[] = {tr("Highlight as Colour"), tr("Highlight as a Line"), tr("Highlight as Dots")};
        name(qPrintable(id), names[style - 1], tr("Annotations"));
        provide(qPrintable(id), [this, style] {
            if (!isReadOnly()) {
                view()->setHighlightStyle(style);
                updateSelection();
            }
        });
    }
    // ----- Words that are selected -----
    name("edit.find_selected", tr("Search for the Selected Words"), tr("Edit"));
    provide("edit.find_selected", [this] {
        if (const QString words = view()->selectedText().simplified(); !words.isEmpty()) {
            m_find->setText(words.left(200));
            find();
        }
    });
    name("ink.correct", tr("Correct What the Handwriting Says"), tr("OCR"));
    provide("ink.correct", [this] { m_ink->correct(); });
    name("ink.select", tr("Select the Ink of the Words"), tr("OCR"));
    provide("ink.select", [this] {
        if (!isReadOnly() && view()->selectedInk() && !view()->selectInkStrokes()) {
            m_talk->say(tr("This ink is on another layer."));
        }
        updateSelection();
    });

    // ----- Handwriting -----
    const auto canRead = [this] {
        if (!m_ocr->isAvailable()) {
            m_talk->say(tr("There is no handwriting recognition on this device."));
        }
        return m_ocr->isAvailable() && !m_app->isReadOnly();
    };
    provide("ocr.scan_page", [this, canRead] { if (canRead()) m_ocr->readPage(); });
    provide("ocr.scan_all", [this, canRead] { if (canRead()) m_ocr->readAll(); });
    name("ocr.thorough_selection", tr("Read the Selection Thoroughly"), tr("OCR"));
    provide("ocr.thorough_selection", [this, canRead] { if (canRead()) m_thorough->readSelection(); });
    name("ocr.thorough_page", tr("Read This Page Thoroughly"), tr("OCR"));
    provide("ocr.thorough_page", [this, canRead] { if (canRead()) m_thorough->readPage(); });
    name("ocr.thorough_all", tr("Read All Pages Thoroughly"), tr("OCR"));
    provide("ocr.thorough_all", [this, canRead] { if (canRead()) m_thorough->readAll(); });
    const struct {
        const char* id;
        QString text;
        Remake::Kind kind;
        Remake::What what;
    } remakes[] = {
        {"ink.tidy_selection", tr("Tidy Up the Selection"), Remake::Tidy, Remake::Selection},
        {"ink.tidy_page", tr("Tidy Up This Page"), Remake::Tidy, Remake::Page},
        {"ink.tidy_all", tr("Tidy Up All Pages"), Remake::Tidy, Remake::All},
        {"ink.text_selection", tr("Make Text of the Selection"), Remake::Text, Remake::Selection},
        {"ink.text_page", tr("Make Text of This Page"), Remake::Text, Remake::Page},
        {"ink.text_all", tr("Make Text of All Pages"), Remake::Text, Remake::All},
        {"ink.back_selection", tr("Back to the Ink of the Selection"), Remake::Back, Remake::Selection},
        {"ink.back_page", tr("Back to the Ink of This Page"), Remake::Back, Remake::Page},
        {"ink.back_all", tr("Back to the Ink of All Pages"), Remake::Back, Remake::All},
    };
    for (const auto& remake : remakes) {
        name(remake.id, remake.text, tr("OCR"));
        provide(remake.id, [this, kind = remake.kind, what = remake.what] { m_remake->begin(kind, what); });
    }
    provide("ocr.auto_ocr", [this] { m_ocr->setAutomatic(!m_ocr->isAutomatic()); },
            [this] { return m_ocr->isAutomatic(); });
}

QString AppWindow::debugText()
{
    if (!m_debugText) {
        m_debugText = std::make_unique<DebugText>();
    }
    m_debugText->setViewport(view());
    return m_debugText->now();
}

void AppWindow::setMeasuring(bool on)
{
    m_measures = on;
    for (const Open& open : m_open) {
        if (open.canvas) {
            on && &open.canvas->viewport() == view() ? open.canvas->viewport().startBenchmark() : open.canvas->viewport().stopBenchmark();
        }
    }
}

void AppWindow::askForPage()
{
    if (!isPaged()) {
        return;
    }
    const int all = pageCount();
    m_talk->askForText(tr("Go to page"), tr("From 1 to %1").arg(all), QString::number(pageNumber()),
                       [this](int button, const QString& text) {
                           if (button >= 0) {
                               goToPage(text.trimmed().toInt());
                           }
                       },
                       [all](const QString& text) {
                           bool number = false;
                           const int page = text.trimmed().toInt(&number);
                           return text.trimmed().isEmpty() || (number && page >= 1 && page <= all) ? QString() : tr("There is no such page.");
                       }, true);
}

void AppWindow::showOverview()
{
    if (isPaged() && !m_talk->isOpen()) {
        m_talk->open(QStringLiteral("pages"));
    }
}

void AppWindow::showLayers()
{
    if (m_form->isNarrow() || m_form->isLow()) {
        m_talk->open(QStringLiteral("layers"));
    } else {
        setLayersOpen(!m_layersOpen);
    }
}

void AppWindow::setLayersOpen(bool open)
{
    if (m_layersOpen != open) {
        m_layersOpen = open;
        m_layers->stopPicking();
        emit sidebarChanged();
    }
}

void AppWindow::find()
{
    if (!isPaged() || !m_form->isRoomy() || m_form->layout() != QLatin1String("tray")) {
        setSidebarOpen(m_sidebar && m_form->isRoomy());  // the field is on the page then
    } else {
        setSidebarOpen(true);
    }
    m_find->setOpen(true);
    emit findRequested();  // the field gets the focus, also if it was there already
}

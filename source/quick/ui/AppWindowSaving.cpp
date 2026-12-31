// ============================================================================
// AppWindow - saving and closing (beta1 1.6)
// ============================================================================
// Closing the app goes through all notebooks. Any of them may have to ask something: it
// can't be saved, or the copy for SpeedyNote 1.x has to be made first. Nothing is closed
// before all have answered, and "Keep it open" means that all stay.
// ============================================================================

#include "AppWindow.h"

#include "FindModel.h"
#include "NotebookOptions.h"
#include "Shelf.h"
#include "Talk.h"
#include "../CanvasItem.h"
#include "../QuickWindow.h"
#include "../../app/Notebooks.h"
#include "../../app/Search.h"
#include "../../app/Settings.h"
#include "../../core/AutoSave.h"
#include "../../core/DeviceStore.h"
#include "../../core/Document.h"
#include "../../core/DocumentManager.h"
#include "../../core/DocumentViewport.h"
#include "../../core/NotebookLibrary.h"
#include "../../platform/DocumentsDirectory.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QLocale>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QThread>
#include <QtConcurrent>

#include <algorithm>

namespace {

/// Most copies for 1.x are made in this time. Longer ones are shown, and can be stopped.
constexpr int kShortMs = 150;

#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
constexpr bool kChoosesFolders = false;
#else
constexpr bool kChoosesFolders = true;
#endif

} // namespace

void AppWindow::keepPositions()
{
    for (const Open& open : m_open) {
        if (open.notebook) {
            keepPosition(open.notebook);
        }
    }
}

/// The app may be ended without another word, so nothing is asked.
void AppWindow::saveNow()
{
    m_notebookOptions->finishPaper();
    for (const Open& open : m_open) {
        if (open.canvas) {
            open.canvas->viewport().keepInlineTextEdit(true);  // who comes back goes on typing
            open.canvas->viewport().keepMoved();
        }
    }
    keepPositions();
    keepSession();
    Settings::remove(Option::openingTabs);  // it didn't crash
    m_hurry = true;
    m_documents->saveAll();
    m_hurry = false;
}

// ============================================================================
// Closing
// ============================================================================

/// Saves it if need be, and asks only if that doesn't work or the user wants to be asked.
void AppWindow::saveFirst(Document* notebook, Closed then)
{
    m_notebookOptions->finishPaper(notebook);
    notebook->finishSaving();
    const bool unsaved = m_documents->hasUnsavedChanges(notebook);
    if (notebook->isReadOnly() || (m_documents->isUnnamed(notebook) && notebook->isBlank())) {
        then(false);
        return;
    }
    if (m_asksToClose) {
        return;  // one question at a time: closing again changes nothing
    }
    if (AutoSave::isOn() || !(unsaved || m_documents->isOnlyTemporary(notebook))) {
        trySaving(notebook, then);
        return;
    }
    m_asksToClose = true;
    m_talk->ask(tr("Save \"%1\"?").arg(notebook->displayName()), tr("It has changes that are not saved."),
                {tr("Save"), tr("Don't save")},
                [this, notebook, then](int button) {
                    m_asksToClose = false;
                    if (button == 0) {
                        trySaving(notebook, then);
                    } else if (button == 1) {
                        then(true);
                    } else {
                        stay();
                    }
                }, 1);
}

void AppWindow::trySaving(Document* notebook, Closed then)
{
    if (indexOf(notebook) < 0) {
        stay();  // closed while this was waiting for the copy for 1.x
        return;
    }
    const auto again = [this, notebook, then] { trySaving(notebook, then); };
    if ((m_documents->hasUnsavedChanges(notebook) || m_documents->isOnlyTemporary(notebook))
        && !m_documents->saveInPlace(notebook)) {
        if (!waitsForCopy(notebook, again)) {
            m_documents->wasSaveCancelled() ? stay() : saveFailed(notebook, then);
        }
        return;
    }
    // Pages of other PDFs become part of the notebook, so that it can be passed on
    m_find->search().stop();  // it reads the PDFs that are finished now
    if (!m_documents->documentPath(notebook).isEmpty() && !m_documents->finalizeSources(notebook)) {
        if (!waitsForCopy(notebook, again)) {
            stay();
            m_talk->tell(tr("\"%1\" stays open").arg(notebook->displayName()),
                         tr("Pages from other PDFs could not be put into the notebook. Look at them in the settings of the notebook."));
        }
        return;
    }
    then(false);
}

void AppWindow::saveFailed(Document* notebook, Closed then)
{
    m_asksToClose = true;
    if (const int index = indexOf(notebook); m_atNotebook && index != m_current) {
        show(index);  // the one that is asked about
    }
    QStringList buttons{tr("Keep it open"), tr("Close without saving")};
    if (kChoosesFolders) {
        buttons.prepend(tr("Save somewhere else"));
    }
    const int lose = int(buttons.size()) - 1;
    m_talk->ask(tr("\"%1\" is not saved").arg(notebook->displayName()),
                Notebooks::problemText(notebook->saveProblem()) + QStringLiteral("\n\n")
                    + tr("If you close it now, the changes since the last save are lost."),
                buttons, [this, notebook, then, lose](int button) {
                    m_asksToClose = false;
                    if (button == lose) {
                        then(true);
                        return;
                    }
                    if (button != 0 || !kChoosesFolders) {
                        stay();
                        return;
                    }
                    m_asksToClose = true;  // so is choosing a folder
                    askForPlace(tr("Name of the notebook"), notebook->displayName(), [this, notebook, then](const QString& path) {
                        m_asksToClose = false;
                        if (path.isEmpty() || !m_documents->saveDocumentAs(notebook, path)) {
                            saveFailed(notebook, then);
                        } else {
                            then(false);
                        }
                    });
                }, lose);
}

/// Whatever was to be closed: it isn't.
void AppWindow::stay()
{
    m_asksToClose = false;
    if (m_quitting) {
        m_quitting = false;
        keepSession();
    }
    if (const auto instead = std::exchange(m_instead, nullptr)) {
        instead();
    }
}

void AppWindow::closeAll(std::function<void()> then)
{
    closeNext(0, std::make_shared<QSet<Document*>>(), std::move(then));
}

void AppWindow::closeNext(size_t index, std::shared_ptr<QSet<Document*>> lost, std::function<void()> then)
{
    // Each notebook once, whatever the number of its tabs
    const auto done = [this](size_t i) {
        return !m_open[i].notebook || std::any_of(m_open.cbegin(), m_open.cbegin() + long(i), [&](const Open& o) { return o.notebook == m_open[i].notebook; });
    };
    while (index < m_open.size() && done(index)) {
        ++index;
    }
    if (index < m_open.size()) {
        const Open& open = m_open[index];
        commitWords(open.notebook);
        keepPosition(open.notebook);
        saveFirst(open.notebook, [this, index, lost, then, notebook = open.notebook](bool without) {
            if (without) {
                lost->insert(notebook);
            }
            closeNext(index + 1, lost, then);
        });
        return;
    }
    // All have answered
    setPanel(QString());
    for (Document* notebook : std::as_const(*lost)) {
        m_documents->discardChanges(notebook);
    }
    while (!m_open.empty()) {
        drop(int(m_open.size()) - 1);
    }
    show(-1);
    then();
}

void AppWindow::quit()
{
    // While a question about one notebook is open, or its copy is made, that comes first
    if (m_quitting || m_asksToClose || m_oldCopy) {
        return;
    }
    keepSession();
    m_quitting = true;
    closeAll([this] {
        m_closing = true;
        m_window->hide();
        Settings::remove(Option::openingTabs);
        m_documents->finishCopying();
        m_shelf->finish();
        NotebookLibrary::instance()->save();
        QCoreApplication::quit();
    });
}

// ============================================================================
// Names and folders
// ============================================================================

void AppWindow::askForPlace(const QString& title, const QString& name, std::function<void(const QString&)> then)
{
    if (!kChoosesFolders) {
        const QString folder =
            QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/notebooks");
        m_talk->askForText(title, QString(), name, [this, title, folder, then](int button, const QString& text) {
            QString chosen = text.trimmed();
            chosen.replace(QLatin1Char('/'), QLatin1Char('_'));
            if (button < 0 || chosen.isEmpty()) {
                then(QString());
                return;
            }
            QDir().mkpath(folder);
            const QString path = folder + QLatin1Char('/') + chosen + QStringLiteral(".snb");
            if (!QFileInfo::exists(path)) {
                then(path);
                return;
            }
            m_talk->say(tr("There is a notebook with this name already."));
            askForPlace(title, chosen, then);
        });
        return;
    }
    const QString folder = Settings::folder(Option::lastSaveFolder, PlatformPaths::documentsDirectory());
    auto* dialog = new QFileDialog(nullptr, title, folder + QLatin1Char('/') + name + QStringLiteral(".snb"),
                                   tr("Notebooks (*.snb)"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setDefaultSuffix(QStringLiteral("snb"));
    connect(dialog, &QFileDialog::finished, this, [dialog, then](int result) {
        const QString path = result == QDialog::Accepted ? dialog->selectedFiles().value(0) : QString();
        if (!path.isEmpty()) {
            Settings::set(Option::lastSaveFolder, QFileInfo(path).absolutePath());
        }
        then(path);
    });
    dialog->open();
}

void AppWindow::saveAs(Document* notebook, const QString& path, std::function<void()> then)
{
    if (path.isEmpty() || indexOf(notebook) < 0) {
        return;
    }
    m_notebookOptions->finishPaper(notebook);
    commitWords(notebook);
    Notebooks::notePosition(*notebook, m_open[size_t(indexOf(notebook))].canvas->viewport());
    const QString nameBefore = notebook->name;
    notebook->name = QFileInfo(path).completeBaseName();
    if (m_documents->saveDocumentAs(notebook, path)) {
        NotebookLibrary::instance()->addToRecent(path);
        if (then) {
            then();
        }
    } else {
        notebook->name = nameBefore;
        if (!waitsForCopy(notebook, [this, notebook, path, then] { saveAs(notebook, path, then); })
            && !m_documents->wasSaveCancelled()) {
            m_talk->tell(tr("Not saved"), Notebooks::problemText(notebook->saveProblem()));
        }
    }
    keepSession();
    emit tabsChanged();
    emit changed();
}

void AppWindow::giveName()
{
    if (!current() || current()->notebook->isReadOnly()) {
        return;
    }
    if (const QString where = path(); !where.isEmpty()) {
        m_shelf->rename(where);
        return;
    }
    // It gets a folder as soon as something is in it
    m_talk->askForText(tr("Name of the notebook"), QString(), current()->notebook->displayName(),
                       [this, notebook = current()->notebook](int button, const QString& text) {
                           if (button >= 0 && indexOf(notebook) >= 0) {
                               m_documents->setName(notebook, text.trimmed());
                               emit tabsChanged();
                           }
                       });
}

// ============================================================================
// The copy for SpeedyNote 1.x, before an old notebook is saved the first time
// ============================================================================

/// Makes it in the background. needsOldCopy() is false afterwards if that took no time.
void AppWindow::keepOldCopy(Document* notebook)
{
    if (m_oldCopy) {
        return;
    }
    m_oldCopy = std::make_shared<OldCopy>();
    m_oldCopy->notebook = notebook;
    const std::shared_ptr<OldCopy> copy = m_oldCopy;
    const QFuture<bool> done = QtConcurrent::run([copy, notebook] { return notebook->makeOldCopy(&copy->progress); });
    QElapsedTimer waited;
    waited.start();
    while (!done.isFinished() && waited.elapsed() < kShortMs) {
        QThread::msleep(5);
    }
    if (done.isFinished() && done.result()) {
        m_oldCopy.reset();
        return;
    }
    // Nobody may change or save the notebook meanwhile: the sheet and holdSaving() see to that
    m_documents->holdSaving(true);
    copy->work = m_talk->beginWork(tr("Keeping a copy of \"%1\" for SpeedyNote 1.x").arg(notebook->displayName()));
    m_talk->openWork(copy->work, [copy] { copy->progress.cancel = true; });
    auto* watcher = new QFutureWatcher<bool>(this);
    auto* look = new QTimer(watcher);
    connect(look, &QTimer::timeout, this, [this, copy] {
        if (const qint64 all = copy->progress.allBytes; all > 0) {
            m_talk->setWork(copy->work, qreal(copy->progress.doneBytes) / qreal(all));
        }
    });
    look->start(100);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        watcher->deleteLater();
        oldCopyDone(watcher->result());
    });
    watcher->setFuture(done);
}

bool AppWindow::waitsForCopy(Document* notebook, std::function<void()> then)
{
    if (!m_oldCopy || m_oldCopy->notebook != notebook) {
        return false;
    }
    m_oldCopy->then.push_back(std::move(then));
    return true;
}

void AppWindow::oldCopyDone(bool done)
{
    const std::shared_ptr<OldCopy> copy = std::exchange(m_oldCopy, nullptr);
    m_documents->holdSaving(false);
    m_talk->endWork(copy->work);
    const auto goOn = [copy] {
        for (const auto& then : copy->then) {
            then();
        }
    };
    if (done) {
        goOn();
        return;
    }
    using Status = NotebookUpgrade::Result::Status;
    Document* notebook = copy->notebook;
    const NotebookUpgrade::Result& result = notebook->oldCopy();
    if (result.status == Status::Cancelled) {
        stay();
        return;
    }
    m_asksToClose = true;
    m_talk->ask(tr("No copy for SpeedyNote 1.x"),
                (result.status == Status::NoSpace
                     ? tr("There is not enough space to keep a copy of \"%1\" as it is now. %2 more are needed.")
                           .arg(notebook->displayName(), QLocale().formattedDataSize(result.neededBytes))
                     : tr("A copy of \"%1\" as it is now could not be made.").arg(notebook->displayName()))
                    + QStringLiteral("\n\n")
                    + tr("Saving changes the notebook to the format of SpeedyNote 2. SpeedyNote 1.x can't open it afterwards. "
                         "Your changes stay open until you have decided."),
                {tr("Not now"), tr("Save without a copy")},
                [this, notebook, goOn](int button) {
                    m_asksToClose = false;
                    if (button == 1) {
                        notebook->setUpgradeWithoutCopy();
                        goOn();
                    } else {
                        stay();
                    }
                }, 1);
}

void AppWindow::tellAboutUpgrade(const QString& name, const NotebookUpgrade::Result& copy)
{
    if (!copy.done() || Settings::get(Option::toldAboutUpgrade)) {
        return;
    }
    Settings::set(Option::toldAboutUpgrade, true);
    const QString where = copy.insideApp
        ? tr("A copy that SpeedyNote 1.x can open is kept in the app for %1 days.").arg(DeviceStore::kOldCopyDays)
        : tr("A copy that SpeedyNote 1.x can open is in this folder until you delete it:\n%1")
              .arg(QDir::toNativeSeparators(QFileInfo(copy.copy).absolutePath()));
    m_talk->tell(tr("New notebook format"),
                 tr("SpeedyNote 2 saves notebooks in a new format. SpeedyNote 1.x can't open \"%1\" any more.").arg(name)
                     + QStringLiteral("\n\n") + where + QStringLiteral("\n\n")
                     + tr("This happens with each older notebook when it is changed for the first time. "
                          "You won't be told again."));
}
